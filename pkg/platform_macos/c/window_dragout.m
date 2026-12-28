// Incoming OS drops (files, images, text, URLs, HTML, custom types, file promises) and drag-out helpers on ZrView.
#include "window_internal.h"
#include <string.h>

static NSOperationQueue *drop_promise_queue(void) {
    static NSOperationQueue *q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        q = [NSOperationQueue new];
        q.name = @"zrowui.drop_promise";
        q.maxConcurrentOperationCount = 4;
    });
    return q;
}

@interface ZWStagedPromises : NSObject
@property(nonatomic, copy) NSArray<NSFilePromiseReceiver *> *receivers;
@end
@implementation ZWStagedPromises
@end

static uint32_t g_promise_cookie = 1;
static NSMutableDictionary<NSNumber *, ZWStagedPromises *> *g_staged_promises;

static uint32_t stage_promises(NSArray<NSFilePromiseReceiver *> *receivers) {
    if (receivers.count == 0) return 0;
    if (!g_staged_promises) g_staged_promises = [NSMutableDictionary dictionary];
    uint32_t cookie = g_promise_cookie++;
    if (g_promise_cookie == 0) g_promise_cookie = 1;
    ZWStagedPromises *s = [ZWStagedPromises new];
    s.receivers = receivers;
    g_staged_promises[@(cookie)] = s;
    return cookie;
}

void zw_drop_discard_promises(uint32_t cookie) {
    if (!cookie || !g_staged_promises) return;
    [g_staged_promises removeObjectForKey:@(cookie)];
}

