#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>
#import <UserNotifications/UserNotifications.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "window_ios.h"

// Keep in sync with core/wire.zig
static const uint32_t ZR_IOS_IN_DOWN = 1;
static const uint32_t ZR_IOS_IN_UP = 2;
static const uint32_t ZR_IOS_IN_MOVE = 3;
static const uint32_t ZR_IOS_IN_KEY_DOWN = 5;
static const uint32_t ZR_IOS_IN_KEY_UP = 6;
static const uint32_t ZR_IOS_IN_POINTER_CANCEL = 8;
static const uint32_t ZR_IOS_MOD_SHIFT = 1;
static const uint32_t ZR_IOS_MOD_CTRL = 2;
static const uint32_t ZR_IOS_MOD_ALT = 4;
static const uint32_t ZR_IOS_MOD_META = 8;
static const uint32_t ZR_IOS_APP_LIGHT = 0;
static const uint32_t ZR_IOS_APP_DARK = 1;
static const uint32_t ZR_IOS_APP_FLAG_ACCENT = 1;
static const uint32_t ZR_IOS_APP_FLAG_HIGH_CONTRAST = 2;
static const uint32_t ZR_IOS_APP_FLAG_REDUCE_TRANSPARENCY = 4;
static const uint32_t ZR_IOS_APP_FLAG_REDUCE_MOTION = 8;

static zr_ios_callbacks g_cbs = {0};
static void *g_user = NULL;
static int g_active = 0;
static int g_visible = 0;
static uint32_t g_bg_rgb = 0;
static int g_bg_set = 0;
static float g_kb_height = 0.0f;
static BOOL g_launcher_started = NO;

static uint64_t now_uptime_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static uint32_t mods_from_flags(UIKeyModifierFlags flags) {
    uint32_t m = 0;
    if (flags & UIKeyModifierShift) m |= ZR_IOS_MOD_SHIFT;
    if (flags & UIKeyModifierControl) m |= ZR_IOS_MOD_CTRL;
    if (flags & UIKeyModifierAlternate) m |= ZR_IOS_MOD_ALT;
    if (flags & UIKeyModifierCommand) m |= ZR_IOS_MOD_META;
    return m;
}

static void sample_traits(UITraitCollection *traits, uint32_t *out_scheme, uint32_t *out_flags, uint32_t *out_accent) {
    uint32_t scheme = ZR_IOS_APP_LIGHT;
    if (traits && traits.userInterfaceStyle == UIUserInterfaceStyleDark) {
        scheme = ZR_IOS_APP_DARK;
    }
    uint32_t flags = 0;
    if (traits && traits.accessibilityContrast == UIAccessibilityContrastHigh) {
        flags |= ZR_IOS_APP_FLAG_HIGH_CONTRAST;
    }
    if (UIAccessibilityIsReduceTransparencyEnabled()) {
        flags |= ZR_IOS_APP_FLAG_REDUCE_TRANSPARENCY;
    }
    if (UIAccessibilityIsReduceMotionEnabled()) {
        flags |= ZR_IOS_APP_FLAG_REDUCE_MOTION;
    }
    uint32_t accent = 0x007AFF;
    UIColor *tint = [UIColor tintColor];
    if (tint) {
        CGFloat r = 0, g = 0, b = 0, a = 0;
        if ([tint getRed:&r green:&g blue:&b alpha:&a]) {
            uint32_t ri = (uint32_t)(fmin(fmax(r, 0.0), 1.0) * 255.0 + 0.5);
            uint32_t gi = (uint32_t)(fmin(fmax(g, 0.0), 1.0) * 255.0 + 0.5);
            uint32_t bi = (uint32_t)(fmin(fmax(b, 0.0), 1.0) * 255.0 + 0.5);
            accent = (ri << 16) | (gi << 8) | bi;
            flags |= ZR_IOS_APP_FLAG_ACCENT;
        }
    }
    if (out_scheme) *out_scheme = scheme;
    if (out_flags) *out_flags = flags;
    if (out_accent) *out_accent = accent;
}

@interface ZrIosTextPosition : UITextPosition
@property (nonatomic) NSInteger index;
+ (instancetype)pos:(NSInteger)i;
@end

@implementation ZrIosTextPosition
+ (instancetype)pos:(NSInteger)i {
    ZrIosTextPosition *p = [[ZrIosTextPosition alloc] init];
    p.index = i;
    return p;
}
@end

