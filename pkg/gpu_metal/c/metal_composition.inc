// Windowed SDR presentation. The producer owns a plane until its GPU completion
// reaches main. The current contents and any surface still in use by the window
// server are not writable, independently of the instance-buffer semaphore.
#include "metal_translation.inc"

@interface ZrPlane : NSObject {
@public
    id<MTLTexture> texture;
    _Atomic uint32_t in_flight;
}
@end
@implementation ZrPlane
@end

// Two planes do while the window keeps pace with the display: one is shown, one is drawn, and the next frame waits until the shown one is
// given back. A wait that would cost a frame takes a third plane instead (13 MB for a window of 840 x 1052 at 2x). It is kept for a while and
// then given up again, for longer each time that turns out to be too early.
enum { ZR_PLANE_CAP = 3, ZR_PLANE_PAIR = 2, ZR_SPARE_FRAMES = 600, ZR_SPARE_FRAMES_MAX = 9600 };
typedef struct {
    uint64_t last_ns;    // when the last frame had its plane
    uint32_t spare;      // frames for which the third plane may still be used
    uint32_t hold, calm; // the last such span, and the frames since it ended
} ZrPlanePace;

// Until when a frame that began to wait at `now` may go on waiting. In step with the display that is a quarter of a period after its turn.
// With no step to lose (the first frame, or one after a rest) it may take 20 ms, longer than a refresh at 60 Hz.
static uint64_t plane_deadline(uint64_t last, uint64_t now, uint64_t period) {
    const uint64_t most = now + 20000000ull;
    if (!last || !period || now > last + period * 5 / 2) return most;
    const uint64_t turn = last + period + period / 4;
    return turn < now ? now : turn < most ? turn : most;
}

static void pace_take_spare(ZrPlanePace *c) {
    c->hold = c->hold == 0 || c->calm > 4 * ZR_SPARE_FRAMES ? ZR_SPARE_FRAMES : c->hold < ZR_SPARE_FRAMES_MAX ? c->hold * 2 : ZR_SPARE_FRAMES_MAX;
    c->spare = c->hold;
    c->calm = 0;
}

// Counts a frame and says how many planes it may use.
static unsigned pace_frame(ZrPlanePace *c) {
    if (c->spare) { c->spare--; return ZR_PLANE_CAP; }
    if (c->calm < UINT32_MAX) c->calm++;
    return ZR_PLANE_PAIR;
}

@interface ZrComposition : NSObject {
@public
    ZrPlane *pool[ZR_PLANE_CAP], *current, *snapshot_plane;
    CALayer *root, *patch, *moving;
    uint32_t shown, next, snapshot_w, snapshot_h;
    bool snapshot_opaque;
    // Only the last full submission can seed translation/damage reuse. No borrowed frame pointers.
    void *snapshot;
    size_t capacity;
    void *dmg_buf;
    size_t dmg_cap;
    void *prev_draws;
    void *curr_draws;
    uint32_t prev_draws_cap;
    uint32_t curr_draws_cap;
    uint32_t prev_ndraws;
    uint32_t curr_ndraws;
    uint32_t curr_w, curr_h;
    const void *curr_insts_ptr;
    uint32_t curr_insts_count;
    uint32_t curr_nbatches;
    bool prev_draws_valid;
    bool curr_draws_valid;
    bool dmg_skipped;
    uint32_t full_seen, dmg_seen;
    uint32_t consec_full;
    uint32_t full_probe_skip;
    bool seq_report_bound;
    bool seq_report_ok;
    uint32_t count, nbatches;
    uint64_t atlas;
    float clear[4];
    ZrPlanePace pace;
}
@end
@implementation ZrComposition
- (void)dealloc {
    free(snapshot);
    free(dmg_buf);
    free(prev_draws);
    free(curr_draws);
}
@end

#include "metal_damage.inc"