void zw_drop_remove_dir(const char *dir_utf8, uint32_t dir_len) {
    if (!dir_utf8 || dir_len == 0) return;
    @autoreleasepool {
        NSString *dir = [[NSString alloc] initWithBytes:dir_utf8 length:dir_len encoding:NSUTF8StringEncoding];
        if (dir.length > 0) [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
    }
}

int zw_drop_begin_promises(uint32_t cookie, uint64_t ticket, const uint32_t *item_indices, uint32_t count,
                           void *user, zw_drop_promise_done cb, char *dir_out, uint32_t dir_cap, uint32_t *dir_len_out) {
    if (!zs_is_main() || !cookie || !g_staged_promises || !item_indices || count == 0 || !cb || !dir_out || !dir_len_out) return ZS_INVALID;
    ZWStagedPromises *staged = g_staged_promises[@(cookie)];
    [g_staged_promises removeObjectForKey:@(cookie)];
    if (!staged || staged.receivers.count != count) return ZS_INVALID;

    NSString *caches = NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject ?: NSTemporaryDirectory();
    NSString *dir = [[caches stringByAppendingPathComponent:@"zrowui/drops"] stringByAppendingPathComponent:[NSUUID UUID].UUIDString];
    NSError *err = nil;
    if (![[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:&err]) return ZS_FAILED;
    NSData *dirUtf8 = [dir dataUsingEncoding:NSUTF8StringEncoding];
    if (!dirUtf8 || dirUtf8.length > dir_cap) {
        [[NSFileManager defaultManager] removeItemAtPath:dir error:nil];
        return ZS_LIMIT;
    }
    memcpy(dir_out, dirUtf8.bytes, dirUtf8.length);
    *dir_len_out = (uint32_t)dirUtf8.length;

    NSURL *destURL = [NSURL fileURLWithPath:dir isDirectory:YES];
    uint64_t gen = zs_generation();
    NSOperationQueue *q = drop_promise_queue();
    for (uint32_t i = 0; i < count; i++) {
        NSFilePromiseReceiver *recv = staged.receivers[i];
        uint32_t itemIdx = item_indices[i];
        [recv receivePromisedFilesAtDestination:destURL
                                        options:@{}
                                 operationQueue:q
                                         reader:^(NSURL * _Nonnull fileURL, NSError * _Nullable errorOrNil) {
            NSString *path = (!errorOrNil && fileURL.isFileURL) ? fileURL.path : nil;
            zs_perform_main(^{
                if (zs_generation() != gen) return;
                if (!path || path.length == 0) {
                    cb(user, ticket, itemIdx, NULL, 0, 0);
                    return;
                }
                NSData *utf8 = [path dataUsingEncoding:NSUTF8StringEncoding];
                if (!utf8 || utf8.length == 0) {
                    cb(user, ticket, itemIdx, NULL, 0, 0);
                    return;
                }
                cb(user, ticket, itemIdx, (const char *)utf8.bytes, (uint32_t)utf8.length, 1);
            });
        }];
    }
    return ZS_OK;
}

static NSString *drop_item_path(NSPasteboardItem *item) {
    NSString *raw = [item stringForType:NSPasteboardTypeFileURL];
    if (!raw || raw.length == 0 || raw.length > 8192) return nil;
    NSURL *url = nil;
    if (@available(macOS 14.0, *)) {
        url = [NSURL URLWithString:raw encodingInvalidCharacters:NO];
    } else {
        return nil;
    }
    if (!url) return nil;
    return zs_file_url_path(url.absoluteString);
}

static NSString *drop_item_url(NSPasteboardItem *item) {
    NSString *raw = [item stringForType:NSPasteboardTypeURL];
    if (!raw) {
        id plist = [item propertyListForType:NSPasteboardTypeURL];
        if ([plist isKindOfClass:NSArray.class]) {
            for (id el in (NSArray *)plist) {
                if ([el isKindOfClass:NSString.class] && ((NSString *)el).length > 0) {
                    raw = el;
                    break;
                }
            }
        } else if ([plist isKindOfClass:NSURL.class]) {
            raw = ((NSURL *)plist).absoluteString;
        }
    }
    if (!raw || raw.length == 0 || raw.length > 8192) return nil;
    NSData *utf8 = [raw dataUsingEncoding:NSUTF8StringEncoding];
    if (!utf8 || zs_url_check((zs_span){utf8.bytes, (uint32_t)utf8.length}) != ZS_OK) return nil;
    return raw;
}

static BOOL drop_item_has_promise(NSPasteboardItem *item) {
    NSArray<NSPasteboardType> *types = item.types;
    return [types containsObject:@"com.apple.NSFilePromiseItemMetaData"] ||
           [types containsObject:@"com.apple.pasteboard.promised-file-url"] ||
           [types containsObject:@"com.apple.pasteboard.promised-file-content-type"];
}

static NSString *drop_item_custom_match(NSPasteboardItem *item, const char *const *custom_types, uint32_t custom_count) {
    if (!custom_types || custom_count == 0) return nil;
    NSArray<NSPasteboardType> *types = item.types;
    for (uint32_t i = 0; i < custom_count; i++) {
        const char *c = custom_types[i];
        if (!c || !*c) continue;
        NSString *s = [NSString stringWithUTF8String:c];
        if (s && [types containsObject:s]) return s;
    }
    return nil;
}

// Decides the single wire representation bit `ZW_DROP_*` for one pasteboard item given the target's accept mask and custom types.
static uint32_t classify_item(NSPasteboardItem *item, BOOL board_has_promises, uint32_t target_accept,
                              const char *const *custom_types, uint32_t custom_count, NSString **custom_out) {
    NSArray<NSPasteboardType> *types = item.types;
    if ([types containsObject:NSPasteboardTypeFileURL]) return ZW_DROP_FILES;
    if (drop_item_has_promise(item)) return ZW_DROP_FILES;

    NSString *matchedCustom = drop_item_custom_match(item, custom_types, custom_count);
    BOOL hasUrl = [types containsObject:NSPasteboardTypeURL] && drop_item_url(item) != nil;
    BOOL hasHtml = [types containsObject:NSPasteboardTypeHTML];
    BOOL hasImage = [types containsObject:NSPasteboardTypePNG] || [types containsObject:NSPasteboardTypeTIFF];
    BOOL hasText = [types containsObject:NSPasteboardTypeString];

    if (target_accept != 0) {
        if (matchedCustom && (target_accept & ZW_DROP_CUSTOM)) {
            if (custom_out) *custom_out = matchedCustom;
            return ZW_DROP_CUSTOM;
        }
        if (hasUrl && (target_accept & ZW_DROP_URL)) return ZW_DROP_URL;
        if (hasHtml && (target_accept & ZW_DROP_HTML)) return ZW_DROP_HTML;
        if (hasImage && (target_accept & ZW_DROP_IMAGE)) return ZW_DROP_IMAGE;
        if (hasText && (target_accept & ZW_DROP_TEXT)) return ZW_DROP_TEXT;
    }

    if (matchedCustom) {
        if (custom_out) *custom_out = matchedCustom;
        return ZW_DROP_CUSTOM;
    }
    if (hasUrl) return ZW_DROP_URL;
    if (hasHtml) return ZW_DROP_HTML;
    if (hasImage) return ZW_DROP_IMAGE;
    if (hasText) return ZW_DROP_TEXT;
    if (board_has_promises) return ZW_DROP_FILES;
    return 0;
}

static uint32_t drop_kinds(NSPasteboard *board, uint32_t target_accept, const char *const *custom_types, uint32_t custom_count) {
    BOOL has_promises = [board canReadObjectForClasses:@[[NSFilePromiseReceiver class]] options:nil];
    NSArray<NSPasteboardItem *> *items = board.pasteboardItems;
    if (items.count == 0) return has_promises ? ZW_DROP_FILES : 0;
    if (items.count > ZW_DROP_MAX_ITEMS) return 0;
    uint32_t kinds = 0;
    for (NSPasteboardItem *item in items) {
        uint32_t k = classify_item(item, has_promises, target_accept, custom_types, custom_count, nil);
        if (k == 0) return 0;
        kinds |= k;
    }
    return kinds;
}

static BOOL drop_item_image(NSPasteboardItem *item, NSData **body, uint32_t *wire_kind) {
    BOOL is_png = NO;
    if (zs_pasteboard_image_source(item, body, &is_png) != ZS_OK || !*body) return NO;
    *wire_kind = is_png ? ZW_DROP_ITEM_IMAGE : ZW_DROP_ITEM_TIFF;
    return YES;
}

static NSData *drop_items(NSPasteboard *board, uint32_t target_accept, const char *const *custom_types, uint32_t custom_count,
                          uint32_t *count, uint32_t *kinds, uint32_t *promise_cookie_out) {
    *promise_cookie_out = 0;
    const NSInteger change = board.changeCount;
    BOOL has_promises = [board canReadObjectForClasses:@[[NSFilePromiseReceiver class]] options:nil];
    NSArray<NSFilePromiseReceiver *> *receivers = has_promises
        ? [board readObjectsForClasses:@[[NSFilePromiseReceiver class]] options:nil]
        : nil;
    NSArray<NSPasteboardItem *> *items = board.pasteboardItems;
    NSMutableArray<NSFilePromiseReceiver *> *usedReceivers = [NSMutableArray array];
    NSUInteger recvCursor = 0;

    if (items.count == 0 && receivers.count == 0) return nil;
    if (items.count > ZW_DROP_MAX_ITEMS || receivers.count > ZW_DROP_MAX_ITEMS) return nil;

    uint32_t promiseCookie = stage_promises(receivers);
    NSMutableData *out = [NSMutableData data];
    uint32_t seen = 0;
    uint32_t emitted = 0;

    for (NSPasteboardItem *item in items) {
        uint32_t kind = 0, len = 0, seen_kind = 0;
        NSData *body = nil;
        NSString *customType = nil;
        uint32_t cls = classify_item(item, NO, target_accept, custom_types, custom_count, &customType);
        if (cls == ZW_DROP_FILES && [item.types containsObject:NSPasteboardTypeFileURL]) {
            NSString *path = drop_item_path(item);
            NSMutableData *entry = [NSMutableData data];
            if (!path || !zs_path_list_append(entry, path)) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            kind = ZW_DROP_ITEM_FILE;
            seen_kind = ZW_DROP_FILES;
            body = [entry subdataWithRange:NSMakeRange(4, entry.length - 4)];
        } else if (cls == ZW_DROP_FILES || (cls == 0 && has_promises)) {
            if (recvCursor >= receivers.count) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            [usedReceivers addObject:receivers[recvCursor++]];
            kind = ZW_DROP_ITEM_PROMISE;
            seen_kind = ZW_DROP_FILES;
            body = [NSData dataWithBytes:&promiseCookie length:4];
        } else if (cls == ZW_DROP_URL) {
            NSString *u = drop_item_url(item);
            NSData *utf8 = u ? [u dataUsingEncoding:NSUTF8StringEncoding] : nil;
            if (!utf8 || utf8.length == 0) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            kind = ZW_DROP_ITEM_URL;
            seen_kind = ZW_DROP_URL;
            body = utf8;
        } else if (cls == ZW_DROP_HTML) {
            NSData *utf8 = [item dataForType:NSPasteboardTypeHTML];
            if (!utf8) {
                NSString *s = [item stringForType:NSPasteboardTypeHTML];
                utf8 = s ? [s dataUsingEncoding:NSUTF8StringEncoding] : nil;
            }
            if (!utf8) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            kind = ZW_DROP_ITEM_HTML;
            seen_kind = ZW_DROP_HTML;
            body = utf8;
        } else if (cls == ZW_DROP_IMAGE) {
            if (!drop_item_image(item, &body, &kind)) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            seen_kind = ZW_DROP_IMAGE;
        } else if (cls == ZW_DROP_TEXT) {
            NSString *s = [item stringForType:NSPasteboardTypeString];
            NSData *utf8 = s ? [s dataUsingEncoding:NSUTF8StringEncoding] : nil;
            if (!utf8) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            kind = ZW_DROP_ITEM_TEXT;
            seen_kind = ZW_DROP_TEXT;
            body = utf8;
        } else if (cls == ZW_DROP_CUSTOM && customType) {
            NSData *raw = [item dataForType:customType] ?: [NSData data];
            NSData *tUtf8 = [customType dataUsingEncoding:NSASCIIStringEncoding];
            if (!tUtf8 || tUtf8.length == 0) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            NSMutableData *packed = [NSMutableData dataWithCapacity:4 + tUtf8.length + raw.length];
            uint32_t tl = (uint32_t)tUtf8.length;
            [packed appendBytes:&tl length:4];
            [packed appendData:tUtf8];
            [packed appendData:raw];
            kind = ZW_DROP_ITEM_CUSTOM;
            seen_kind = ZW_DROP_CUSTOM;
            body = packed;
        } else {
            zw_drop_discard_promises(promiseCookie);
            return nil;
        }

        len = (uint32_t)body.length;
        if ((len == 0 && kind != ZW_DROP_ITEM_TEXT && kind != ZW_DROP_ITEM_HTML) || out.length + 8 + len > ZW_DROP_MAX_BYTES) {
            zw_drop_discard_promises(promiseCookie);
            return nil;
        }
        [out appendBytes:&kind length:4];
        [out appendBytes:&len length:4];
        if (len) [out appendData:body];
        seen |= seen_kind;
        emitted++;
    }

    if (emitted == 0 && receivers.count > 0) {
        for (NSFilePromiseReceiver *r in receivers) {
            [usedReceivers addObject:r];
            uint32_t kind = ZW_DROP_ITEM_PROMISE;
            uint32_t len = 4;
            if (out.length + 8 + len > ZW_DROP_MAX_BYTES) {
                zw_drop_discard_promises(promiseCookie);
                return nil;
            }
            [out appendBytes:&kind length:4];
            [out appendBytes:&len length:4];
            [out appendBytes:&promiseCookie length:4];
            seen |= ZW_DROP_FILES;
            emitted++;
        }
    }

    if (usedReceivers.count == 0) {
        zw_drop_discard_promises(promiseCookie);
        promiseCookie = 0;
    } else if (usedReceivers.count != receivers.count && promiseCookie != 0) {
        g_staged_promises[@(promiseCookie)].receivers = usedReceivers;
    }

    if (board.changeCount != change || emitted == 0) {
        zw_drop_discard_promises(promiseCookie);
        return nil;
    }
    *count = emitted;
    *kinds = seen;
    *promise_cookie_out = promiseCookie;
    return out;
}

void zw_drop_register_view(ZrView *view, const char *const *custom_types, uint32_t custom_count) {
    if (!view) return;
    NSMutableArray<NSPasteboardType> *types = [NSMutableArray arrayWithArray:@[
        NSPasteboardTypeFileURL,
        NSPasteboardTypePNG,
        NSPasteboardTypeTIFF,
        NSPasteboardTypeString,
        NSPasteboardTypeURL,
        NSPasteboardTypeHTML,
    ]];
    [types addObjectsFromArray:[NSFilePromiseReceiver readableDraggedTypes]];
    for (uint32_t i = 0; i < custom_count; i++) {
        if (custom_types[i] && *custom_types[i]) {
            NSString *s = [NSString stringWithUTF8String:custom_types[i]];
            if (s && ![types containsObject:s]) [types addObject:s];
        }
    }
    [view registerForDraggedTypes:types];
}

int zw_drop_set_custom_types(zw_id id, const char *const *custom_types, uint32_t custom_count) {
    if (!zs_is_main()) return ZW_FAILED;
    ZrWin *w = zw_lookup_win(id);
    if (!w || !w->view) return ZW_STALE;
    if (w->host.drop_update && zw_drop_available()) zw_drop_register_view(w->view, custom_types, custom_count);
    return ZW_OK;
}

void *zw_drag_event_for_window(zw_id id) {
    ZrWin *w = zw_lookup_win(id);
    if (w && w->scripted_mouse) return (__bridge void *)w->scripted_mouse;
    return (__bridge void *)NSApp.currentEvent;
}

@implementation ZrView (DragOut)

- (NSPoint)dropPointView:(id<NSDraggingInfo>)sender {
    return [self convertPoint:sender.draggingLocation fromView:nil];
}

- (BOOL)dropPoint:(id<NSDraggingInfo>)sender x:(float *)x y:(float *)y {
    NSPoint p = [self dropPointView:sender];
    *x = (float)p.x;
    *y = (float)(self.bounds.size.height - p.y);
    return isfinite(*x) && isfinite(*y);
}

- (void)dropLeave {
    ZrWin *w = _win;
    const uint32_t offered = _drop_kinds;
    _drop_kinds = 0;
    if (w && w->host.drop_leave && (offered || w->host.drop_target_info)) w->host.drop_leave(w->host.user);
}

- (NSDragOperation)dropOffer:(id<NSDraggingInfo>)sender {
    ZrWin *w = _win;
    float x, y;
    uint32_t kinds = 0;
    if (w && w->ready && !w->hidden && w->host.drop_update && (sender.draggingSourceOperationMask & NSDragOperationCopy) &&
        zw_drop_available() && [self dropPoint:sender x:&x y:&y]) {
        const char *const *custom_types = NULL;
        uint32_t custom_count = 0;
        uint32_t target_accept = w->host.drop_target_info ? w->host.drop_target_info(w->host.user, x, y, &custom_types, &custom_count) : 0;
        kinds = drop_kinds(sender.draggingPasteboard, target_accept, custom_types, custom_count);
        if (kinds != 0) {
            _drop_kinds = kinds;
            if (w->host.drop_update(w->host.user, x, y, kinds)) return NSDragOperationCopy;
        }
    }
    ZrWin *cur = _win;
    uint32_t had = _drop_kinds;
    _drop_kinds = 0;
    if (had && cur && cur->host.drop_leave) cur->host.drop_leave(cur->host.user);
    return NSDragOperationNone;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender { return [self dropOffer:sender]; }
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender { return [self dropOffer:sender]; }
- (void)draggingExited:(id<NSDraggingInfo>)sender { (void)sender; [self dropLeave]; }
- (void)draggingEnded:(id<NSDraggingInfo>)sender { (void)sender; [self dropLeave]; }
- (void)concludeDragOperation:(id<NSDraggingInfo>)sender { (void)sender; [self dropLeave]; }
- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender { return [self dropOffer:sender] == NSDragOperationCopy; }

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    ZrWin *w = _win;
    float x, y;
    if (!w || !w->ready || w->hidden || !w->host.drop_perform || !_drop_kinds || !(sender.draggingSourceOperationMask & NSDragOperationCopy) ||
        ![self dropPoint:sender x:&x y:&y]) {
        [self dropLeave];
        return NO;
    }
    _drop_kinds = 0;
    const char *const *custom_types = NULL;
    uint32_t custom_count = 0;
    uint32_t target_accept = w->host.drop_target_info ? w->host.drop_target_info(w->host.user, x, y, &custom_types, &custom_count) : 0;
    uint32_t count = 0, kinds = 0, cookie = 0;
    NSData *items = drop_items(sender.draggingPasteboard, target_accept, custom_types, custom_count, &count, &kinds, &cookie);
    if (!items || _win != w || !w->ready || w->hidden) {
        zw_drop_discard_promises(cookie);
        if (w && w->host.drop_leave) w->host.drop_leave(w->host.user);
        return NO;
    }
    BOOL taken = w->host.drop_perform(w->host.user, x, y, kinds, count, items.bytes, (uint32_t)items.length) != 0;
    if (!taken) zw_drop_discard_promises(cookie);
    return taken;
}

@end

#ifdef ZR_TEST_HOOKS
@interface ZrRichDropInfo : NSObject
@property(nonatomic, strong) NSPasteboard *draggingPasteboard;
@property(nonatomic) NSPoint draggingLocation;
@property(nonatomic) NSDragOperation draggingSourceOperationMask;
@end
@implementation ZrRichDropInfo
@end

typedef struct {
    uint32_t accept, updates, leaves, performs, kinds, count, last_kind, custom_count;
    const char *custom[4];
    char last_bytes[256];
    uint32_t last_len;
} rich_rec;

static uint32_t rich_target_info(void *u, float x, float y, const char *const **ct, uint32_t *cc) {
    (void)x; (void)y;
    rich_rec *r = u;
    *ct = r->custom;
    *cc = r->custom_count;
    return r->accept;
}
static uint32_t rich_update(void *u, float x, float y, uint32_t kinds) {
    (void)x; (void)y;
    rich_rec *r = u;
    r->updates++;
    r->kinds = kinds;
    return (kinds & ~r->accept) == 0;
}
static void rich_leave(void *u) { ((rich_rec *)u)->leaves++; }
static uint32_t rich_perform(void *u, float x, float y, uint32_t kinds, uint32_t count, const uint8_t *items, uint32_t len) {
    (void)x; (void)y; (void)len;
    rich_rec *r = u;
    r->performs++;
    r->kinds = kinds;
    r->count = count;
    memcpy(&r->last_kind, items, 4);
    memcpy(&r->last_len, items + 4, 4);
    uint32_t cp = r->last_len < sizeof r->last_bytes ? r->last_len : sizeof r->last_bytes;
    memcpy(r->last_bytes, items + 8, cp);
    return 1;
}

int zw_drop_rich_test(void) {
    @autoreleasepool {
        if (!zw_drop_available()) return 0;
        ZrWin *w = [ZrWin new];
        ZrView *view = [[ZrView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
        w->view = view; view->_win = w; w->ready = true;
        rich_rec rec;
        memset(&rec, 0, sizeof rec);
        w->host.user = &rec;
        w->host.drop_target_info = rich_target_info;
        w->host.drop_update = rich_update;
        w->host.drop_leave = rich_leave;
        w->host.drop_perform = rich_perform;

        ZrRichDropInfo *info = [ZrRichDropInfo new];
        info.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
        info.draggingLocation = NSMakePoint(10, 20);
        info.draggingSourceOperationMask = NSDragOperationCopy;
        id<NSDraggingInfo> drag = (id<NSDraggingInfo>)info;
        int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "zw_drop_rich_test: line %d: %s\n", __LINE__, #c); bad = 1; } } while (0)

        // Text drop
        rec.accept = ZW_DROP_TEXT;
        NSPasteboardItem *textItem = [NSPasteboardItem new];
        [textItem setString:@"hello world" forType:NSPasteboardTypeString];
        [info.draggingPasteboard clearContents];
        [info.draggingPasteboard writeObjects:@[textItem]];
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK([view performDragOperation:drag] && rec.last_kind == ZW_DROP_ITEM_TEXT && rec.last_len == 11 && memcmp(rec.last_bytes, "hello world", 11) == 0);

        // URL drop with text fallback selects URL when target wants URL
        rec.accept = ZW_DROP_URL;
        NSPasteboardItem *urlItem = [NSPasteboardItem new];
        [urlItem setString:@"https://ui.zrow.dev/" forType:NSPasteboardTypeURL];
        [urlItem setString:@"zrowui" forType:NSPasteboardTypeString];
        [info.draggingPasteboard clearContents];
        [info.draggingPasteboard writeObjects:@[urlItem]];
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK([view performDragOperation:drag] && rec.last_kind == ZW_DROP_ITEM_URL && rec.last_len == 20 && memcmp(rec.last_bytes, "https://ui.zrow.dev/", 20) == 0);

        // Disallowed javascript URL refused cleanly
        NSPasteboardItem *jsUrl = [NSPasteboardItem new];
        [jsUrl setString:@"javascript:alert(1)" forType:NSPasteboardTypeURL];
        [info.draggingPasteboard clearContents];
        [info.draggingPasteboard writeObjects:@[jsUrl]];
        CHECK([view draggingEntered:drag] == NSDragOperationNone);

        // HTML drop stays raw UTF-8 string
        rec.accept = ZW_DROP_HTML;
        NSPasteboardItem *htmlItem = [NSPasteboardItem new];
        [htmlItem setString:@"<b>hi</b>" forType:NSPasteboardTypeHTML];
        [info.draggingPasteboard clearContents];
        [info.draggingPasteboard writeObjects:@[htmlItem]];
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK([view performDragOperation:drag] && rec.last_kind == ZW_DROP_ITEM_HTML && rec.last_len == 9 && memcmp(rec.last_bytes, "<b>hi</b>", 9) == 0);

        // Custom type drop accepted only when listed in custom[]
        rec.accept = ZW_DROP_CUSTOM;
        rec.custom[0] = "com.example.card";
        rec.custom_count = 1;
        NSPasteboardItem *customItem = [NSPasteboardItem new];
        [customItem setData:[NSData dataWithBytes:"CARD" length:4] forType:@"com.example.card"];
        [info.draggingPasteboard clearContents];
        [info.draggingPasteboard writeObjects:@[customItem]];
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK([view performDragOperation:drag] && rec.last_kind == ZW_DROP_ITEM_CUSTOM);

        [info.draggingPasteboard releaseGlobally];
#undef CHECK
        return bad;
    }
}
#endif
