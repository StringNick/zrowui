// What the person chooses in a window of the system: where to send something, a photo, a file; and a code read by the camera.
#include "zh_apple.h"

#include <TargetConditionals.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#if TARGET_OS_IOS
#import <PhotosUI/PhotosUI.h>
#import <UIKit/UIKit.h>
#include "../ios/zh_ios.h"
UIViewController *zh_ios_front(void);
#else
#import <AppKit/AppKit.h>
#endif

uint64_t zh_apple_pick_caps(void) {
    uint64_t caps = ZH_CAN_SHARE | ZH_CAN_PICK_PHOTO | ZH_CAN_PICK_FILE | ZH_CAN_PICK_FOLDER;
#if !TARGET_OS_IOS
    caps |= ZH_CAN_SAVE_FILE | ZH_CAN_REVEAL_FILE;
#endif
#if TARGET_OS_IOS && ZH_USE_CAMERA
    // The simulator has none.
    if ([AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo]) caps |= ZH_CAN_SCAN_CODE;
    if ([UIImagePickerController isSourceTypeAvailable:UIImagePickerControllerSourceTypeCamera]) caps |= ZH_CAN_TAKE_PHOTO;
#endif
    return caps;
}

static NSArray *things_to_share(NSDictionary *a) {
    NSMutableArray *out = [NSMutableArray array];
    if ([a[@"text"] length]) [out addObject:a[@"text"]];
    NSURL *url = [a[@"url"] length] ? [NSURL URLWithString:a[@"url"]] : nil;
    if (url) [out addObject:url];
    for (NSString *f in a[@"files"]) [out addObject:[NSURL fileURLWithPath:f]];
    return out;
}

NSDictionary *zh_apple_file(NSURL *url) {
    NSString *mime = [UTType typeWithFilenameExtension:url.pathExtension].preferredMIMEType ?: @"application/octet-stream";
    return @{ @"path" : url.path, @"name" : url.lastPathComponent, @"mime" : mime };
}

static void answer_files(NSArray<NSDictionary *> *files, zh_answer done) {
    if (files.count) done(ZH_ANSWER_OK, @{ @"Files" : @{ @"files" : files } });
    else done(ZH_ANSWER_CANCELLED, nil);
}

static NSArray<UTType *> *types_of(NSArray<NSString *> *mimes) {
    NSMutableArray *out = [NSMutableArray array];
    for (NSString *m in mimes) {
        UTType *t = nil;
        if ([m hasPrefix:@"."] && m.length > 1) t = [UTType typeWithFilenameExtension:[m substringFromIndex:1]];
        else if ([m isEqualToString:@"image/*"]) t = UTTypeImage;
        else if ([m isEqualToString:@"text/*"]) t = UTTypeText;
        else if ([m isEqualToString:@"video/*"]) t = UTTypeMovie;
        else t = [UTType typeWithMIMEType:m];
        if (t) [out addObject:t];
    }
    return out;
}

static NSString *opt_str(id v) {
    return [v isKindOfClass:NSString.class] && [v length] ? (NSString *)v : nil;
}

#if !TARGET_OS_IOS
static uint64_t opt_u64(id v) {
    return [v isKindOfClass:NSNumber.class] ? [v unsignedLongLongValue] : 0ull;
}
#endif