@interface ZrIosTextRange : UITextRange
@property (nonatomic) NSRange range;
+ (instancetype)withRange:(NSRange)r;
@end

@implementation ZrIosTextRange
+ (instancetype)withRange:(NSRange)r {
    ZrIosTextRange *tr = [[ZrIosTextRange alloc] init];
    tr.range = r;
    return tr;
}
- (UITextPosition *)start { return [ZrIosTextPosition pos:(NSInteger)self.range.location]; }
- (UITextPosition *)end { return [ZrIosTextPosition pos:(NSInteger)(self.range.location + self.range.length)]; }
- (BOOL)isEmpty { return self.range.length == 0; }
@end

static inline ZrIosTextPosition *as_text_position(UITextPosition *pos) {
    return [pos isKindOfClass:[ZrIosTextPosition class]] ? (ZrIosTextPosition *)pos : nil;
}

@class ZrowuiMetalView;

@interface ZrIosDisplayLinkProxy : NSObject
@property (nonatomic, weak) ZrowuiMetalView *target;
- (instancetype)initWithTarget:(ZrowuiMetalView *)target;
- (void)onDisplayLink:(CADisplayLink *)link;
@end

@interface ZrowuiMetalView : UIView <UITextInput, UIKeyInput> {
@public
    CADisplayLink *_displayLink;
    UITouch *_primaryTouch;
    BOOL _secureEntry;
    NSString *_markedText;
    NSRange _markedSel;
    __weak id<UITextInputDelegate> _inputDelegate;
    UITextInputStringTokenizer *_tokenizer;
}
- (void)startDisplayLinkIfNeeded;
- (void)invalidateDisplayLink;
- (void)onDisplayLink:(CADisplayLink *)link;
- (void)setPaused:(BOOL)paused;
- (void)notifyResize;
- (void)discardMarked;
- (void)setSecure:(BOOL)secure;
@end

@implementation ZrIosDisplayLinkProxy
- (instancetype)initWithTarget:(ZrowuiMetalView *)target {
    self = [super init];
    if (self) _target = target;
    return self;
}
- (void)onDisplayLink:(CADisplayLink *)link {
    ZrowuiMetalView *target = _target;
    if (target) {
        [target onDisplayLink:link];
    } else {
        [link invalidate];
    }
}
@end

static ZrowuiMetalView *g_view = nil;
static UIWindow *g_window = nil;

@implementation ZrowuiMetalView

@synthesize inputDelegate = _inputDelegate;
@synthesize markedTextStyle;

+ (Class)layerClass {
    return [CAMetalLayer class];
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.opaque = YES;
    self.multipleTouchEnabled = NO;
    self.userInteractionEnabled = YES;
    self.contentScaleFactor = [UIScreen mainScreen].scale;
    CAMetalLayer *ml = (CAMetalLayer *)self.layer;
    ml.pixelFormat = MTLPixelFormatBGRA8Unorm;
    ml.framebufferOnly = NO; // allow zrowui_window_read_pixels readback
    ml.opaque = YES;
    ml.contentsScale = self.contentScaleFactor;
    _tokenizer = [[UITextInputStringTokenizer alloc] initWithTextInput:self];
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onKeyboardFrame:) name:UIKeyboardWillChangeFrameNotification object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onKeyboardHide:) name:UIKeyboardWillHideNotification object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onA11yChanged:) name:UIAccessibilityReduceMotionStatusDidChangeNotification object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onA11yChanged:) name:UIAccessibilityReduceTransparencyStatusDidChangeNotification object:nil];
    if (g_bg_set) {
        self.backgroundColor = [UIColor colorWithRed:(g_bg_rgb & 0xff) / 255.0
                                               green:((g_bg_rgb >> 8) & 0xff) / 255.0
                                                blue:((g_bg_rgb >> 16) & 0xff) / 255.0
                                               alpha:1.0];
    } else {
        self.backgroundColor = [UIColor blackColor];
    }
    return self;
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [self invalidateDisplayLink];
}

- (void)invalidateDisplayLink {
    if (_displayLink) {
        [_displayLink invalidate];
        _displayLink = nil;
    }
}

