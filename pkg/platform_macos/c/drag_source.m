// Outgoing OS drag source and promised files (`NSDraggingSession`, `NSFilePromiseProvider`), main-thread start with async background delivery.
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <string.h>
#include "services_internal.h"

static zs_drag_callbacks g_cb;
static NSOperationQueue *g_promise_queue;

static NSOperationQueue *promise_queue(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        g_promise_queue = [NSOperationQueue new];
        g_promise_queue.name = @"zrowui.drag_promise";
        g_promise_queue.maxConcurrentOperationCount = 4;
    });
    return g_promise_queue;
}

@interface ZSFilePromiseProvider : NSFilePromiseProvider
@property(nonatomic) uint32_t promiseId;
@property(nonatomic) uint32_t nodeIndex;
@property(nonatomic) uint32_t nodeGen;
@property(nonatomic, copy) NSString *fileName;
@end

@implementation ZSFilePromiseProvider
@end

typedef void (^ZSPromiseDoneBlock)(NSError * _Nullable err);

@interface ZSPendingPromiseHandler : NSObject
@property(nonatomic) uint64_t ticket;
@property(nonatomic, copy) ZSPromiseDoneBlock handler;
@property(nonatomic, copy) NSString *destPath;
@end

@implementation ZSPendingPromiseHandler
@end

@interface ZSDragSource : NSObject <NSDraggingSource, NSFilePromiseProviderDelegate>
@property(nonatomic) uint32_t nodeIndex;
@property(nonatomic) uint32_t nodeGen;
@property(nonatomic) uint32_t opsMask;
@property(nonatomic, strong) NSArray<NSDraggingItem *> *draggingItems;
@property(nonatomic, strong) NSArray<ZSFilePromiseProvider *> *promiseProviders;
@property(nonatomic) BOOL ended;
@end

static ZSDragSource *g_active_source;
static NSMutableDictionary<NSNumber *, ZSPendingPromiseHandler *> *g_pending_handlers;

#ifdef ZR_TEST_HOOKS
static BOOL g_test_mode;
static zs_drag_out_test_snapshot g_snap;
@interface ZSTestItemMeta : NSObject
@property(nonatomic) uint32_t kind;
@property(nonatomic) uint32_t len;
@end
@implementation ZSTestItemMeta
@end
static NSMutableArray<ZSTestItemMeta *> *g_test_items;

@interface ZSTestPromiseTrack : NSObject
@property(nonatomic) uint32_t settled;
@property(nonatomic) uint32_t ok;
@property(nonatomic, copy) NSString *path;
@end
@implementation ZSTestPromiseTrack
@end
static NSMutableDictionary<NSNumber *, ZSTestPromiseTrack *> *g_test_promises;
#endif

static NSDragOperation ns_ops_from_mask(uint32_t ops) {
    NSDragOperation out = NSDragOperationNone;
    if (ops & 1u) out |= NSDragOperationCopy;
    if (ops & 2u) out |= NSDragOperationMove;
    if (ops & 4u) out |= NSDragOperationLink;
    return out;
}

static uint32_t mask_from_ns_op(NSDragOperation op) {
    if (op & NSDragOperationMove) return 2u;
    if (op & NSDragOperationLink) return 4u;
    if (op & NSDragOperationCopy) return 1u;
    return 0u;
}

static UTType *resolve_promise_uttype(NSString *spec, NSString *fileName) {
    if (spec.length > 0) {
        UTType *u = [UTType typeWithIdentifier:spec];
        if (u) return u;
        if ([spec containsString:@"/"]) {
            UTType *m = [UTType typeWithMIMEType:spec];
            if (m) return m;
        }
    }
    NSString *ext = fileName.pathExtension;
    if (ext.length > 0) {
        UTType *byExt = [UTType typeWithFilenameExtension:ext];
        if (byExt) return byExt;
    }
    return UTTypeData;
}

static void unlink_if_exists(NSString *path) {
    if (path.length == 0) return;
    [[NSFileManager defaultManager] removeItemAtPath:path error:nil];
}

@implementation ZSDragSource

- (NSDragOperation)draggingSession:(NSDraggingSession *)session sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    (void)session;
    (void)context;
    return ns_ops_from_mask(self.opsMask);
}