#if TARGET_OS_IOS
// A place for a file the app gets. It has a folder of its own, so that it keeps its name.
NSURL *zh_apple_place(NSString *name) {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSURL *dir = [[fm URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject URLByAppendingPathComponent:[@"picked/" stringByAppendingString:NSUUID.UUID.UUIDString]];
    return [fm createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:nil error:NULL] ? [dir URLByAppendingPathComponent:name] : nil;
}

// What a picker gives is gone soon after.
static NSURL *keep_copy(NSURL *url) {
    NSURL *to = zh_apple_place(url.lastPathComponent);
    return to && [NSFileManager.defaultManager copyItemAtURL:url toURL:to error:NULL] ? to : nil;
}

@interface ZhPicker : NSObject <PHPickerViewControllerDelegate, UIDocumentPickerDelegate>
@property (nonatomic, copy) zh_answer done;
@property (nonatomic) BOOL folder;
@end

static ZhPicker *g_picker;  // a picker does not hold its delegate
static NSMutableArray<NSURL *> *g_scoped_dirs;

@implementation ZhPicker
- (void)picker:(PHPickerViewController *)picker didFinishPicking:(NSArray<PHPickerResult *> *)results {
    [picker dismissViewControllerAnimated:YES completion:nil];
    NSMutableArray *files = [NSMutableArray array];
    for (NSUInteger i = 0; i < results.count; i++) [files addObject:NSNull.null];
    dispatch_group_t all = dispatch_group_create();
    [results enumerateObjectsUsingBlock:^(PHPickerResult *r, NSUInteger i, BOOL *stop) {
        (void)stop;
        dispatch_group_enter(all);
        [r.itemProvider loadFileRepresentationForTypeIdentifier:UTTypeImage.identifier completionHandler:^(NSURL *url, NSError *e) {
            (void)e;
            NSURL *mine = url ? keep_copy(url) : nil;
            if (mine) @synchronized (files) { files[i] = zh_apple_file(mine); }
            dispatch_group_leave(all);
        }];
    }];
    zh_answer done = self.done;
    dispatch_group_notify(all, dispatch_get_main_queue(), ^{ [files removeObjectIdenticalTo:NSNull.null]; answer_files(files, done); });
    g_picker = nil;
}
- (void)documentPicker:(UIDocumentPickerViewController *)c didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)c;
    NSMutableArray *files = [NSMutableArray array];
    if (self.folder) {
        if (!g_scoped_dirs) g_scoped_dirs = [NSMutableArray array];
        for (NSURL *u in urls) {
            if ([u startAccessingSecurityScopedResource]) [g_scoped_dirs addObject:u];
            if (u.path.length) [files addObject:@{ @"path" : u.path, @"name" : u.lastPathComponent ?: @"", @"mime" : @"inode/directory" }];
        }
    } else {
        for (NSURL *u in urls) { NSURL *mine = keep_copy(u); if (mine) [files addObject:zh_apple_file(mine)]; }
    }
    answer_files(files, self.done);
    g_picker = nil;
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)c { (void)c; self.done(ZH_ANSWER_CANCELLED, nil); g_picker = nil; }
@end

static void pick_photo(bool many, zh_answer done) {
    if (g_picker) { done(ZH_ANSWER_FAILED, @"busy"); return; }
    PHPickerConfiguration *c = [PHPickerConfiguration new];
    c.filter = PHPickerFilter.imagesFilter;
    c.selectionLimit = many ? 0 : 1;
    PHPickerViewController *p = [[PHPickerViewController alloc] initWithConfiguration:c];
    g_picker = [ZhPicker new];
    g_picker.done = done;
    p.delegate = g_picker;
    // Without this a swipe down would leave the ask without an answer.
    p.modalInPresentation = YES;
    [zh_ios_front() presentViewController:p animated:YES completion:nil];
}

static void pick_file(NSArray<UTType *> *types, bool many, NSString *start, zh_answer done) {
    if (g_picker) { done(ZH_ANSWER_FAILED, @"busy"); return; }
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types.count ? types : @[ UTTypeItem ] asCopy:YES];
    p.allowsMultipleSelection = many;
    if (start.length) p.directoryURL = [NSURL fileURLWithPath:start isDirectory:YES];
    g_picker = [ZhPicker new];
    g_picker.done = done;
    p.delegate = g_picker;
    [zh_ios_front() presentViewController:p animated:YES completion:nil];
}

static void pick_folder(NSString *start, zh_answer done) {
    if (g_picker) { done(ZH_ANSWER_FAILED, @"busy"); return; }
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeFolder ]];
    p.allowsMultipleSelection = NO;
    if (start.length) p.directoryURL = [NSURL fileURLWithPath:start isDirectory:YES];
    g_picker = [ZhPicker new];
    g_picker.done = done;
    g_picker.folder = YES;
    p.delegate = g_picker;
    [zh_ios_front() presentViewController:p animated:YES completion:nil];
}

static void share(NSArray *things, CGRect at, zh_answer done) {
    UIActivityViewController *c = [[UIActivityViewController alloc] initWithActivityItems:things applicationActivities:nil];
    c.completionWithItemsHandler = ^(UIActivityType t, BOOL sent, NSArray *back, NSError *e) {
        (void)t; (void)back;
        if (e) done(ZH_ANSWER_FAILED, e.localizedDescription);
        else done(sent ? ZH_ANSWER_OK : ZH_ANSWER_CANCELLED, nil);
    };
    UIViewController *front = zh_ios_front();
    c.popoverPresentationController.sourceView = front.view;
    c.popoverPresentationController.sourceRect = at;
    [front presentViewController:c animated:YES completion:nil];
}