- (void)startDisplayLinkIfNeeded {
    if (_displayLink) return;
    ZrIosDisplayLinkProxy *proxy = [[ZrIosDisplayLinkProxy alloc] initWithTarget:self];
    _displayLink = [CADisplayLink displayLinkWithTarget:proxy selector:@selector(onDisplayLink:)];
    _displayLink.paused = YES;
    [_displayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

- (void)setPaused:(BOOL)paused {
    [self startDisplayLinkIfNeeded];
    _displayLink.paused = paused;
}

- (void)onDisplayLink:(CADisplayLink *)link {
    if (g_cbs.on_frame && g_user) {
        g_cbs.on_frame(g_user, link.timestamp, link.targetTimestamp, link.duration, now_uptime_ns());
    }
}

- (void)notifyResize {
    CAMetalLayer *ml = (CAMetalLayer *)self.layer;
    CGFloat scale = self.window ? self.window.screen.scale : [UIScreen mainScreen].scale;
    if (scale <= 0.0) scale = 1.0;
    self.contentScaleFactor = scale;
    ml.contentsScale = scale;
    CGSize pt = self.bounds.size;
    uint32_t w_px = (uint32_t)llround(fmax(pt.width, 0.0) * scale);
    uint32_t h_px = (uint32_t)llround(fmax(pt.height, 0.0) * scale);
    ml.drawableSize = CGSizeMake(w_px, h_px);
    if (g_cbs.on_resize && g_user && w_px > 0 && h_px > 0) {
        UIEdgeInsets sa = self.safeAreaInsets;
        g_cbs.on_resize(g_user, w_px, h_px, (float)scale,
                        (float)sa.top, (float)sa.right, (float)sa.bottom, (float)sa.left,
                        g_kb_height);
    }
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self notifyResize];
}

- (void)safeAreaInsetsDidChange {
    [super safeAreaInsetsDidChange];
    [self notifyResize];
}

- (void)traitCollectionDidChange:(UITraitCollection *)previousTraitCollection {
    [super traitCollectionDidChange:previousTraitCollection];
    (void)previousTraitCollection;
    [self pushAppearance];
}

- (void)onA11yChanged:(NSNotification *)note {
    (void)note;
    [self pushAppearance];
}

- (void)pushAppearance {
    if (!g_cbs.on_appearance || !g_user) return;
    uint32_t scheme = 0, flags = 0, accent = 0;
    sample_traits(self.traitCollection, &scheme, &flags, &accent);
    g_cbs.on_appearance(g_user, scheme, flags, accent);
}

- (void)onKeyboardFrame:(NSNotification *)note {
    CGRect endFrame = [note.userInfo[UIKeyboardFrameEndUserInfoKey] CGRectValue];
    CGRect local = [self convertRect:endFrame fromView:nil];
    CGRect overlap = CGRectIntersection(self.bounds, local);
    float kb = CGRectIsNull(overlap) ? 0.0f : (float)overlap.size.height;
    if (kb != g_kb_height) {
        g_kb_height = kb;
        [self notifyResize];
    }
}

- (void)onKeyboardHide:(NSNotification *)note {
    (void)note;
    if (g_kb_height != 0.0f) {
        g_kb_height = 0.0f;
        [self notifyResize];
    }
}

// --- Touch input -----------------------------------------------------------

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (!_primaryTouch) {
        _primaryTouch = touches.anyObject;
    }
    if (_primaryTouch && [touches containsObject:_primaryTouch] && g_cbs.on_touch && g_user) {
        CGPoint p = [_primaryTouch locationInView:self];
        uint64_t ts = (uint64_t)(_primaryTouch.timestamp * 1e9);
        g_cbs.on_touch(g_user, ZR_IOS_IN_DOWN, (float)p.x, (float)p.y, ts, 0);
    }
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_primaryTouch && [touches containsObject:_primaryTouch] && g_cbs.on_touch && g_user) {
        CGPoint p = [_primaryTouch locationInView:self];
        uint64_t ts = (uint64_t)(_primaryTouch.timestamp * 1e9);
        g_cbs.on_touch(g_user, ZR_IOS_IN_MOVE, (float)p.x, (float)p.y, ts, 0);
    }
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_primaryTouch && [touches containsObject:_primaryTouch]) {
        CGPoint p = [_primaryTouch locationInView:self];
        uint64_t ts = (uint64_t)(_primaryTouch.timestamp * 1e9);
        _primaryTouch = nil;
        if (g_cbs.on_touch && g_user) {
            g_cbs.on_touch(g_user, ZR_IOS_IN_UP, (float)p.x, (float)p.y, ts, 0);
        }
    }
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    if (_primaryTouch && [touches containsObject:_primaryTouch]) {
        CGPoint p = [_primaryTouch locationInView:self];
        uint64_t ts = (uint64_t)(_primaryTouch.timestamp * 1e9);
        _primaryTouch = nil;
        if (g_cbs.on_touch && g_user) {
            g_cbs.on_touch(g_user, ZR_IOS_IN_POINTER_CANCEL, (float)p.x, (float)p.y, ts, 0);
        }
    }
}