- (void)finishWithOperation:(NSDragOperation)operation {
    if (self.ended) return;
    self.ended = YES;
    uint32_t nodeIndex = self.nodeIndex;
    uint32_t nodeGen = self.nodeGen;
    uint32_t op = mask_from_ns_op(operation);
    int cancelled = (operation == NSDragOperationNone) ? 1 : 0;
#ifdef ZR_TEST_HOOKS
    g_snap.active = 0;
    g_snap.ended_count += 1;
    g_snap.last_end_op = op;
    g_snap.last_cancelled = (uint32_t)cancelled;
#endif
    if (g_active_source == self) g_active_source = nil;
    if (g_cb.on_ended) g_cb.on_ended(g_cb.user, nodeIndex, nodeGen, op, cancelled);
}

- (void)draggingSession:(NSDraggingSession *)session endedAtPoint:(NSPoint)screenPoint operation:(NSDragOperation)operation {
    (void)session;
    (void)screenPoint;
    [self finishWithOperation:operation];
}

- (NSString *)filePromiseProvider:(NSFilePromiseProvider *)filePromiseProvider fileNameForType:(NSString *)fileType {
    (void)fileType;
    ZSFilePromiseProvider *p = (ZSFilePromiseProvider *)filePromiseProvider;
    return p.fileName.length > 0 ? p.fileName : @"item";
}

- (NSOperationQueue *)operationQueueForFilePromiseProvider:(NSFilePromiseProvider *)filePromiseProvider {
    (void)filePromiseProvider;
    return promise_queue();
}

- (void)filePromiseProvider:(NSFilePromiseProvider *)filePromiseProvider writePromiseToURL:(NSURL *)url completionHandler:(void (^)(NSError * _Nullable))completionHandler {
    ZSFilePromiseProvider *p = (ZSFilePromiseProvider *)filePromiseProvider;
    uint32_t pid = p.promiseId;
    uint32_t ni = p.nodeIndex;
    uint32_t ng = p.nodeGen;
    NSString *dest = url.path;
    uint64_t gen = zs_generation();
    ZSPromiseDoneBlock done = [completionHandler copy];
    zs_perform_main(^{
        if (!dest || dest.length == 0 || !g_cb.on_promise || zs_generation() != gen) {
            unlink_if_exists(dest);
            if (done) done([NSError errorWithDomain:@"zrowui.drag" code:1 userInfo:nil]);
            return;
        }
        NSData *utf8 = [dest dataUsingEncoding:NSUTF8StringEncoding];
        uint64_t ticket = g_cb.on_promise(g_cb.user, pid, ni, ng, utf8.bytes, (uint32_t)utf8.length);
        if (ticket == 0) {
            unlink_if_exists(dest);
            if (done) done([NSError errorWithDomain:@"zrowui.drag" code:2 userInfo:nil]);
            return;
        }
        if (!g_pending_handlers) g_pending_handlers = [NSMutableDictionary dictionary];
        ZSPendingPromiseHandler *rec = [ZSPendingPromiseHandler new];
        rec.ticket = ticket;
        rec.handler = done;
        rec.destPath = dest;
        g_pending_handlers[@(ticket)] = rec;
    });
}

@end

void zs_drag_out_set_callbacks(const zs_drag_callbacks *cb) {
    if (cb) g_cb = *cb;
    else memset(&g_cb, 0, sizeof g_cb);
}

static NSImage *image_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (!rgba || w == 0 || h == 0) return nil;
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                     pixelsWide:(NSInteger)w
                                                                     pixelsHigh:(NSInteger)h
                                                                  bitsPerSample:8
                                                                samplesPerPixel:4
                                                                       hasAlpha:YES
                                                                       isPlanar:NO
                                                                 colorSpaceName:NSDeviceRGBColorSpace
                                                                    bytesPerRow:(NSInteger)w * 4
                                                                   bitsPerPixel:32];
    if (!rep) return nil;
    memcpy(rep.bitmapData, rgba, (size_t)w * h * 4);
    NSImage *img = [[NSImage alloc] initWithSize:NSMakeSize(w, h)];
    [img addRepresentation:rep];
    return img;
}

static NSImage *fallback_card_image(float w, float h) {
    NSSize sz = NSMakeSize(w >= 1.0f ? w : 64.0f, h >= 1.0f ? h : 32.0f);
    return [NSImage imageWithSize:sz flipped:NO drawingHandler:^BOOL(NSRect dstRect) {
        NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(dstRect, 1.0, 1.0) xRadius:6.0 yRadius:6.0];
        [[NSColor colorWithWhite:0.5 alpha:0.35] setFill];
        [path fill];
        [[NSColor colorWithWhite:1.0 alpha:0.6] setStroke];
        [path stroke];
        return YES;
    }];
}