#if ZH_USE_CAMERA
// ---- The camera screen of the system ----

@interface ZhTaker : NSObject <UIImagePickerControllerDelegate, UINavigationControllerDelegate>
@property (nonatomic, copy) zh_answer done;
@end

static ZhTaker *g_taker;

@implementation ZhTaker
- (void)imagePickerController:(UIImagePickerController *)p didFinishPickingMediaWithInfo:(NSDictionary<UIImagePickerControllerInfoKey, id> *)info {
    zh_answer done = self.done;
    [p dismissViewControllerAnimated:YES completion:nil];
    g_taker = nil;
    NSURL *movie = info[UIImagePickerControllerMediaURL];
    UIImage *image = info[UIImagePickerControllerOriginalImage];
    // To make the JPEG of a large picture takes longer than a frame.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSURL *to = movie ? keep_copy(movie) : zh_apple_place(@"photo.jpg");
        NSError *e = nil;
        if (!movie && to && ![UIImageJPEGRepresentation(image, 0.92) writeToURL:to options:0 error:&e]) to = nil;
        if (to) answer_files(@[ zh_apple_file(to) ], done);
        else done(ZH_ANSWER_FAILED, e.localizedDescription ?: @"there is no room for the file");
    });
}
- (void)imagePickerControllerDidCancel:(UIImagePickerController *)p {
    [p dismissViewControllerAnimated:YES completion:nil];
    self.done(ZH_ANSWER_CANCELLED, nil);
    g_taker = nil;
}
@end

static void take(bool movie, double max_s, zh_answer done) {
    if (g_taker) { done(ZH_ANSWER_FAILED, @"busy"); return; }
    if (![UIImagePickerController isSourceTypeAvailable:UIImagePickerControllerSourceTypeCamera]) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
    // The camera of the simulator takes photos only. To ask it for a kind that it does not have throws.
    NSString *kind = movie ? UTTypeMovie.identifier : UTTypeImage.identifier;
    if (![[UIImagePickerController availableMediaTypesForSourceType:UIImagePickerControllerSourceTypeCamera] containsObject:kind]) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
    zh_apple_when(@"Camera", done, ^{
        if (g_taker) { done(ZH_ANSWER_FAILED, @"busy"); return; }
        UIImagePickerController *p = [UIImagePickerController new];
        p.sourceType = UIImagePickerControllerSourceTypeCamera;
        p.mediaTypes = @[ kind ];
        p.videoQuality = UIImagePickerControllerQualityTypeHigh;
        if (movie && max_s > 0) p.videoMaximumDuration = max_s;
        g_taker = [ZhTaker new];
        g_taker.done = done;
        p.delegate = g_taker;
        p.modalPresentationStyle = UIModalPresentationFullScreen;
        [zh_ios_front() presentViewController:p animated:YES completion:nil];
    });
}

@interface ZhScanner : UIViewController
@property (nonatomic, copy) zh_answer done;
@property (nonatomic) ZhCamera *camera;
@property (nonatomic) AVCaptureVideoPreviewLayer *preview;
@end