// --- Hardware keys ---------------------------------------------------------

- (void)forwardPresses:(NSSet<UIPress *> *)presses kind:(uint32_t)kind {
    if (!g_cbs.on_key || !g_user) return;
    for (UIPress *press in presses) {
        UIKey *key = press.key;
        if (!key) continue;
        uint32_t hid = (uint32_t)key.keyCode;
        uint32_t mods = mods_from_flags(key.modifierFlags);
        const char *chars = key.characters.UTF8String;
        const char *plain = key.charactersIgnoringModifiers.UTF8String;
        uint64_t ts = (uint64_t)(press.timestamp * 1e9);
        g_cbs.on_key(g_user, kind, hid, mods,
                     chars ? chars : "", chars ? (uint32_t)strlen(chars) : 0,
                     plain ? plain : "", plain ? (uint32_t)strlen(plain) : 0, ts);
    }
}

- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    [self forwardPresses:presses kind:ZR_IOS_IN_KEY_DOWN];
    [super pressesBegan:presses withEvent:event];
}

- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    [self forwardPresses:presses kind:ZR_IOS_IN_KEY_UP];
    [super pressesEnded:presses withEvent:event];
}

// --- UITextInput / UIKeyInput ----------------------------------------------

- (BOOL)canBecomeFirstResponder { return YES; }
- (BOOL)hasText { return YES; }
- (BOOL)isSecureTextEntry { return _secureEntry; }
- (void)setSecure:(BOOL)secure { _secureEntry = secure; }
- (void)discardMarked { _markedText = nil; _markedSel = NSMakeRange(0, 0); }

- (void)insertText:(NSString *)text {
    _markedText = nil;
    if (!g_cbs.on_text_insert || !g_user || !text) return;
    const char *utf8 = text.UTF8String;
    if (utf8) g_cbs.on_text_insert(g_user, utf8, (uint32_t)strlen(utf8));
}

- (void)deleteBackward {
    if (g_cbs.on_text_delete_backward && g_user) {
        g_cbs.on_text_delete_backward(g_user);
    }
}

- (void)setMarkedText:(NSString *)markedText selectedRange:(NSRange)selectedRange {
    _markedText = markedText;
    _markedSel = selectedRange;
    if (!g_cbs.on_text_mark || !g_user) return;
    const char *utf8 = markedText ? markedText.UTF8String : "";
    g_cbs.on_text_mark(g_user, utf8 ? utf8 : "", utf8 ? (uint32_t)strlen(utf8) : 0,
                       (uint32_t)selectedRange.location, (uint32_t)selectedRange.length);
}

- (void)unmarkText {
    _markedText = nil;
    if (g_cbs.on_text_unmark && g_user) g_cbs.on_text_unmark(g_user);
}

- (UITextRange *)markedTextRange {
    if (!_markedText || _markedText.length == 0) return nil;
    return [ZrIosTextRange withRange:NSMakeRange(0, _markedText.length)];
}