static bool can_compose(CAMetalLayer *l, uint32_t w, uint32_t h) {
    return l.pixelFormat == MTLPixelFormatBGRA8Unorm &&
        llround(l.drawableSize.width) == (long long)w && llround(l.drawableSize.height) == (long long)h &&
        llround(l.bounds.size.width * l.contentsScale) == (long long)w &&
        llround(l.bounds.size.height * l.contentsScale) == (long long)h &&
        [(id<ZrCompositionHost>)l.superlayer.delegate zrCanCompose];
}

static void stop_composition(ZrSurface *s) {
    ZrComposition *p = s->composition;
    if (!p) return;
    [(id<ZrCompositionHost>)s->bound.superlayer.delegate zrReportOnRefresh:nil];
    s->composition = nil; // queued completions check binding identity on main
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [p->root removeFromSuperlayer];
    s->bound.hidden = NO;
    [CATransaction commit];
}

static uint64_t composition_bytes(ZrSurface *s) {
    ZrComposition *p = s->composition;
    if (!p) return 0;
    uint64_t bytes = 0;
    for (unsigned i = 0; i < ZR_PLANE_CAP; ++i)
        if (p->pool[i]) bytes += IOSurfaceGetAllocSize(p->pool[i]->texture.iosurface);
    return bytes;
}

static ZrPlane *make_plane(CAMetalLayer *l, uint32_t w, uint32_t h) {
    // A shared, non-global BGRA surface. Tag it with the same colour space as
    // the drawable: CALayer does not inherit CAMetalLayer's sRGB interpretation.
    // Prefer the named system color space string (e.g. kCGColorSpaceSRGB) over
    // CGColorSpaceCopyPropertyList (an ICC profile blob), so CoreAnimation's
    // iosurface_load_attachments resolves it in O(1) instead of parsing an ICC
    // profile on every commit.
    if (!l.colorspace) return nil;
    CFStringRef cs_name = CGColorSpaceGetName(l.colorspace);
    CFPropertyListRef space = cs_name ? CFRetain(cs_name) : CGColorSpaceCopyPropertyList(l.colorspace);
    if (!space) return nil;
    NSDictionary *properties = @{
        (__bridge NSString *)kIOSurfaceWidth: @(w), (__bridge NSString *)kIOSurfaceHeight: @(h),
        (__bridge NSString *)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString *)kIOSurfaceBytesPerRow: @(IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, (size_t)w * 4)),
        (__bridge NSString *)kIOSurfacePixelFormat: @((uint32_t)'BGRA')
    };
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
    if (surface) IOSurfaceSetValue(surface, kIOSurfaceColorSpace, space);
    CFRelease(space);
    if (!surface) return nil;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:l.pixelFormat width:w height:h mipmapped:NO];
    d.storageMode = MTLStorageModeShared;
    d.usage = MTLTextureUsageRenderTarget;
    id<MTLTexture> texture = [l.device newTextureWithDescriptor:d iosurface:surface plane:0];
    CFRelease(surface);
    if (!texture || !texture.iosurface) return nil;
    ZrPlane *plane = [ZrPlane new];
    if (plane) plane->texture = texture;
    return plane;
}

static bool plane_free(ZrComposition *p, ZrPlane *plane) {
    return plane != p->current && atomic_load_explicit(&plane->in_flight, memory_order_acquire) == 0 && !IOSurfaceIsInUse(plane->texture.iosurface);
}