@implementation ZhScanner
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.camera = [ZhCamera new];
    __weak ZhScanner *me = self;
    self.camera.onCode = ^(NSString *s) { dispatch_async(dispatch_get_main_queue(), ^{ [me end:s]; }); };
    self.preview = [AVCaptureVideoPreviewLayer layerWithSession:self.camera.session];
    self.preview.videoGravity = AVLayerVideoGravityResizeAspectFill;
    [self.view.layer addSublayer:self.preview];
    UILabel *title = [UILabel new];
    title.text = self.title;
    title.textColor = UIColor.whiteColor;
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    title.adjustsFontForContentSizeCategory = YES;
    title.numberOfLines = 0;
    title.textAlignment = NSTextAlignmentCenter;
    UIButton *close = [UIButton buttonWithType:UIButtonTypeClose primaryAction:[UIAction actionWithHandler:^(UIAction *a) { (void)a; [self end:nil]; }]];
    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    for (UIView *v in @[ title, close ]) { v.translatesAutoresizingMaskIntoConstraints = NO; [self.view addSubview:v]; }
    [NSLayoutConstraint activateConstraints:@[
        [close.topAnchor constraintEqualToAnchor:safe.topAnchor constant:12], [close.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-16],
        [close.widthAnchor constraintEqualToConstant:44], [close.heightAnchor constraintEqualToConstant:44],
        [title.topAnchor constraintEqualToAnchor:close.bottomAnchor constant:12], [title.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:24],
        [title.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-24],
    ]];
    zh_ios_camera_hold(true);
    [self.camera run:@{ @"side" : @"Back", @"codes" : @YES, @"zoom" : @1 } way:zh_ios_way()];
}
- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    self.preview.frame = self.view.bounds;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (self.preview.connection.supportsVideoOrientation) self.preview.connection.videoOrientation = (AVCaptureVideoOrientation)zh_ios_way();
#pragma clang diagnostic pop
}
- (void)end:(NSString *)code {
    zh_answer done = self.done;
    if (!done) return;
    self.done = nil;
    [self.camera stop];
    zh_ios_camera_hold(false);
    [self dismissViewControllerAnimated:YES completion:nil];
    if (code) done(ZH_ANSWER_OK, @{ @"Text" : @{ @"text" : code } });
    else done(ZH_ANSWER_CANCELLED, nil);
}
@end

static void scan(NSString *title, zh_answer done) {
    zh_apple_when(@"Camera", done, ^{
        ZhScanner *s = [ZhScanner new];
        s.title = title;
        s.done = done;
        s.modalPresentationStyle = UIModalPresentationFullScreen;
        [zh_ios_front() presentViewController:s animated:YES completion:nil];
    });
}
#endif
#else
@interface ZhPanelAsk : NSObject
@property (nonatomic, strong) NSSavePanel *panel;
@property (nonatomic, weak) NSWindow *parent;
@property (nonatomic, copy) zh_answer done;
@property (nonatomic, copy) NSArray<NSDictionary *> *(^read_files)(NSSavePanel *p);
@property (nonatomic) BOOL finished;
@property (nonatomic) BOOL hidden;
@end

@implementation ZhPanelAsk
@end

static NSMutableArray<ZhPanelAsk *> *g_open_panels;
static bool g_pick_hidden;

static bool has_open_panel_on(NSWindow *w) {
    for (ZhPanelAsk *entry in g_open_panels) {
        if (!entry.finished && entry.parent == w) return true;
    }
    return false;
}

static NSWindow *sheet_parent(uint64_t window_id, bool *out_unavailable, bool *out_busy) {
    *out_unavailable = false;
    *out_busy = false;
    if (window_id != 0ull) {
        uint64_t raw = zh_window_native(window_id);
        NSWindow *w = raw ? (__bridge NSWindow *)(void *)(uintptr_t)raw : nil;
        if (!w || (!g_pick_hidden && !w.isVisible)) {
            *out_unavailable = true;
            return nil;
        }
        if ((!g_pick_hidden && w.attachedSheet != nil) || (g_pick_hidden && has_open_panel_on(w))) {
            *out_busy = true;
            return nil;
        }
        return w;
    }
    NSWindow *w = NSApp.keyWindow ?: NSApp.mainWindow;
    return w && w.visible && !w.attachedSheet ? w : nil;
}

static void set_start_dir(NSSavePanel *p, NSString *start) {
    BOOL isDir = NO;
    if (start.length && [NSFileManager.defaultManager fileExistsAtPath:start isDirectory:&isDir] && isDir) {
        p.directoryURL = [NSURL fileURLWithPath:start isDirectory:YES];
    }
}

static void configure_panel(NSSavePanel *p, NSString *start, NSString *prompt, NSString *message) {
    set_start_dir(p, start);
    if (prompt.length) p.prompt = prompt;
    if (message.length) p.message = message;
}

static void finish_panel(ZhPanelAsk *entry, NSModalResponse r) {
    if (!entry || entry.finished) return;
    entry.finished = YES;
    [g_open_panels removeObject:entry];
    NSSavePanel *p = entry.panel;
    zh_answer done = entry.done;
    NSArray<NSDictionary *> *(^read_files)(NSSavePanel *) = entry.read_files;
    entry.panel = nil;
    entry.parent = nil;
    entry.done = nil;
    entry.read_files = nil;
    if (!done) return;
    NSArray<NSDictionary *> *files = (r == NSModalResponseOK && p && read_files) ? read_files(p) : @[];
    answer_files(files, done);
}