- (UITextRange *)selectedTextRange { return [ZrIosTextRange withRange:_markedSel]; }
- (void)setSelectedTextRange:(UITextRange *)selectedTextRange { (void)selectedTextRange; }
- (NSString *)textInRange:(UITextRange *)range { (void)range; return _markedText ?: @""; }
- (void)replaceRange:(UITextRange *)range withText:(NSString *)text { (void)range; [self insertText:text]; }
- (UITextPosition *)beginningOfDocument { return [ZrIosTextPosition pos:0]; }
- (UITextPosition *)endOfDocument { return [ZrIosTextPosition pos:(NSInteger)(_markedText ? _markedText.length : 0)]; }
- (UITextRange *)textRangeFromPosition:(UITextPosition *)from toPosition:(UITextPosition *)to {
    ZrIosTextPosition *pf = as_text_position(from);
    ZrIosTextPosition *pt = as_text_position(to);
    if (!pf || !pt) return nil;
    NSInteger a = pf.index;
    NSInteger b = pt.index;
    if (a > b) { NSInteger t = a; a = b; b = t; }
    if (a < 0) a = 0;
    if (b < a) b = a;
    return [ZrIosTextRange withRange:NSMakeRange((NSUInteger)a, (NSUInteger)(b - a))];
}
- (UITextPosition *)positionFromPosition:(UITextPosition *)pos offset:(NSInteger)offset {
    ZrIosTextPosition *p = as_text_position(pos);
    if (!p) return nil;
    NSInteger base = p.index;
    if ((offset > 0 && base > NSIntegerMax - offset) || (offset < 0 && base < NSIntegerMin - offset)) return nil;
    NSInteger idx = base + offset;
    return idx < 0 ? nil : [ZrIosTextPosition pos:idx];
}
- (UITextPosition *)positionFromPosition:(UITextPosition *)pos inDirection:(UITextLayoutDirection)dir offset:(NSInteger)offset {
    (void)dir;
    return [self positionFromPosition:pos offset:offset];
}
- (NSComparisonResult)comparePosition:(UITextPosition *)pos toPosition:(UITextPosition *)other {
    ZrIosTextPosition *pa = as_text_position(pos);
    ZrIosTextPosition *pb = as_text_position(other);
    if (!pa || !pb) return NSOrderedSame;
    NSInteger a = pa.index;
    NSInteger b = pb.index;
    return a < b ? NSOrderedAscending : (a > b ? NSOrderedDescending : NSOrderedSame);
}
- (NSInteger)offsetFromPosition:(UITextPosition *)from toPosition:(UITextPosition *)to {
    ZrIosTextPosition *pf = as_text_position(from);
    ZrIosTextPosition *pt = as_text_position(to);
    if (!pf || !pt) return 0;
    return pt.index - pf.index;
}
- (id<UITextInputTokenizer>)tokenizer { return _tokenizer; }
- (UITextPosition *)positionWithinRange:(UITextRange *)range farthestInDirection:(UITextLayoutDirection)dir {
    return (dir == UITextLayoutDirectionLeft || dir == UITextLayoutDirectionUp) ? range.start : range.end;
}
- (UITextRange *)characterRangeByExtendingPosition:(UITextPosition *)pos inDirection:(UITextLayoutDirection)dir {
    (void)dir;
    ZrIosTextPosition *p = as_text_position(pos);
    if (!p || p.index < 0) return nil;
    return [ZrIosTextRange withRange:NSMakeRange((NSUInteger)p.index, 0)];
}
- (NSWritingDirection)baseWritingDirectionForPosition:(UITextPosition *)pos inDirection:(UITextStorageDirection)dir {
    (void)pos; (void)dir; return NSWritingDirectionNatural;
}
- (void)setBaseWritingDirection:(NSWritingDirection)dir forRange:(UITextRange *)range { (void)dir; (void)range; }
- (CGRect)firstRectForRange:(UITextRange *)range { (void)range; return CGRectZero; }
- (CGRect)caretRectForPosition:(UITextPosition *)pos { (void)pos; return CGRectZero; }
- (NSArray<UITextSelectionRect *> *)selectionRectsForRange:(UITextRange *)range { (void)range; return @[]; }
- (UITextPosition *)closestPositionToPoint:(CGPoint)point { (void)point; return [ZrIosTextPosition pos:0]; }
- (UITextPosition *)closestPositionToPoint:(CGPoint)point withinRange:(UITextRange *)range { (void)point; (void)range; return [ZrIosTextPosition pos:0]; }
- (UITextRange *)characterRangeAtPoint:(CGPoint)point { (void)point; return nil; }

@end

// --- ViewController & AppDelegate ------------------------------------------

@interface ZrowuiViewController : UIViewController
@end

@implementation ZrowuiViewController
- (void)loadView {
    CGRect bounds = [UIScreen mainScreen].bounds;
    g_view = [[ZrowuiMetalView alloc] initWithFrame:bounds];
    g_view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.view = g_view;
}
- (UIStatusBarStyle)preferredStatusBarStyle {
    return self.traitCollection.userInterfaceStyle == UIUserInterfaceStyleDark
        ? UIStatusBarStyleLightContent
        : UIStatusBarStyleDarkContent;
}
@end