static ZrPlane *next_plane(ZrSurface *s, uint32_t w, uint32_t h, bool *busy) {
    // Bound the extra memory per window. Larger windows keep the drawable path.
    if (IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, (size_t)w * 4) * h > (32u << 20)) return nil;
    if (!s->composition) {
        ZrComposition *p = [ZrComposition new];
        if (!p) return nil;
        p->root = [CALayer layer];
        if (!p->root) return nil;
        p->root.name = @"zrowui.surface";
#if !TARGET_OS_IPHONE
        p->root.autoresizingMask = kCALayerMinYMargin | kCALayerMaxXMargin;
#endif
        p->root.masksToBounds = YES;
        s->composition = p;
    }
    ZrComposition *p = s->composition;
    unsigned limit = pace_frame(&p->pace);
    // Planes of another size go after a resize, and the third one when its time is over.
    for (unsigned k = 0; k < ZR_PLANE_CAP; ++k) {
        ZrPlane *pl = p->pool[k];
        if (!pl || !plane_free(p, pl)) continue;
        if (k < limit && pl->texture.width == w && pl->texture.height == h) continue;
        if (p->snapshot_plane == pl) {
            p->snapshot_plane = nil;
            p->count = 0;
            p->prev_draws_valid = false;
            p->curr_draws_valid = false;
        }
        p->pool[k] = nil;
    }
    uint64_t now = now_ns();
    const double period = [(id<ZrCompositionHost>)s->bound.superlayer.delegate zrFramePeriod];
    const uint64_t until = plane_deadline(p->pace.last_ns, now, period > 0 && period < 0.1 ? (uint64_t)(period * 1e9) : 0);
    for (;;) {
        for (unsigned i = 0; i < limit; ++i) {
            ZrPlane *plane = p->pool[i];
            if (plane && !plane_free(p, plane)) continue;
            if (!plane) plane = p->pool[i] = make_plane(s->bound, w, h);
            if (!plane) s->drawables_only = true;
            p->pace.last_ns = now_ns();
            return plane;
        }
        if (limit == ZR_PLANE_CAP) break;
        now = now_ns();
        if (now >= until) {
            pace_take_spare(&p->pace);
            limit = ZR_PLANE_CAP;
            continue;
        }
        usleep((useconds_t)((until - now < 500000ull ? until - now : 500000ull) / 1000ull) + 1u);
    }
    *busy = true;
    return nil;
}

// With no drawable there is no presentedTime. The next real display tick
// after publication is an estimate, never a measured panel timestamp.
static void report_composition(ZrSurface *s, uint32_t seq) {
    id<ZrCompositionHost> host = (id<ZrCompositionHost>)s->bound.superlayer.delegate;
    ZrComposition *p = s->composition;
    if (p && !p->seq_report_bound) {
        p->seq_report_bound = true;
        if ([host respondsToSelector:@selector(zrSetSeqReport:)] && [host respondsToSelector:@selector(zrReportSeqOnRefresh:)]) {
            __weak ZrSurface *owner = s;
            [host zrSetSeqReport:^(uint32_t rseq, uint64_t stamp) {
                ZrSurface *live = owner;
                if (live) surface_presented(live, rseq, stamp, ZR_MTL_TIMING_ESTIMATED);
            }];
            p->seq_report_ok = true;
        }
    }
    if (p && p->seq_report_ok) {
        [host zrReportSeqOnRefresh:seq];
        return;
    }
    __weak ZrSurface *owner = s;
    [host zrReportOnRefresh:^(uint64_t stamp) {
        ZrSurface *live = owner;
        if (live) surface_presented(live, seq, stamp, ZR_MTL_TIMING_ESTIMATED);
    }];
}