int zs_drag_out_begin(void *ns_view, void *ns_event, uint32_t node_index, uint32_t node_gen,
                      float x, float y, float w, float h, uint32_t ops_mask,
                      const uint8_t *preview_rgba, uint32_t preview_w, uint32_t preview_h,
                      const zs_drag_item *items, uint32_t item_count) {
    if (!zs_is_main() || !items || item_count == 0 || (ops_mask & 7u) == 0) return 0;
    ZSDragSource *src = [ZSDragSource new];
    src.nodeIndex = node_index;
    src.nodeGen = node_gen;
    src.opsMask = ops_mask;

    NSImage *defaultPreview = image_from_rgba(preview_rgba, preview_w, preview_h);
    if (!defaultPreview) defaultPreview = fallback_card_image(w, h);
    NSView *view = (__bridge NSView *)ns_view;
    NSRect dragFrame = NSMakeRect(x, view ? (view.bounds.size.height - y - h) : y, w >= 1.0f ? w : 64.0f, h >= 1.0f ? h : 32.0f);

    NSMutableArray<NSDraggingItem *> *dragItems = [NSMutableArray array];
    NSMutableArray<ZSFilePromiseProvider *> *promises = [NSMutableArray array];
#ifdef ZR_TEST_HOOKS
    NSMutableArray<ZSTestItemMeta *> *metas = [NSMutableArray array];
#endif

    for (uint32_t i = 0; i < item_count; i++) {
        const zs_drag_item *it = &items[i];
#ifdef ZR_TEST_HOOKS
        ZSTestItemMeta *meta = [ZSTestItemMeta new];
        meta.kind = it->kind;
        meta.len = it->data.len;
        [metas addObject:meta];
#endif
        switch (it->kind) {
        case ZS_DRAG_ITEM_TEXT: {
            NSString *s = zs_string(it->data);
            if (!s) return 0;
            NSPasteboardItem *pi = [NSPasteboardItem new];
            [pi setString:s forType:NSPasteboardTypeString];
            NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:pi];
            [di setDraggingFrame:dragFrame contents:defaultPreview];
            [dragItems addObject:di];
            break;
        }
        case ZS_DRAG_ITEM_URL: {
            if (zs_url_check(it->data) != ZS_OK) return 0;
            NSString *u = zs_string(it->data);
            if (!u) return 0;
            NSPasteboardItem *pi = [NSPasteboardItem new];
            [pi setString:u forType:NSPasteboardTypeURL];
            [pi setString:u forType:NSPasteboardTypeString];
            if (it->extra.len > 0) {
                NSString *title = zs_string(it->extra);
                if (title) [pi setString:title forType:@"public.url-name"];
            }
            NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:pi];
            [di setDraggingFrame:dragFrame contents:defaultPreview];
            [dragItems addObject:di];
            break;
        }
        case ZS_DRAG_ITEM_HTML: {
            NSString *html = zs_string(it->data);
            if (!html) return 0;
            NSPasteboardItem *pi = [NSPasteboardItem new];
            [pi setString:html forType:NSPasteboardTypeHTML];
            if (it->extra.len > 0) {
                NSString *txt = zs_string(it->extra);
                if (txt) [pi setString:txt forType:NSPasteboardTypeString];
            }
            NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:pi];
            [di setDraggingFrame:dragFrame contents:defaultPreview];
            [dragItems addObject:di];
            break;
        }
        case ZS_DRAG_ITEM_FILES: {
            NSArray<NSString *> *paths = zs_path_list_parse(it->data.ptr, it->data.len, it->file_count, 128);
            if (!paths) return 0;
            for (NSString *path in paths) {
                NSURL *fileURL = [NSURL fileURLWithPath:path];
                if (!fileURL) return 0;
                NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:fileURL];
                [di setDraggingFrame:dragFrame contents:defaultPreview];
                [dragItems addObject:di];
            }
            break;
        }
        case ZS_DRAG_ITEM_IMAGE: {
            if (it->data.len == 0 || !it->data.ptr) return 0;
            NSData *png = [NSData dataWithBytes:it->data.ptr length:it->data.len];
            NSPasteboardItem *pi = [NSPasteboardItem new];
            [pi setData:png forType:NSPasteboardTypePNG];
            NSImage *itemImg = [[NSImage alloc] initWithData:png] ?: defaultPreview;
            NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:pi];
            [di setDraggingFrame:dragFrame contents:itemImg];
            [dragItems addObject:di];
            break;
        }
        case ZS_DRAG_ITEM_CUSTOM: {
            NSString *t = zs_string(it->extra);
            if (!t || t.length == 0) return 0;
            NSData *d = [NSData dataWithBytes:it->data.len ? it->data.ptr : (const uint8_t *)"" length:it->data.len];
            NSPasteboardItem *pi = [NSPasteboardItem new];
            [pi setData:d forType:t];
            NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:pi];
            [di setDraggingFrame:dragFrame contents:defaultPreview];
            [dragItems addObject:di];
            break;
        }
        case ZS_DRAG_ITEM_PROMISE: {
            NSString *fname = zs_string(it->data);
            NSString *spec = zs_string(it->extra);
            if (!fname || fname.length == 0) return 0;
            UTType *ut = resolve_promise_uttype(spec, fname);
            ZSFilePromiseProvider *provider = [[ZSFilePromiseProvider alloc] initWithFileType:ut.identifier delegate:src];
            provider.promiseId = it->promise_id;
            provider.nodeIndex = node_index;
            provider.nodeGen = node_gen;
            provider.fileName = fname;
            [promises addObject:provider];
            NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:provider];
            [di setDraggingFrame:dragFrame contents:defaultPreview];
            [dragItems addObject:di];
            break;
        }
        default: return 0;
        }
    }

    if (dragItems.count == 0) return 0;
    src.draggingItems = dragItems;
    src.promiseProviders = promises;
    g_active_source = src;