typedef int (*zr_blisk_ios_main_fn)(int argc, char **argv);

static void *blisk_launcher_thread(void *arg) {
    (void)arg;
    pthread_setname_np("zrowui-blisk-main");
    zr_blisk_ios_main_fn entry = (zr_blisk_ios_main_fn)dlsym(RTLD_DEFAULT, "zrw_blisk_ios_main");
    if (!entry) {
        void *handle = dlopen("@rpath/libzrowui_blisk_launcher.dylib", RTLD_NOW | RTLD_LOCAL);
        if (handle) {
            entry = (zr_blisk_ios_main_fn)dlsym(handle, "zrw_blisk_ios_main");
        } else {
            fprintf(stderr, "zrowui ios: dlopen libzrowui_blisk_launcher.dylib failed: %s\n", dlerror());
        }
    }
    if (!entry) {
        fprintf(stderr, "zrowui ios: symbol zrw_blisk_ios_main not found\n");
        return NULL;
    }
    char *argv[] = { (char *)"zrowui-ios", NULL };
    (void)entry(1, argv);
    return NULL;
}

static void start_launcher_once(void) {
    if (g_launcher_started) return;
    g_launcher_started = YES;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, (size_t)8 << 20);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    int rc = pthread_create(&th, &attr, blisk_launcher_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        fprintf(stderr, "zrowui ios: failed to spawn zrowui-blisk-main thread (errno %d)\n", rc);
    }
}

@interface ZrowuiAppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation ZrowuiAppDelegate

- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
    (void)application;
    (void)launchOptions;
    if (g_cbs.on_main_init) g_cbs.on_main_init();
    CGRect bounds = [UIScreen mainScreen].bounds;
    UIWindow *win = [[UIWindow alloc] initWithFrame:bounds];
    win.rootViewController = [[ZrowuiViewController alloc] init];
    self.window = win;
    g_window = win;
    g_active = 1;
    g_visible = 1;
    [win makeKeyAndVisible];
    if (g_view) {
        [g_view startDisplayLinkIfNeeded];
        [g_view notifyResize];
    }
    start_launcher_once();
    return YES;
}

- (void)applicationDidBecomeActive:(UIApplication *)application {
    (void)application;
    g_active = 1;
    g_visible = 1;
    if (g_cbs.on_lifecycle && g_user) g_cbs.on_lifecycle(g_user, 1, 1);
}

- (void)applicationWillResignActive:(UIApplication *)application {
    (void)application;
    g_active = 0;
    if (g_cbs.on_lifecycle && g_user) g_cbs.on_lifecycle(g_user, 0, (uint32_t)g_visible);
}

- (void)applicationDidEnterBackground:(UIApplication *)application {
    (void)application;
    g_active = 0;
    g_visible = 0;
    if (g_view) [g_view setPaused:YES];
    if (g_cbs.on_lifecycle && g_user) g_cbs.on_lifecycle(g_user, 0, 0);
}

- (void)applicationWillEnterForeground:(UIApplication *)application {
    (void)application;
    g_visible = 1;
    if (g_cbs.on_lifecycle && g_user) g_cbs.on_lifecycle(g_user, (uint32_t)g_active, 1);
}

- (void)applicationWillTerminate:(UIApplication *)application {
    (void)application;
    g_active = 0;
    g_visible = 0;
    if (g_cbs.on_lifecycle && g_user) g_cbs.on_lifecycle(g_user, 0, 0);
}

@end

// --- C API called by window_backend.zig ------------------------------------

void zr_ios_set_callbacks(const zr_ios_callbacks *cbs) {
    if (cbs) g_cbs = *cbs;
}

void *zr_ios_metal_layer(void) {
    if (!g_view) return NULL;
    return (__bridge void *)g_view.layer;
}