static void publish_scheduled(ZrSurface *s, ZrPlane *plane, id<MTLCommandBuffer> cb, uint32_t seq) {
    [cb waitUntilScheduled];
    ZrComposition *p = s->composition;
    CAMetalLayer *l = s->bound;
    id<MTLTexture> tex = plane->texture;
    if (cb.status == MTLCommandBufferStatusError || !p || !l ||
        !can_compose(l, (uint32_t)tex.width, (uint32_t)tex.height)) {
        if (p) {
            p->count = 0;
            p->snapshot_plane = nil;
            p->prev_draws_valid = false;
            p->curr_draws_valid = false;
        }
        surface_presented(s, seq, 0, ZR_MTL_TIMING_ESTIMATED);
        return;
    }
    id<ZrCompositionHost> host = (id<ZrCompositionHost>)l.superlayer.delegate;
    BOOL hidden = [host respondsToSelector:@selector(zrWindowHidden)] && [host zrWindowHidden];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (p->root.superlayer != l.superlayer) [l.superlayer insertSublayer:p->root above:l];
    BOOL opaque = l.opaque;
    if (p->root.opaque != opaque) p->root.opaque = opaque;
    CGRect lf = l.frame;
    if (!CGRectEqualToRect(p->root.frame, lf)) p->root.frame = lf;
    CGFloat ls = l.contentsScale;
    if (p->root.contentsScale != ls) p->root.contentsScale = ls;
    p->root.contents = (__bridge id)tex.iosurface;
    if (p->patch && p->patch.contents) p->patch.contents = nil;
    if (p->moving && p->moving.contents) p->moving.contents = nil;
    if (!l.hidden) l.hidden = YES;
    [CATransaction commit];
    if (!hidden) [CATransaction flush];
    p->current = plane;
    p->shown = seq;
    // Drop any previous-size planes immediately after switching current so a one-shot resize
    // does not leave an orphaned IOSurface alive while the window rests.
    for (unsigned k = 0; k < ZR_PLANE_CAP; ++k) {
        ZrPlane *pl = p->pool[k];
        if (!pl || pl == p->current) continue;
        if (atomic_load_explicit(&pl->in_flight, memory_order_acquire) != 0) continue;
        if (pl->texture.width != tex.width || pl->texture.height != tex.height) {
            if (p->snapshot_plane == pl) {
                p->snapshot_plane = nil;
                p->count = 0;
            }
            p->pool[k] = nil;
        }
    }
    report_composition(s, seq);
}

static void remember_plane(ZrSurface *s, ZrPlane *plane, const void *instances, uint32_t count, const zr_mtl_batch *batches,
                           uint32_t nbatches, uint32_t nimages, const float clear[4], uint32_t w, uint32_t h) {
    ZrComposition *p = s->composition;
    p->count = 0;
    p->snapshot_plane = nil;
    bool reuse_draws = p->curr_draws_valid && p->curr_insts_ptr == instances && p->curr_insts_count == count &&
                       p->curr_nbatches == nbatches && p->curr_w == w && p->curr_h == h;
    p->prev_draws_valid = false;
    p->curr_draws_valid = false;
    if (!count || count > 16384 || !nbatches || nbatches > count || s->c->stride != sizeof(zr_mtl_inst) ||
        s->effect_count || nimages) return;
    if (s->c->no_damage || p->dmg_skipped || dmg_next_frame_skips_plan(p)) return;
    size_t rows = count * sizeof(zr_mtl_inst), bytes = rows + nbatches * sizeof(*batches);
    if (bytes > p->capacity) {
        void *grown = realloc(p->snapshot, bytes);
        if (!grown) return;
        p->snapshot = grown;
        p->capacity = bytes;
    }
    memcpy(p->snapshot, instances, rows);
    memcpy((char *)p->snapshot + rows, batches, bytes - rows);
    memcpy(p->clear, clear, sizeof p->clear);
    p->atlas = atomic_load(&s->c->atlas_gen);
    p->nbatches = nbatches;
    p->count = count;
    p->snapshot_plane = plane;
    p->snapshot_w = w;
    p->snapshot_h = h;
    p->snapshot_opaque = s->bound.opaque;
    if (reuse_draws) {
        void *tmp = p->prev_draws;
        uint32_t tmp_cap = p->prev_draws_cap;
        p->prev_draws = p->curr_draws;
        p->prev_draws_cap = p->curr_draws_cap;
        p->curr_draws = tmp;
        p->curr_draws_cap = tmp_cap;
        p->prev_ndraws = p->curr_ndraws;
        p->prev_draws_valid = true;
    }
}

static void place_crop(CALayer *layer, CALayer *root, CGRect source, CGRect dest) {
    CGFloat scale = root.contentsScale;
    CGFloat w = root.bounds.size.width * scale, h = root.bounds.size.height * scale;
    // macOS uses lower-left normalized image coordinates for contentsRect.
    source.origin.y = h - CGRectGetMaxY(source);
    if (!root.geometryFlipped) dest.origin.y = h - CGRectGetMaxY(dest);
    layer.frame = CGRectApplyAffineTransform(dest, CGAffineTransformMakeScale(1 / scale, 1 / scale));
    layer.contentsScale = scale;
    layer.contentsRect = CGRectApplyAffineTransform(source, CGAffineTransformMakeScale(1 / w, 1 / h));
    layer.contents = root.contents;
}