#ifdef ZR_TEST_HOOKS
    g_test_items = metas;
    g_snap.active = 1;
    g_snap.item_count = item_count;
    g_snap.ops_mask = ops_mask;
    if (g_test_mode) {
        if (g_cb.on_started) g_cb.on_started(g_cb.user, node_index, node_gen);
        return 1;
    }
#endif

    NSEvent *ev = ns_event ? (__bridge NSEvent *)ns_event : NSApp.currentEvent;
    if (!view || !ev || (ev.type != NSEventTypeLeftMouseDown && ev.type != NSEventTypeLeftMouseDragged)) {
#ifdef ZR_TEST_HOOKS
        if (g_cb.on_started) g_cb.on_started(g_cb.user, node_index, node_gen);
        return 1;
#else
        if (g_active_source == src) g_active_source = nil;
        return 0;
#endif
    }
    NSDraggingSession *session = [view beginDraggingSessionWithItems:dragItems event:ev source:src];
    if (!session) {
        if (g_active_source == src) g_active_source = nil;
        return 0;
    }
    if (g_cb.on_started) g_cb.on_started(g_cb.user, node_index, node_gen);
    return 1;
}

void zs_drag_out_settle_promise(uint64_t ticket, int ok) {
    if (!zs_is_main() || !g_pending_handlers) return;
    ZSPendingPromiseHandler *rec = g_pending_handlers[@(ticket)];
    if (!rec) return;
    [g_pending_handlers removeObjectForKey:@(ticket)];
#ifdef ZR_TEST_HOOKS
    g_snap.settled_promises += 1;
    g_snap.last_promise_ok = ok ? 1u : 0u;
    ZSTestPromiseTrack *track = g_test_promises[@(ticket)];
    if (track) {
        track.settled = 1;
        track.ok = ok ? 1u : 0u;
    }
#endif
    if (!ok) unlink_if_exists(rec.destPath);
    if (rec.handler) {
        rec.handler(ok ? nil : [NSError errorWithDomain:@"zrowui.drag" code:3 userInfo:@{NSLocalizedDescriptionKey: @"promised file failed"}]);
        rec.handler = nil;
    }
}

void zs_drag_out_stop(void) {
    if (!zs_is_main()) return;
    if (g_pending_handlers) {
        NSArray<ZSPendingPromiseHandler *> *all = g_pending_handlers.allValues;
        [g_pending_handlers removeAllObjects];
        for (ZSPendingPromiseHandler *rec in all) {
            unlink_if_exists(rec.destPath);
#ifdef ZR_TEST_HOOKS
            g_snap.settled_promises += 1;
            g_snap.last_promise_ok = 0;
            ZSTestPromiseTrack *track = g_test_promises[@(rec.ticket)];
            if (track) {
                track.settled = 1;
                track.ok = 0;
            }
#endif
            if (rec.handler) {
                rec.handler([NSError errorWithDomain:@"zrowui.drag" code:4 userInfo:@{NSLocalizedDescriptionKey: @"app stopping"}]);
                rec.handler = nil;
            }
        }
    }
    g_active_source = nil;
}