void zr_ios_layer_configure(void *mtl_device, uint32_t *out_w, uint32_t *out_h, float *out_scale) {
    if (!g_view) {
        if (out_w) *out_w = 0;
        if (out_h) *out_h = 0;
        if (out_scale) *out_scale = 1.0f;
        return;
    }
    CAMetalLayer *ml = (CAMetalLayer *)g_view.layer;
    if (mtl_device) ml.device = (__bridge id<MTLDevice>)mtl_device;
    CGFloat scale = g_view.window ? g_view.window.screen.scale : [UIScreen mainScreen].scale;
    if (scale <= 0.0) scale = 1.0;
    ml.contentsScale = scale;
    CGSize pt = g_view.bounds.size;
    uint32_t w = (uint32_t)llround(fmax(pt.width, 0.0) * scale);
    uint32_t h = (uint32_t)llround(fmax(pt.height, 0.0) * scale);
    ml.drawableSize = CGSizeMake(w, h);
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    if (out_scale) *out_scale = (float)scale;
}

void zr_ios_set_user(void *user) {
    g_user = user;
}

void zr_ios_set_paused(int paused) {
    if (g_view) [g_view setPaused:(paused != 0)];
}

void zr_ios_set_bg(uint32_t rgb) {
    g_bg_rgb = rgb;
    g_bg_set = 1;
    if (g_view) {
        g_view.backgroundColor = [UIColor colorWithRed:(rgb & 0xff) / 255.0
                                                 green:((rgb >> 8) & 0xff) / 255.0
                                                  blue:((rgb >> 16) & 0xff) / 255.0
                                                 alpha:1.0];
    }
}

void zr_ios_metrics(float *out_w, float *out_h, float *out_scale, float *out_st, float *out_sr, float *out_sb, float *out_sl, float *out_kb) {
    CGRect b = g_view ? g_view.bounds : [UIScreen mainScreen].bounds;
    CGFloat s = (g_view && g_view.window) ? g_view.window.screen.scale : [UIScreen mainScreen].scale;
    UIEdgeInsets sa = g_view ? g_view.safeAreaInsets : UIEdgeInsetsZero;
    if (out_w) *out_w = (float)b.size.width;
    if (out_h) *out_h = (float)b.size.height;
    if (out_scale) *out_scale = (float)(s > 0.0 ? s : 1.0);
    if (out_st) *out_st = (float)sa.top;
    if (out_sr) *out_sr = (float)sa.right;
    if (out_sb) *out_sb = (float)sa.bottom;
    if (out_sl) *out_sl = (float)sa.left;
    if (out_kb) *out_kb = g_kb_height;
}

int zr_ios_display_info(float *out_x, float *out_y, float *out_w, float *out_h, float *out_scale) {
    CGRect b = [UIScreen mainScreen].bounds;
    CGFloat s = [UIScreen mainScreen].scale;
    if (out_x) *out_x = (float)b.origin.x;
    if (out_y) *out_y = (float)b.origin.y;
    if (out_w) *out_w = (float)b.size.width;
    if (out_h) *out_h = (float)b.size.height;
    if (out_scale) *out_scale = (float)(s > 0.0 ? s : 1.0);
    return 1;
}

void zr_ios_appearance_sample(uint32_t *out_scheme, uint32_t *out_flags, uint32_t *out_accent) {
    sample_traits(g_view ? g_view.traitCollection : [UITraitCollection currentTraitCollection], out_scheme, out_flags, out_accent);
}

int zr_ios_reduced_motion(void) {
    return UIAccessibilityIsReduceMotionEnabled() ? 1 : 0;
}

int zr_ios_set_first_responder(int focused) {
    if (!g_view) return 0;
    return focused ? ([g_view becomeFirstResponder] ? 1 : 0) : ([g_view resignFirstResponder] ? 1 : 0);
}

void zr_ios_set_secure_entry(int on) {
    if (g_view) [g_view setSecure:(on != 0)];
}

int zr_ios_set_badge(uint32_t count) {
    if (@available(iOS 16.0, *)) {
        [UNUserNotificationCenter.currentNotificationCenter setBadgeCount:(NSInteger)count withCompletionHandler:nil];
        return 0;
    }
    return -1;
}

void zr_ios_discard_marked(void) {
    if (g_view) [g_view discardMarked];
}

int zr_ios_is_active(void) { return g_active; }
int zr_ios_is_visible(void) { return g_visible; }

extern void zr_ios_register_window_callbacks(void);

int zrowui_ios_main(int argc, char *argv[]) {
    @autoreleasepool {
        zr_ios_register_window_callbacks();
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([ZrowuiAppDelegate class]));
    }
}