static void cancel_panel_entry(ZhPanelAsk *entry) {
    if (!entry || entry.finished) return;
    NSSavePanel *p = entry.panel;
    NSWindow *parent = entry.parent;
    BOOL hidden = entry.hidden;
    if (!hidden && p) {
        if (parent) [parent endSheet:p returnCode:NSModalResponseCancel];
        else [p cancel:nil];
    }
    finish_panel(entry, NSModalResponseCancel);
}

void zh_apple_pick_cancel_all(void) {
    if (!NSThread.isMainThread || !g_open_panels.count) return;
    for (ZhPanelAsk *entry in [g_open_panels copy]) cancel_panel_entry(entry);
}

void zh_apple_pick_window_closing(void *native_window) {
    if (!NSThread.isMainThread || !native_window || !g_open_panels.count) return;
    NSWindow *w = (__bridge NSWindow *)native_window;
    for (ZhPanelAsk *entry in [g_open_panels copy]) {
        if (entry.parent == w) cancel_panel_entry(entry);
    }
}

void zh_apple_pick_test_hidden(int on) {
    if (!NSThread.isMainThread) return;
    g_pick_hidden = on != 0;
}

static void run_panel(NSSavePanel *p, NSWindow *parent, zh_answer done, NSArray<NSDictionary *> *(^read_files)(NSSavePanel *p)) {
    if (!g_open_panels) g_open_panels = [NSMutableArray array];
    ZhPanelAsk *entry = [ZhPanelAsk new];
    entry.panel = p;
    entry.parent = parent;
    entry.done = done;
    entry.read_files = read_files;
    entry.hidden = g_pick_hidden;
    [g_open_panels addObject:entry];
    if (g_pick_hidden) return;
    if (parent) [p beginSheetModalForWindow:parent completionHandler:^(NSModalResponse r) { finish_panel(entry, r); }];
    else [p beginWithCompletionHandler:^(NSModalResponse r) { finish_panel(entry, r); }];
}

static NSWindow *resolve_parent_or_reply(uint64_t window_id, zh_answer done, bool *ok) {
    bool unavailable = false, busy = false;
    NSWindow *parent = sheet_parent(window_id, &unavailable, &busy);
    if (unavailable) { done(ZH_ANSWER_UNAVAILABLE, nil); *ok = false; return nil; }
    if (busy) { done(ZH_ANSWER_FAILED, @"busy"); *ok = false; return nil; }
    *ok = true;
    return parent;
}

static void pick(NSArray<UTType *> *types, bool many, NSString *start, uint64_t window_id, NSString *prompt, NSString *message, zh_answer done) {
    bool ok = false;
    NSWindow *parent = resolve_parent_or_reply(window_id, done, &ok);
    if (!ok) return;
    if (g_pick_hidden) { run_panel(nil, parent, done, nil); return; }
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.canChooseFiles = YES;
    p.canChooseDirectories = NO;
    p.allowsMultipleSelection = many;
    if (types.count) p.allowedContentTypes = types;
    configure_panel(p, start, prompt, message);
    run_panel(p, parent, done, ^NSArray<NSDictionary *> *(NSSavePanel *panel) {
        NSMutableArray *files = [NSMutableArray array];
        for (NSURL *u in ((NSOpenPanel *)panel).URLs) [files addObject:zh_apple_file(u)];
        return files;
    });
}

static void pick_folder(NSString *start, bool can_create, uint64_t window_id, NSString *prompt, NSString *message, zh_answer done) {
    bool ok = false;
    NSWindow *parent = resolve_parent_or_reply(window_id, done, &ok);
    if (!ok) return;
    if (g_pick_hidden) { run_panel(nil, parent, done, nil); return; }
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.canChooseFiles = NO;
    p.canChooseDirectories = YES;
    p.canCreateDirectories = can_create;
    p.allowsMultipleSelection = NO;
    configure_panel(p, start, prompt, message);
    run_panel(p, parent, done, ^NSArray<NSDictionary *> *(NSSavePanel *panel) {
        if (!panel.URL.path.length) return @[];
        return @[ @{ @"path" : panel.URL.path, @"name" : panel.URL.lastPathComponent ?: @"", @"mime" : @"inode/directory" } ];
    });
}