// The normal layout, paint and hit-test publication still run. Only skip GPU
// work when the *actual* new draw list is exactly a crop of the last raster.
static bool translate_plane(ZrSurface *s, const void *instances, uint32_t count, const zr_mtl_batch *batches,
                            uint32_t nbatches, uint32_t nimages, const float clear[4], uint32_t w, uint32_t h) {
    ZrComposition *p = s->composition;
    if (!p || !p->current || !p->snapshot_opaque || !s->bound.opaque || clear[3] != 1 || !count || count != p->count ||
        nbatches != p->nbatches || s->effect_count || nimages || p->snapshot_plane != p->current ||
        p->shown + 1 != atomic_load(&s->committed) || p->atlas != atomic_load(&s->c->atlas_gen) ||
        p->current->texture.width != w || p->current->texture.height != h || p->root.contentsScale != s->bound.contentsScale ||
        memcmp(clear, p->clear, sizeof p->clear) ||
        memcmp(batches, (zr_mtl_inst *)p->snapshot + count, nbatches * sizeof(*batches))) return false;
    ZrTranslation t;
    if (!zr_translation(p->snapshot, instances, count, batches, nbatches, w, h, &t)) return false;
    if (!p->patch) {
        CALayer *patch = [CALayer layer], *moving = [CALayer layer];
        if (!patch || !moving) return false;
        p->patch = patch;
        p->moving = moving;
        moving.name = @"zrowui.translation";
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (!p->patch.superlayer) {
        [p->root addSublayer:p->patch];
        [p->root addSublayer:p->moving];
        p->patch.magnificationFilter = p->moving.magnificationFilter = kCAFilterNearest;
    }
    CGRect src = CGRectMake(t.x, t.y, t.w, t.h);
    place_crop(p->patch, p->root, CGRectMake(t.sample_x, t.sample_y, 1, 1), src);
    place_crop(p->moving, p->root, src, CGRectOffset(src, t.dx, t.dy));
    [CATransaction commit];
    [CATransaction flush];
    fx6a_idle_frame(s);
    NSArray<ZrChange *> *changes = nil;
    resolve_pictures(s->c, nil, NULL, 0, NULL, 0, NULL, 0, &changes);
    p->shown = atomic_fetch_add(&s->committed, 1);
    // No GPU interval is invented for a composition-only commit.
    atomic_fetch_add(&s->completed, 1);
    @synchronized(s) {
        if (s->completed_sink) atomic_fetch_add_explicit((_Atomic uint32_t *)s->completed_sink, 1, memory_order_release);
        if (s->notify) s->notify(s->notify_user);
    }
    report_composition(s, p->shown);
    return true;
}

int zr_mtl_plane_pace(uint64_t period, uint64_t work, uint64_t give_back, uint32_t frames, uint32_t *out_late) {
    // Frames begin once a period, take `work`, and find the shown plane given back `give_back` after they began.
    ZrPlanePace c = {0};
    uint32_t spares = 0, late = 0;
    uint64_t t = 1000000000ull;
    for (uint32_t i = 0; i < frames; ++i, t += period) {
        const uint64_t now = t + work;
        uint64_t got = now;
        if (pace_frame(&c) == ZR_PLANE_PAIR && give_back > work) {
            const uint64_t until = plane_deadline(c.last_ns, now, period);
            got = t + give_back;
            if (got > until) { got = until; pace_take_spare(&c); spares++; }
        }
        if (c.last_ns && got > c.last_ns + period * 3 / 2) late++;
        c.last_ns = got;
    }
    if (out_late) *out_late = late;
    return (int)spares;
}