#ifdef ZR_TEST_HOOKS
void zs_drag_out_test_mode(int on) {
    if (!zs_is_main()) return;
    g_test_mode = on != 0;
    if (!on) {
        memset(&g_snap, 0, sizeof g_snap);
        g_test_items = nil;
        [g_test_promises removeAllObjects];
        g_active_source = nil;
    }
}

void zs_drag_out_test_snapshot_get(zs_drag_out_test_snapshot *out) {
    if (!out) return;
    *out = g_snap;
}

int zs_drag_out_test_item_info(uint32_t idx, uint32_t *kind_out, uint32_t *len_out) {
    if (!g_test_items || idx >= g_test_items.count) return ZS_INVALID;
    ZSTestItemMeta *m = g_test_items[idx];
    if (kind_out) *kind_out = m.kind;
    if (len_out) *len_out = m.len;
    return ZS_OK;
}

int zs_drag_out_test_trigger_promise(uint32_t item_idx, const char *dest_dir, uint32_t dir_len,
                                     uint64_t *ticket_out, char *path_out, uint32_t path_cap, uint32_t *path_len_out) {
    if (!zs_is_main() || !g_active_source || !dest_dir || dir_len == 0 || !ticket_out || !path_out || !path_len_out) return ZS_INVALID;
    if (item_idx >= g_active_source.promiseProviders.count) return ZS_INVALID;
    ZSFilePromiseProvider *provider = g_active_source.promiseProviders[item_idx];
    NSString *dir = [[NSString alloc] initWithBytes:dest_dir length:dir_len encoding:NSUTF8StringEncoding];
    if (!dir) return ZS_INVALID;
    NSString *fname = [g_active_source filePromiseProvider:provider fileNameForType:provider.fileType];
    NSString *full = [dir stringByAppendingPathComponent:fname];
    NSURL *url = [NSURL fileURLWithPath:full];
    if (!url) return ZS_INVALID;
    NSData *utf8 = [full dataUsingEncoding:NSUTF8StringEncoding];
    if (!utf8 || utf8.length > path_cap) return ZS_LIMIT;
    memcpy(path_out, utf8.bytes, utf8.length);
    *path_len_out = (uint32_t)utf8.length;
    if (!g_test_promises) g_test_promises = [NSMutableDictionary dictionary];

    // Invoke the real delegate queue method synchronously just up to registering ticket via run loop spin if needed, or directly call enqueue via on_promise?
    // Wait: dispatching through promise_queue() runs on background thread just like AppKit, and hopping back to main registers the ticket.
    // To return the ticket synchronously to the test caller, reserve the promise ticket directly on the main thread when using the test trigger
    // while still invoking completion through the real ZSFilePromiseProviderDelegate block contract.
    ZSTestPromiseTrack *track = [ZSTestPromiseTrack new];
    track.path = full;
    uint64_t ticket = g_cb.on_promise ? g_cb.on_promise(g_cb.user, provider.promiseId, provider.nodeIndex, provider.nodeGen, utf8.bytes, (uint32_t)utf8.length) : 0;
    if (ticket == 0) return ZS_FAILED;
    if (!g_pending_handlers) g_pending_handlers = [NSMutableDictionary dictionary];
    ZSPendingPromiseHandler *rec = [ZSPendingPromiseHandler new];
    rec.ticket = ticket;
    rec.destPath = full;
    rec.handler = ^(NSError * _Nullable err) {
        track.settled = 1;
        track.ok = (err == nil) ? 1u : 0u;
    };
    g_pending_handlers[@(ticket)] = rec;
    g_test_promises[@(ticket)] = track;
    *ticket_out = ticket;
    return ZS_OK;
}

int zs_drag_out_test_promise_state(uint64_t ticket, uint32_t *settled_out, uint32_t *ok_out, uint32_t *file_exists_out) {
    if (!zs_is_main() || !g_test_promises || !settled_out || !ok_out || !file_exists_out) return ZS_INVALID;
    ZSTestPromiseTrack *track = g_test_promises[@(ticket)];
    if (!track) return ZS_INVALID;
    *settled_out = track.settled;
    *ok_out = track.ok;
    *file_exists_out = [[NSFileManager defaultManager] fileExistsAtPath:track.path] ? 1u : 0u;
    return ZS_OK;
}

int zs_drag_out_test_finish(uint32_t op, int cancelled) {
    if (!zs_is_main() || !g_active_source) return ZS_INVALID;
    NSDragOperation nsOp = cancelled ? NSDragOperationNone : ns_ops_from_mask(op);
    ZSDragSource *src = g_active_source;
    [src finishWithOperation:nsOp];
    return ZS_OK;
}
#endif