static void save_file(NSString *name, NSString *start, NSArray<UTType *> *types, zh_answer done) {
    bool ok = false;
    NSWindow *parent = resolve_parent_or_reply(0ull, done, &ok);
    if (!ok) return;
    if (g_pick_hidden) { run_panel(nil, parent, done, nil); return; }
    NSSavePanel *p = [NSSavePanel savePanel];
    p.canCreateDirectories = YES;
    if (name.length) p.nameFieldStringValue = name;
    if (types.count) p.allowedContentTypes = types;
    configure_panel(p, start, nil, nil);
    run_panel(p, parent, done, ^NSArray<NSDictionary *> *(NSSavePanel *panel) {
        if (!panel.URL.path.length) return @[];
        return @[ zh_apple_file(panel.URL) ];
    });
}

static void reveal_file(NSString *path, zh_answer done) {
    if (!path.length || ![NSFileManager.defaultManager fileExistsAtPath:path]) {
        done(ZH_ANSWER_OK, @"Missing");
        return;
    }
    [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:path] ]];
    done(ZH_ANSWER_OK, nil);
}

@interface ZhShare : NSObject <NSSharingServicePickerDelegate>
@property (nonatomic, copy) zh_answer done;
@end

static ZhShare *g_share;

@implementation ZhShare
- (void)sharingServicePicker:(NSSharingServicePicker *)p didChooseSharingService:(NSSharingService *)s {
    (void)p;
    self.done(s ? ZH_ANSWER_OK : ZH_ANSWER_CANCELLED, nil);
    g_share = nil;
}
@end

static void share(NSArray *things, CGRect at, zh_answer done) {
    if (g_share) { done(ZH_ANSWER_FAILED, @"busy"); return; }
    NSView *v = (NSApp.keyWindow ?: NSApp.mainWindow).contentView;
    if (!v) { done(ZH_ANSWER_CANCELLED, nil); return; }
    NSSharingServicePicker *p = [[NSSharingServicePicker alloc] initWithItems:things];
    g_share = [ZhShare new];
    g_share.done = done;
    p.delegate = g_share;
    if (!v.isFlipped) at.origin.y = v.bounds.size.height - at.origin.y - at.size.height;
    [p showRelativeToRect:at ofView:v preferredEdge:NSRectEdgeMinY];
}
#endif

bool zh_apple_pick(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"Share"]) {
        NSArray *things = things_to_share(a);
        if (things.count) share(things, zh_apple_rect(a[@"at"]), done);
        else done(ZH_ANSWER_FAILED, @"nothing to share");
        return true;
    }
    if ([op isEqualToString:@"PickPhoto"]) {
#if TARGET_OS_IOS
        pick_photo([a[@"many"] boolValue], done);
#else
        pick(@[ UTTypeImage ], [a[@"many"] boolValue], nil, 0ull, nil, nil, done);
#endif
        return true;
    }
    if ([op isEqualToString:@"PickFile"]) {
#if TARGET_OS_IOS
        pick_file(types_of(a[@"types"]), [a[@"many"] boolValue], opt_str(a[@"start"]), done);
#else
        pick(types_of(a[@"types"]), [a[@"many"] boolValue], opt_str(a[@"start"]), opt_u64(a[@"window_id"]), opt_str(a[@"prompt"]), opt_str(a[@"message"]), done);
#endif
        return true;
    }
    if ([op isEqualToString:@"PickFolder"]) {
#if TARGET_OS_IOS
        pick_folder(opt_str(a[@"start"]), done);
#else
        pick_folder(opt_str(a[@"start"]), [a[@"can_create"] boolValue], opt_u64(a[@"window_id"]), opt_str(a[@"prompt"]), opt_str(a[@"message"]), done);
#endif
        return true;
    }
#if !TARGET_OS_IOS
    if ([op isEqualToString:@"SaveFile"]) {
        save_file(opt_str(a[@"name"]), opt_str(a[@"start"]), types_of(a[@"types"]), done);
        return true;
    }
    if ([op isEqualToString:@"RevealFile"]) {
        reveal_file(a[@"path"], done);
        return true;
    }
#endif
#if TARGET_OS_IOS && ZH_USE_CAMERA
    if ([op isEqualToString:@"TakePhoto"]) { take(false, 0, done); return true; }
    if ([op isEqualToString:@"TakeVideo"]) { take(true, [a[@"max_s"] doubleValue], done); return true; }
    if ([op isEqualToString:@"ScanCode"]) { scan(a[@"title"], done); return true; }
#endif
    return false;
}
