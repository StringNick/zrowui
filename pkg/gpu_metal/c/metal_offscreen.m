// Objective-C shim, ARC. Every entry point runs in its own autorelease pool.
#import <TargetConditionals.h>
#import <Metal/Metal.h>
#if TARGET_OS_IPHONE
#import <IOSurface/IOSurfaceRef.h>
#import <IOSurface/IOSurfaceObjC.h>
#else
#import <IOSurface/IOSurface.h>
#endif
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>
#import <Foundation/Foundation.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach/mach_time.h>
#include <signal.h>
#include <stdatomic.h>
#include <string.h>
#include <math.h>
#include <os/lock.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <CommonCrypto/CommonDigest.h>
#include "metal_offscreen.h"
#include "metal_shaders_embed.h"
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "composition_host.h"

// Two objects. ZrMtl is the shared half: device, queue, pipeline and the two glyph atlas textures; it is used by one thread
// at a time. ZrSurface is the per-target half: its own ring of ZR_MTL_FRAMES instance buffers, the semaphore counting its
// free slots, next_slot/last_slot, an optional offscreen target and its own presented statistics, so surfaces (the windows)
// never share a slot, a semaphore or a counter. The context owns a main surface (the offscreen path of zr_mtl_render);
// further surfaces come from zr_mtl_surface_create. The opaque zr_mtl* / zr_mtl_surface* are retained objects (bridged),
// released by their destroy. Completion and presented handlers capture their ZrSurface strongly, so it outlives the last
// handler even if destroy gave up waiting; a created surface also keeps its ZrMtl alive.
#ifdef ZR_PROFILE
#define PROFILE(...) __VA_ARGS__
enum { P_UPLOAD=6, P_ENCODE=7, P_COMMIT=8, P_WAIT=9, P_GPU=10, P_SLOT=11, P_DRAWABLE=12, P_PRESENT=13 };
static uint64_t profile_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void profile_emit(zr_profile_sink p, uint8_t kind, uint8_t stage, uint8_t domain, uint8_t validity, uint64_t start, uint64_t end) {
    if (!p.emit) return;
    zr_profile_record r = { .schema=1, .kind=kind, .stage=stage, .clock_domain=domain, .validity=validity,
        .frame_id=p.identity.frame_id, .surface=p.identity.surface, .generation=p.identity.generation,
        .txn=p.identity.txn, .start_ns=start, .end_ns=end };
    p.emit(p.ctx,&r);
}
static uint64_t profile_start(zr_profile_sink p) { return p.emit ? profile_now() : 0; }
static void profile_end(zr_profile_sink p, uint8_t stage, uint8_t validity, uint64_t start) {
    if (p.emit) profile_emit(p,0,stage,0,validity,start,profile_now());
}
typedef struct { zr_profile_sink sink; uint64_t start; uint8_t stage; } ZrProfileWork;
static void profile_stage(ZrProfileWork *w, uint8_t stage) {
    profile_end(w->sink,w->stage,0,w->start);
    w->stage=stage; w->start=profile_start(w->sink);
}
_Static_assert(sizeof(zr_profile_record)==64 && offsetof(zr_profile_record,start_ns)==32, "profile record layout");
// Presented handlers may be discarded without invocation (failed/cancelled drawables).
// ARC releases the native recorder lease even on that path; default builds allocate none.
@interface ZrProfileLease : NSObject { @public zr_profile_sink sink; }
@end
@implementation ZrProfileLease
- (void)dealloc { if (sink.release) sink.release(sink.ctx); }
@end
static ZrProfileLease *profile_lease(zr_profile_sink p) {
    if (!p.retain) return nil;
    ZrProfileLease *lease=[ZrProfileLease new];
    if (lease) { lease->sink=p; p.retain(p.ctx); }
    else profile_emit(p,4,P_PRESENT,1,8,0,0);
    return lease;
}
#else
#define PROFILE(...)
#define profile_stage(...)
#define profile_emit(...)
#define profile_end(...)
#define profile_completed(...)
#define profile_commit(surface, cb) [cb commit]
#define profile_wait(surface, cb) [cb waitUntilCompleted]
#endif /* ZR_PROFILE */
@class ZrSurface;
// One picture's textures and when a frame last drew it. A picture is a pyramid of separate textures, level k half the size of level k - 1
// rounded UP (the odd last row or column counted twice), made on the GPU from the level before by the `halve` kernel when a frame first
// samples that level (custom mip chain: Metal's own mip chain rounds down and filters its own way). Level 0 is the picture.
enum { ZR_MAX_LEVELS = 14 }; // 8192 on a side is 13 halvings
@interface ZrTexture : NSObject {
@public
    id<MTLTexture> levels[ZR_MAX_LEVELS];
    uint32_t w, h;          // level 0
    uint32_t have, valid, total;   // levels allocated, levels filled from current level 0 (1..have), levels the picture has
    uint32_t gen;           // incremented on in-place updates so retained backdrop layers invalidate
    uint64_t bytes;         // GPU bytes of the levels made
    uint64_t used;          // ZrMtl image_frame of the last draw
    uint64_t mark;          // ZrMtl image_frame in which a ZrChange of it was recorded
    id owner;               // of a live picture: what keeps the memory of the texture
    bool pinned;            // level 0 is the sole copy (CPU copy dropped after upload ACK)
}
@end
@implementation ZrTexture
@end
// What one frame added to a picture's textures that only the GPU fills: the levels from `valid_before` on (level 0 is copied by the CPU at once, so
// a new picture has 1). If the frame cannot be encoded those textures are never filled and are taken off again (`rollback_locked`); if its command
// buffer fails the whole picture is dropped (`drop_keys`).
@interface ZrChange : NSObject {
@public
    uint64_t key;
    ZrTexture *z;
    uint32_t have_before;
    uint32_t valid_before;
}
@end
@implementation ZrChange
@end

// The pictures by key: linear probing over a power-of-two array (key 0 is empty: a picture's key is never 0), backward-shift deletion, half
// full at most. Each slot owns a retained ZrTexture (CFBridgingRetain). Looking a picture up makes no object, so a steady frame allocates
// nothing for the cache. Guarded by ZrMtl.img_lock.
typedef struct {
    uint64_t key;
    void *tex;
} ZrPicSlot;
typedef struct {
    ZrPicSlot *slots;
    uint32_t cap, count;
} ZrPictures;

static uint32_t pic_hash(uint64_t k, uint32_t cap) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    return (uint32_t)(k & (cap - 1));
}

static ZrTexture *pic_get(const ZrPictures *p, uint64_t key) {
    if (p->cap == 0 || key == 0) return nil;
    for (uint32_t i = pic_hash(key, p->cap);; i = (i + 1) & (p->cap - 1)) {
        if (p->slots[i].key == key) return (__bridge ZrTexture *)p->slots[i].tex;
        if (p->slots[i].key == 0) return nil;
    }
}

static bool pic_put(ZrPictures *p, uint64_t key, ZrTexture *z) {
    if ((p->count + 1) * 2 > p->cap) { // grow
        uint32_t ncap = p->cap ? p->cap * 2 : 64;
        ZrPicSlot *ns = calloc(ncap, sizeof *ns);
        if (!ns) return false;
        for (uint32_t i = 0; i < p->cap; i++) {
            if (p->slots[i].key == 0) continue;
            uint32_t j = pic_hash(p->slots[i].key, ncap);
            while (ns[j].key != 0) j = (j + 1) & (ncap - 1);
            ns[j] = p->slots[i];
        }
        free(p->slots);
        p->slots = ns;
        p->cap = ncap;
    }
    uint32_t i = pic_hash(key, p->cap);
    while (p->slots[i].key != 0) i = (i + 1) & (p->cap - 1);
    p->slots[i].key = key;
    p->slots[i].tex = (void *)CFBridgingRetain(z);
    p->count++;
    return true;
}

// Removes the picture (and releases it); false if there was none.
static bool pic_del(ZrPictures *p, uint64_t key) {
    if (p->cap == 0 || key == 0) return false;
    uint32_t i = pic_hash(key, p->cap);
    while (p->slots[i].key != key) {
        if (p->slots[i].key == 0) return false;
        i = (i + 1) & (p->cap - 1);
    }
    CFBridgingRelease(p->slots[i].tex);
    p->count--;
    uint32_t hole = i;
    for (uint32_t j = (i + 1) & (p->cap - 1); p->slots[j].key != 0; j = (j + 1) & (p->cap - 1)) {
        uint32_t home = pic_hash(p->slots[j].key, p->cap);
        // The entry at j may move into the hole only if its home is not in the cyclic range (hole, j].
        bool stays = hole <= j ? (home > hole && home <= j) : (home > hole || home <= j);
        if (stays) continue;
        p->slots[hole] = p->slots[j];
        hole = j;
    }
    p->slots[hole].key = 0;
    p->slots[hole].tex = NULL;
    return true;
}

static void pic_free_all(ZrPictures *p) {
    for (uint32_t i = 0; i < p->cap; i++)
        if (p->slots[i].key != 0) CFBridgingRelease(p->slots[i].tex);
    free(p->slots);
    p->slots = NULL;
    p->cap = p->count = 0;
}
// The background half of context creation (see zr_mtl_prepare). Everything but the `lock`-guarded archive state is written before the state
// is published (release store) and read after it (acquire load).
@interface ZrPrep : NSObject {
@public
    id<MTLDevice> device;
    id<MTLLibrary> library;
    MTLRenderPipelineDescriptor *pipeline_desc; // template of the general and the specialized pipelines
    id<MTLRenderPipelineState> pipeline_simple; // zero-spill fallback: kFillExt | kBorder | kGlyph
    id<MTLComputePipelineState> halve;
    id<MTLBinaryArchive> archive;               // nil: no cache directory, or the archive could not be made
    NSString *src;
    NSData *lib_data;                           // the prebuilt metallib (copied at prepare); nil: compile `src`
    const uint8_t *msl_ptr;                     // non-owning embedded MSL bytes (zero-copy)
    size_t msl_len;
    const uint8_t *embed_blob_ptr;              // non-owning embedded ZRMTLLB container (zero-copy)
    size_t embed_blob_len;
    const uint8_t *lib_ptr;                     // non-owning embedded metallib payload slice
    size_t lib_len;
    uint32_t library_origin;                    // ZR_MTL_LIBRARY_*
    NSString *cache_dir;
    NSString *archive_path;
    NSLock *lock;                               // guards archive adds, archive_dirty and saves
    bool archive_dirty;
    bool archive_writable;                      // cache_dir was writable on open: adds, prunes and saves are allowed
    bool archive_loaded;                        // the file existed and loaded: lookups can be tried against it
    // The archive is parked (archive nil, the file kept) once no build has used it for ZR_MTL_ARCHIVE_PARK_MS and the file holds everything
    // it has: a loaded archive is megabytes of process memory that only a pipeline build reads. A later build opens the file again.
    bool archive_parked;
    bool defer_archive;                         // skip opening binary archive at startup when prebuilt metallib loads; open lazily on first variant/halve build
    uint32_t park_gen;                          // under `lock`: bumped by every use; a park scheduled before the last use does nothing
    dispatch_group_t group;                     // entered at prepare, left when the state is published
    dispatch_group_t dev_group;                 // entered when MTLCreateSystemDefaultDevice runs async; left when p->device is assigned
    dispatch_queue_t save_queue;                // serial: archive writes
    _Atomic int state;                          // ZR_MTL_PREP_*
    dispatch_semaphore_t hold;                  // test seam (zr_mtl_prepare_held): the background start waits on it; nil: not held
    _Atomic bool unheld;                        // hold signalled (once)
    _Atomic bool closed;                        // the owner released the prep: the stage in flight finishes, no further one starts
    _Atomic uint32_t save_seq;                  // makes each archive temporary file name unique (two saves never share one)
    int status;
    NSString *message;
    void (*done_fn)(void *);
    void *done_user;
    uint64_t t0, library_ns, pipeline_ns, ready_ns, archive_bytes;
    uint32_t archive_outcome;
}
@end
@implementation ZrPrep
@end

typedef struct {
    int busy;
    int ready;
    int status;
    void *pipeline;
    zr_mtl_effect_binding bindings[ZR_MTL_EFFECT_MAX_BINDINGS];
    uint32_t count;
    uint64_t lib_ns;
    uint64_t pipe_ns;
    char err[512];
} zr_fx_slot;

@interface ZrMtl : NSObject {
@public
    ZrPrep *prep;                          // the compiled library and pipelines this context took
    id<MTLDevice> device;
#if !TARGET_OS_IPHONE
    id<NSObject> device_observer;          // MTLCopyAllDevicesWithObserver token, removed in destroy/dealloc
#endif
    _Atomic bool device_lost;              // set on MTLDeviceWasRemovedNotification / RemovalRequested
    PROFILE(ZrProfileWork profile;) // owner-only CPU encode/upload laps, never touched by callbacks
    id<MTLCommandQueue> queue;
    id<MTLRenderPipelineState> pipeline_simple;   // BGRA8 zero-spill fallback: kFillExt | kBorder | kGlyph
    id<MTLRenderPipelineState> pipeline_no_image; // BGRA8 non-image fallback: all non-image paths (lazy)
    id<MTLRenderPipelineState> pipeline_image_simple; // BGRA8 image fallback without shadow/clip/cont (lazy)
    id<MTLRenderPipelineState> pipeline;          // BGRA8 general pipeline: every shader path incl. kImage (lazy)
    // Separate format-keyed cache entry; float16 ALWAYS blends (no opaque variants).
    id<MTLRenderPipelineState> wide_pipeline;
    id<MTLRenderPipelineState> wide_replace;
    bool wide_failed;
    // Specialized pipelines by class bits 0..7 (render/batch.zig class_*; bits 0..5 the fragment function's constants 0..5, bit 6 draws without blending: opaque cores, bit 7 its constant 6: pictures). A frame never waits for one: until a build on
    // `pipe_queue` is done it draws with the general pipeline, which gives the same pixels; a build that fails leaves the
    // general one for good (staged specialized pipeline design). `pipe_lock` guards variants, vstate and closed.
    id<MTLLibrary> library;
    MTLRenderPipelineDescriptor *pipeline_desc; // template of the specialized pipelines
    NSLock *pipe_lock;
    dispatch_queue_t pipe_queue;                // serial: one compile at a time, off the render thread
    dispatch_group_t cb_group;                  // every command buffer completion handler in flight: teardown waits for it
    // Effect programs (async compile, effect_compile_async): created on first use by the owner thread; at most 4 compile at once.
    dispatch_queue_t effect_queue;
    dispatch_semaphore_t effect_slots;
    dispatch_group_t effect_group;             // every compile enqueued and not yet reported: teardown waits for it
    os_unfair_lock fx_slots_lock;
    zr_fx_slot fx_slots[ZR_MTL_MAX_EFFECTS];
    os_unfair_lock atlas_stage_lock;
    NSMutableArray<id<MTLBuffer>> *atlas_stage_pool;
    id<MTLRenderPipelineState> variants[256];
    _Atomic uint8_t vstate[256];                 // 0 not asked, 1 queued, 2 ready (variants[m] is set), 3 failed
    bool pipes_closed, pipes_warmed;
    bool pipes_sync;                            // tests: build at the first use instead of queueing
    uint64_t pipes_fail_mask;                   // tests: classes whose build is made to fail
    _Atomic uint32_t pipes_built, pipes_failed, pipes_fallbacks;
    // Shared by every surface. A frame binds the textures that are current when it is encoded and the command buffer
    // retains them, so replacing one here (a font or atlas reset, growth) never touches a frame already in flight.
    id<MTLTexture> atlas[2]; // 0 mask R8, 1 color RGBA8
    uint32_t stride, max_instances;
    ZrSurface *main;
    // Picture textures (G0b), keyed by the picture's key, shared by every surface; touched only by the thread that renders (one at a
    // time, like the atlases). `image_empty` is bound where a batch has no picture, so the shader's texture slot is never unbound.
    ZrPictures pics; // the pictures by key (open addressing; no object is made to look one up)
    // Buffers one frame's resolve fills and the next one reuses (cleared, not freed): the result array, the kernel jobs and the changes.
    // They are shared by every surface of the context and used after `img_lock` is released (the encoder reads `pic_out`, the rollback
    // `pic_fresh`). That is safe only because every surface of one context renders on one thread at a time (the contract above);
    // a second rendering thread per context would need per-frame buffers instead.
    NSMutableArray *pic_out;
    NSMutableArray<id<MTLTexture>> *pic_jobs;
    NSMutableArray<ZrChange *> *pic_changes, *pic_fresh;
    uint64_t *evict_buf; // keys chosen for eviction in a pass (the table is not modified while it is walked)
    uint32_t evict_cap;
    id<MTLTexture> image_empty;
    id<MTLComputePipelineState> fx6a_down, fx6a_gaussian, fx6a_gauss_paired;
    bool fx6a_gauss_paired_tried;
    uint32_t fx6a_gauss_cache_r, fx6a_gauss_cache_n;
    float fx6a_gauss_cache_s;
    float fx6a_gauss_cache_pairs[32][2];
    id<MTLRenderPipelineState> fx6a_copy;
    // The backdrop-replace composite (`ps_replace`, dual-source blending): the pipeline of batches with the class bit ZR_CLASS_REPLACE. Built with the
    // effect pipelines (fx6a_pipelines); a missing one fails the frame, it never draws a replace batch source-over.
    id<MTLRenderPipelineState> fx6a_replace;
    id<MTLRenderPipelineState> clear_pipeline;
    bool clear_pipe_failed, no_damage;
    id<MTLSamplerState> fx6a_sampler; // linear clamp-to-edge sampler (ps/ps_replace imageSampler and effect backdrop/inputs)
    id<MTLSamplerState> fx6a_copy_sampler; // linear clamp-to-zero sampler (fx6a_copy present composite)
    _Atomic uint64_t fx6a_bytes; // all surfaces/slots, retained and in flight
    // The surfaces of the context (bridged, unretained), for the FX6a budget's reclaim (metal_fx6a.inc `fx6a_reclaim`): a surface joins when it is made and
    // leaves in its dealloc, which can run on a Metal thread (a completion handler held the last reference), so the list is under `fx6a_lock`.
    os_unfair_lock fx6a_lock;
    void **fx6a_surfaces;
    uint32_t fx6a_nsurfaces, fx6a_capsurfaces;
    uint64_t fx6a_peak, fx6a_evictions, fx6a_busy_frames; // render thread only: the most budgeted bytes held at once, slots let go, frames put off
    _Atomic uint64_t fx6a_allocations; // scratch textures made (any render thread)
    _Atomic uint64_t fx6a_taken; // textures moved from a completed slot of the same surface (any render thread)
    _Atomic uint64_t fx6a_released; // windows' scratch let go after a ring of frames without effects (`fx6a_idle_frame`; any render thread)
    _Atomic uint64_t fx6a_released_idle; // windows' scratch let go when the window went idle (`zr_mtl_surface_fx6a_idle`; any render thread)
    _Atomic uint64_t fx6a_kept; // backdrop layers whose passes a frame skipped because their inputs repeated (`fx6a_keep_plan`; any render thread)
    // Bumped by every write to the glyph atlases (a new texture, a region upload, a swap of the pair): a retained FX6a layer drawn over glyphs is
    // valid only while it has not moved (`fx6a_keep_plan`).
    _Atomic uint64_t atlas_gen;
    // FX6a frames in flight on surfaces that are not held by a test gate (they complete without the render thread): an offscreen frame put off for the
    // budget waits (bounded) on `fx6a_done` for one of them to complete (`render_target`).
    NSCondition *fx6a_done;
    uint32_t fx6a_inflight; // under fx6a_done
    id<MTLComputePipelineState> halve; // the compute kernel that makes the next level of a picture
    uint64_t image_bytes, image_budget, image_frame;
    uint32_t image_idle;
    // `img_lock` guards `pics`, `image_bytes`, `image_frame`, `image_frame_bytes` and the textures' bookkeeping: the thread that renders holds it
    // while it resolves a frame's pictures, and `zr_mtl_image_forget` (the owner thread, when an image is freed with no frame wanted) takes it too.
    NSLock *img_lock;
    // Keys whose command buffer failed (a Metal thread appends, the render thread drops them at its next frame); under `drop_lock`.
    NSLock *drop_lock;
    NSMutableArray<NSNumber *> *drop_keys;
    uint64_t *uploaded_keys; // pinned keys whose L0 texture was created and inserted into `pics` (under `img_lock`)
    uint32_t uploaded_count, uploaded_cap;
    uint64_t image_frame_bytes, image_frame_budget; // texture bytes made so far in this frame, and the most a frame starts new work under
    _Atomic uint32_t has_pic_work;
#ifdef ZR_TEST_HOOKS
    _Atomic uint32_t img_fault;                      // tests: ZR_MTL_FAULT_* one-shot injections
#endif
    _Atomic uint64_t img_uploads, img_upload_bytes, img_evictions, img_failed, img_hits, img_levels;
    _Atomic uint64_t img_deferred, img_last_deferred, img_forgotten, img_rolled_back, img_dropped, img_frame_failures;
    _Atomic uint32_t async_inflight;
    _Atomic uint32_t atlas_copies; // `blit_region` copies the GPU has not finished
    bool gpu_stats;
    FILE *gpu_stats_file;
    os_unfair_lock gpu_stats_lock;
    uint32_t gs_n, gs_enc_frames, gs_last_w, gs_last_h, gs_pclass_n;
    double gs_wait_ms[64], gs_exec_ms[64], gs_total_ms[64];
    uint64_t gs_insts, gs_batches, gs_draws, gs_switches, gs_cnt[7], gs_opaque_insts, gs_pclass_insts[16];
    uint64_t gs_dmg_hits, gs_dmg_scrolls, gs_dmg_full;
    double gs_area[7], gs_opaque_area, gs_dmg_dirty_px, gs_dmg_total_px;
    uint32_t gs_pclass_key[16], gs_pclass_batches[16];
}
@end
static void gpu_stats_flush_locked(ZrMtl *g);
@implementation ZrMtl
- (void)dealloc {
#if !TARGET_OS_IPHONE
    if (device_observer) {
        MTLRemoveDeviceObserver(device_observer);
        device_observer = nil;
    }
#endif
    main = nil; // ensure ZrSurface dealloc runs before freeing fx6a_surfaces when zr_mtl_create fails before keep is set
    if (gpu_stats) {
        os_unfair_lock_lock(&gpu_stats_lock);
        if (gs_n > 0) gpu_stats_flush_locked(self);
        os_unfair_lock_unlock(&gpu_stats_lock);
        if (gpu_stats_file && gpu_stats_file != stderr) {
            fclose(gpu_stats_file);
            gpu_stats_file = NULL;
        }
    }
    pic_free_all(&pics);
    free(evict_buf);
    free(uploaded_keys);
    os_unfair_lock_lock(&fx_slots_lock);
    for (uint32_t i = 0; i < ZR_MTL_MAX_EFFECTS; i++) {
        if (fx_slots[i].pipeline) {
            CFBridgingRelease(fx_slots[i].pipeline);
            fx_slots[i].pipeline = NULL;
        }
    }
    os_unfair_lock_unlock(&fx_slots_lock);
    // The main surface goes after this body (with the ivars) and leaves the list in its dealloc: the list is gone by then.
    os_unfair_lock_lock(&fx6a_lock);
    free(fx6a_surfaces);
    fx6a_surfaces = NULL;
    fx6a_nsurfaces = fx6a_capsurfaces = 0;
    os_unfair_lock_unlock(&fx6a_lock);
}
@end

enum { ZR_PRESENT_CHUNK = 256, ZR_PRESENT_CHUNKS = ZR_PRESENT_RING / ZR_PRESENT_CHUNK };
typedef _Atomic uint64_t zr_present_slot;

@class ZrComposition;
static void stop_composition(ZrSurface *s);
static uint64_t composition_bytes(ZrSurface *s);
@interface ZrSurface : NSObject {
@public
    __unsafe_unretained ZrMtl *c; // the context outlives its main surface (it owns it); a created surface also holds `keep`
    ZrMtl *keep;                  // created surfaces only: keeps the context alive
    id<MTLTexture> target;        // offscreen path
    id<MTLBuffer> instances[ZR_MTL_FRAMES]; // pool of up to ZR_MTL_FRAMES instance buffers; lowest free slot reused
    uint32_t capacity[ZR_MTL_FRAMES];
    uint32_t slot_inst[ZR_MTL_FRAMES]; // which instances[] entry each frame slot currently holds
    _Atomic uint32_t inst_busy;        // bit i set while instances[i] is claimed or in flight on GPU
    zr_mtl_effect effects[ZR_MTL_MAX_EFFECTS];
    uint32_t effect_count, effect_pad;
    zr_mtl_step *steps; // owned copy of the frame's effect plan (render/effect_plan.zig)
    uint32_t steps_cap;
    uint32_t nsteps, plan_refusal;
    zr_mtl_shade shades[ZR_MTL_MAX_SHADES]; // owned copy of the frame's shades (CE3)
    uint32_t shade_blocks[ZR_MTL_MAX_SHADES][64]; // owned copy of each shade's uniform words (<=64)
    uint32_t nshades;
    // FX6a scratch per slot, by index (metal_fx6a.inc): 0 the canvas, 1 + 4i .. 4 + 4i effect i's source (or tile), downsampled, horizontal, vertical.
    // A texture moves to the slot being encoded from a pool of the surface (`fx6a_texture`): an index of the slot not used by its frame, or a completed slot;
    // a texture of the same shape. Unused textures stay until the budget needs them (`fx6a_reclaim`).
    id<MTLTexture> scratch[ZR_MTL_FRAMES][ZR_MTL_INDICES];
    uint64_t scratch_used[ZR_MTL_FRAMES][ZR_MTL_INDEX_WORDS]; // the indices the frame being encoded into the slot uses (bit per index)
    uint64_t scratch_bytes[ZR_MTL_FRAMES];
    uint32_t scratch_limit; // 2=retained context budget
    uint64_t scratch_cost[ZR_MTL_FRAMES][ZR_MTL_INDICES]; // device allocation/reservation sizes, not just logical texel bytes (0: not budgeted, the canvas)
    _Atomic uint32_t fx6a_busy; // bit per slot: an FX6a frame committed into it is in flight (its scratch is not let go for the budget until it completes)
    uint32_t fx6a_idle; // frames committed since the last one that carried effects (render thread; `fx6a_idle_frame`), FX6A_IDLE_FRAMES + 1 once let go
    void (*fx6a_ready)(void *); // zr_mtl_surface_fx6a_idle put off by frames in flight: called once (under @synchronized(self)) when the last completes
    void *fx6a_ready_user;
    // This surface's share of the context's counters (zr_mtl_surface_fx6a_stats): scratch textures made, and times its scratch was let go by the ring
    // of frames without effects and when its window went idle. Atomic: incremented by the render thread, read under `fx6a_lock` by any thread.
    _Atomic uint64_t fx6a_allocations, fx6a_released, fx6a_released_idle;
    // Retained backdrop layers (metal_fx6a.inc `fx6a_keep_plan`): the published result of effect i (a material or a shade the canvas pass splits for)
    // stays in its scratch texture of slot `keep_slot[i]` (pinned there: never moved or let go for the budget), and a frame whose inputs to it are the
    // frame's that drew it publishes that texture without running its passes. `keep_*` below is what the drawing frame saw.
    bool keep_valid[ZR_MTL_KEEP];
    uint32_t keep_slot[ZR_MTL_KEEP];
    uint32_t keep_count;                         // effects of the drawing frame (its records and shades below)
    zr_mtl_effect keep_effects[ZR_MTL_KEEP];
    zr_mtl_shade keep_shades[ZR_MTL_KEEP];       // effect i's shade (kind 2), its block copied into keep_blocks[i]
    uint32_t keep_blocks[ZR_MTL_KEEP][64];
    uint32_t keep_w, keep_h;
    float keep_clear[4];
    uint64_t keep_atlas_gen;
    uint8_t *keep_prefix;                         // the batches, the instances and the pictures below the kept layers, as that frame drew them
    size_t keep_prefix_cap;
    uint32_t keep_nbatches, keep_ninstances, keep_miss, keep_skip;      // how many of each `keep_prefix` holds
    PROFILE(zr_profile_sink profile;)
    uint32_t next_slot, last_slot; // next_slot moves only when a frame is committed into a slot (give-backs leave it)
    dispatch_semaphore_t slots; // counts the free frame slots; slots are used round-robin (the queue completes in order)
    dispatch_semaphore_t single_flight; // 1-token soft serialization to recycle one Metal cmdbuf/tiler pool
    uint32_t sf_skip;             // frames for which that wait is left out
    id<MTLSharedEvent> gate;      // tests: while armed, every frame committed on this surface waits on the GPU for the event (value 1)
    void (*notify)(void *); // set by zr_mtl_surface_notify; called (under @synchronized(self)) after each frame completes
    void *notify_user;
    uint32_t *present_sink; // All sink pointers are protected by @synchronized(self).
    uint32_t *completed_sink, *invalid_present_sink, *present_timing_sink;
    uint64_t *present_seq_sink, *present_time_sink;
    zr_mtl_present_hook present_hook; // zr_mtl_surface_set_present_hook; called under @synchronized(self) for every report, valid or not
    void *present_hook_user;
    _Atomic uint32_t has_completion_sink;
    _Atomic uint32_t has_present_observer;
    CAMetalLayer *bound;          // zr_mtl_surface_bind .. zr_mtl_surface_unbind (owner thread): the layer zr_mtl_present draws into
    ZrComposition *composition;  // owner-thread only, invalidated before unbind
    bool drawables_only;
    zr_mtl_commit_hook pre_commit; // the window's pre-commit hook, called on the owner thread before and after a frame's drawable is presented
    void *pre_commit_user;
#ifdef ZR_TEST_HOOKS
    bool fail_commit;             // zr_mtl_test_fail_commit (owner thread): the next present that reaches its commit fails after BEFORE
#endif
    uint32_t w, h;
    uint32_t binds;               // owner thread: how often a layer was bound
    _Atomic uint32_t committed, completed, presented;
    _Atomic uint32_t gpu_errors; // command buffers Metal completed with MTLCommandBufferStatusError, whatever the frame held (never reset)
    _Atomic uint64_t first_present_ns, last_gpu_ns, full_gpu_ema_ns, epoch_ns, last_present_ns;
    _Atomic uint32_t timing_last; // 1 + the ZR_MTL_TIMING_* of the newest presented report since the last reset; 0: none yet
    zr_present_slot *_Atomic present_chunks[ZR_PRESENT_CHUNKS];  // presented time (absolute ns) of the first frames, chunked lazily by ZR_PRESENT_CHUNK
    // Always-on metrics: the last ZR_METRIC_RING presentations, by presentation index. The handler stores ts and seq, then the index (the marker).
    struct { _Atomic uint64_t ts; _Atomic uint32_t seq; _Atomic uint32_t pidx; _Atomic uint32_t timing; } metric[ZR_METRIC_RING];
    struct { _Atomic uint64_t ts; _Atomic uint64_t gpu_ns; _Atomic uint32_t seq; _Atomic uint32_t gidx; } gpu_metric[ZR_METRIC_RING]; // gpu_ns: the command buffer's GPU duration (CE10)
    _Atomic uint32_t gpu_ended;
    _Atomic uint64_t last_drawable_ns;
    _Atomic uint64_t folded_at_ns;
    _Atomic uint64_t last_readback_ns; // a capture frame: the wait for the GPU and the copy out of the drawable (0: the last frame was not a capture)
    // Capture frames (inspector sessions, test capture windows): the drawable's pixels are copied on the GPU into this shared, CPU-cached
    // buffer in the frame's own command buffer, and read from it after the frame completes. Reading the drawable texture itself
    // (`getBytes`) makes the CPU detile and decompress it, about 60 ms for a 1680 x 2040 frame on the main thread (docs/handoff/owner-wake.md).
    // One per surface: a capture frame waits for its completion before it returns, so the next one finds it free. Grows to the largest frame.
    id<MTLBuffer> readback;
    MTLRenderPassDescriptor *rp;
}
@end
// A frame of the surface was presented (the Metal presented handler, or a report from the window system): its statistics, the metrics ring, and the
// context's count. `timing` (ZR_MTL_TIMING_*) is the report's own: Metal's handler measures, a window system report says whether it did.
static void surface_presented(ZrSurface *c, uint32_t cseq, uint64_t t, uint32_t timing) {
    if (t == 0) {
        @synchronized(c) {
            if (c->invalid_present_sink) atomic_fetch_add_explicit((_Atomic uint32_t *)c->invalid_present_sink, 1, memory_order_release);
            if (c->present_hook) c->present_hook(c->present_hook_user, cseq, 0, atomic_load(&c->committed));
        }
        return;
    }
    uint64_t epoch = atomic_load(&c->epoch_ns);
    uint64_t expected = 0;
    atomic_compare_exchange_strong(&c->first_present_ns, &expected, t > epoch ? t - epoch : 1);
    atomic_store(&c->last_present_ns, t);
    @synchronized(c) {
        // The entry first, then the count (release): a reader that sees the count finds its entry (`zr_mtl_presented_entry`; `Window.presentationNow`
        // reads the last one). The lock orders concurrent reports, so the count is written only here.
        uint32_t idx = atomic_load_explicit(&c->presented, memory_order_relaxed);
        if (idx < ZR_PRESENT_RING) {
            uint32_t ci = idx / ZR_PRESENT_CHUNK;
            zr_present_slot *chunk = atomic_load_explicit(&c->present_chunks[ci], memory_order_relaxed);
            if (!chunk) {
                chunk = calloc(ZR_PRESENT_CHUNK, sizeof *chunk);
                if (chunk) atomic_store_explicit(&c->present_chunks[ci], chunk, memory_order_release);
            }
            if (chunk) atomic_store_explicit(&chunk[idx % ZR_PRESENT_CHUNK], t, memory_order_relaxed);
        }
        uint32_t slot = idx % ZR_METRIC_RING;
        atomic_store(&c->metric[slot].ts, t);
        atomic_store(&c->metric[slot].seq, cseq);
        atomic_store(&c->metric[slot].timing, timing);
        atomic_store(&c->metric[slot].pidx, idx); // the marker after ts, seq and timing: a reader that sees it sees them
        atomic_store(&c->timing_last, timing + 1);
        atomic_store_explicit(&c->presented, idx + 1, memory_order_release);
        // The stale-presentation detector's count (core/stall.zig). Under the same lock as set_present_sink: once a clear returned, no handler touches the old pointer.
        if (c->present_sink) {
            atomic_fetch_add_explicit((_Atomic uint32_t *)c->present_sink, 1, memory_order_release);
            uint64_t old = atomic_load_explicit((_Atomic uint64_t *)c->present_seq_sink, memory_order_relaxed);
            uint32_t delta = cseq - (uint32_t)old;
            if (!(old >> 32) || (delta != 0 && delta < 0x80000000u)) {
                atomic_store_explicit((_Atomic uint64_t *)c->present_time_sink, t, memory_order_relaxed);
                atomic_store_explicit((_Atomic uint32_t *)c->present_timing_sink, timing, memory_order_release);
                atomic_store_explicit((_Atomic uint64_t *)c->present_seq_sink, ((uint64_t)1 << 32) | cseq, memory_order_release);
            }
        }
        if (c->present_hook) c->present_hook(c->present_hook_user, cseq, t, atomic_load(&c->committed));
    }
}
@implementation ZrSurface
- (void)dealloc {
    // Off the list first: a reclaim on the render thread may be letting go of this surface's slots (it holds the lock), then the rest of its bytes.
    os_unfair_lock_lock(&c->fx6a_lock);
    for (uint32_t i = 0; i < c->fx6a_nsurfaces; i++)
        if (c->fx6a_surfaces[i] == (__bridge void *)self) {
            c->fx6a_surfaces[i] = c->fx6a_surfaces[--c->fx6a_nsurfaces];
            break;
        }
    os_unfair_lock_unlock(&c->fx6a_lock);
    for (uint32_t i = 0; i < ZR_MTL_FRAMES; i++) atomic_fetch_sub(&c->fx6a_bytes, scratch_bytes[i]);
    free(steps);
    free(keep_prefix);
    for (uint32_t i = 0; i < ZR_PRESENT_CHUNKS; i++) {
        free(atomic_load_explicit(&present_chunks[i], memory_order_relaxed));
    }
    if (slots) {
        int got = 0;
        while (got < ZR_MTL_FRAMES && dispatch_semaphore_wait(slots, DISPATCH_TIME_NOW) == 0) got++;
        for (int i = 0; i < ZR_MTL_FRAMES; i++) dispatch_semaphore_signal(slots);
    }
    if (single_flight) {
        (void)dispatch_semaphore_wait(single_flight, DISPATCH_TIME_NOW);
        dispatch_semaphore_signal(single_flight);
    }
}
@end

static void set_err(char *err, size_t cap, NSString *msg) {
    if (!err || cap == 0) return;
    strlcpy(err, msg ? msg.UTF8String : "", cap);
}

static uint64_t now_ns(void) {
    static mach_timebase_info_data_t tb;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ mach_timebase_info(&tb); });
    return mach_absolute_time() * tb.numer / tb.denom;
}

#include "metal_resources.inc"

// The fragment function with the shader paths of the class bits `m`: function constants 0..5 from bits 0..5, constant 6 (pictures) from
// bit 7; ZR_PS_GENERAL = every path (the general one).
static id<MTLFunction> ps_function_named(id<MTLLibrary> lib, NSString *name, uint32_t m, NSError **e) {
    MTLFunctionConstantValues *fc = [MTLFunctionConstantValues new];
    for (int i = 0; i < 7; i++) {
        bool v = (m >> (i < 6 ? i : 7)) & 1u;
        [fc setConstantValue:&v type:MTLDataTypeBool atIndex:i];
    }
    return [lib newFunctionWithName:name constantValues:fc error:e];
}
static id<MTLFunction> ps_function(id<MTLLibrary> lib, uint32_t m, NSError **e) {
    return ps_function_named(lib, @"ps", m, e);
}

// An opaque core (bit 6, no pictures) is the colour of its instance whatever the other bits say (render.metal `ps_core`), so its class bits
// collapse to the one pipeline.
static uint32_t canon_class(uint32_t m) {
    return ((m & 64u) && !(m & 128u)) ? 64u : m;
}

// Builds the pipeline of class bits `m` and records it (ready or failed). Runs on `pipe_queue`, or on the caller in sync mode.
static void build_variant(ZrMtl *c, uint32_t m) {
    @autoreleasepool {
        NSError *e = nil;
        id<MTLRenderPipelineState> p = nil;
        [c->pipe_lock lock];
        if (c->pipes_closed) {
            atomic_store_explicit(&c->vstate[m], 0, memory_order_release);
            [c->pipe_lock unlock];
            return;
        }
        bool forced_failure = (c->pipes_fail_mask >> (m & 63u)) & 1u; // (tests: the fail mask names the low six bits)
        [c->pipe_lock unlock];
        if (!forced_failure) {
            MTLRenderPipelineDescriptor *d = [c->pipeline_desc copy];
            d.fragmentFunction = m == 64u ? [c->library newFunctionWithName:@"ps_core"] : ps_function(c->library, m & ~64u, &e);
            if (m & 64u) d.colorAttachments[0].blendingEnabled = NO; // an opaque core: coverage 1 and alpha 1 leave nothing of the destination
            if (d.fragmentFunction) {
                [c->pipe_lock lock];
                bool closed = c->pipes_closed;
                if (closed) atomic_store_explicit(&c->vstate[m], 0, memory_order_release);
                [c->pipe_lock unlock];
                if (closed) return;
                ZrPrep *pr = c->prep;
                // An MTLBinaryArchive is not safe to look up in while another thread adds to it or serializes it (prep_save runs on the
                // save queue): the lookup, the compile and the add are one critical section under the prep's lock. A parked archive is
                // opened again first.
                [pr->lock lock];
                prep_unpark_locked(pr);
                if (pr->archive) {
                    d.binaryArchives = @[pr->archive];
                    // Found in the archive: no compile, nothing to write. A miss compiles and goes into the archive (saved after the warm-up,
                    // or when the archive is parked).
                    if (pr->archive_loaded)
                        p = [c->device newRenderPipelineStateWithDescriptor:d options:MTLPipelineOptionFailOnBinaryArchiveMiss reflection:nil error:&e];
                    if (!p) {
                        d.binaryArchives = nil;
                        p = [c->device newRenderPipelineStateWithDescriptor:d error:&e];
                        if (p && pr->archive_writable && [pr->archive addRenderPipelineFunctionsWithDescriptor:d error:nil]) pr->archive_dirty = true;
                    }
                    prep_park_later_locked(pr);
                    [pr->lock unlock];
                } else {
                    [pr->lock unlock];
                    p = [c->device newRenderPipelineStateWithDescriptor:d error:&e];
                }
            }
        }
        [c->pipe_lock lock];
        if (p) {
            c->variants[m] = p;
            atomic_store_explicit(&c->vstate[m], 2, memory_order_release);
            atomic_fetch_add(&c->pipes_built, 1);
        } else {
            atomic_store_explicit(&c->vstate[m], 3, memory_order_release);
            atomic_fetch_add(&c->pipes_failed, 1);
        }
        [c->pipe_lock unlock];
    }
}

// Asks for the pipeline of class bits `m` if nobody has; the caller holds pipe_lock.
static bool want_variant_locked(ZrMtl *c, uint32_t m) {
    if (atomic_load_explicit(&c->vstate[m], memory_order_relaxed) != 0 || c->pipes_closed) return false;
    atomic_store_explicit(&c->vstate[m], 1, memory_order_relaxed);
    return true;
}

static void queue_variant(ZrMtl *c, uint32_t m) {
    dispatch_async(c->pipe_queue, ^{
        build_variant(c, m);
    });
}

// Builds specialized pipelines strictly on demand when a batch class is first drawn, rather than
// compiling an eager table of unused variants at startup.
static id<MTLRenderPipelineState> build_replace_pipeline(ZrMtl *g, MTLPixelFormat fmt);

// Builds a fallback pipeline (`ZR_PS_NO_IMAGE` or `ZR_PS_GENERAL`) lazily on first need, checking the binary archive first.
// Kept separate from `pipes_built` (which tracks on-demand specialized class variants).
static id<MTLRenderPipelineState> ensure_fallback_pipeline(ZrMtl *c, uint32_t mask) {
    id<MTLRenderPipelineState> __strong *slot =
        (mask == ZR_PS_NO_IMAGE) ? &c->pipeline_no_image :
        (mask == ZR_PS_IMAGE_SIMPLE) ? &c->pipeline_image_simple :
        &c->pipeline;
    if (*slot) return *slot;
    [c->pipe_lock lock];
    id<MTLRenderPipelineState> p = *slot;
    bool closed = c->pipes_closed;
    [c->pipe_lock unlock];
    if (p || closed) return p;
    @autoreleasepool {
        NSError *e = nil;
        MTLRenderPipelineDescriptor *d = [c->pipeline_desc copy];
        d.fragmentFunction = ps_function(c->library, mask, &e);
        if (d.fragmentFunction) {
            ZrPrep *pr = c->prep;
            if (pr) {
                [pr->lock lock];
                prep_unpark_locked(pr);
                if (pr->archive) {
                    d.binaryArchives = @[pr->archive];
                    if (pr->archive_loaded)
                        p = [c->device newRenderPipelineStateWithDescriptor:d options:MTLPipelineOptionFailOnBinaryArchiveMiss reflection:nil error:&e];
                    if (!p) {
                        d.binaryArchives = nil;
                        p = [c->device newRenderPipelineStateWithDescriptor:d error:&e];
                        if (p && pr->archive_writable && [pr->archive addRenderPipelineFunctionsWithDescriptor:d error:nil]) pr->archive_dirty = true;
                    }
                    prep_park_later_locked(pr);
                    [pr->lock unlock];
                } else {
                    [pr->lock unlock];
                    p = [c->device newRenderPipelineStateWithDescriptor:d error:&e];
                }
            } else {
                p = [c->device newRenderPipelineStateWithDescriptor:d error:&e];
            }
        }
    }
    if (!p) return nil;
    [c->pipe_lock lock];
    if (!*slot) *slot = p;
    p = *slot;
    [c->pipe_lock unlock];
    return p;
}

// The pipeline for a batch class. It never waits for a compile: class 0 is the general pipeline; a specialized one that is
// not built yet is queued and a minimal-spill fallback draws meanwhile (same pixels); one that failed to build stays on fallback.
static id<MTLRenderPipelineState> pipeline_for(ZrMtl *c, uint32_t pclass, bool allow_queue_variant) {
    // The backdrop-replace composite (`ps_replace`, dual-source blending): built lazily so webview hole punches work without FX6a passes too.
    if (pclass & ZR_CLASS_REPLACE) return c->fx6a_replace ? c->fx6a_replace : build_replace_pipeline(c, MTLPixelFormatBGRA8Unorm);
    if (!(pclass & 0x80000000u)) return ensure_fallback_pipeline(c, ZR_PS_GENERAL);
    uint32_t m = canon_class(pclass & 255u);
    // Ready variants, nearly every call once warm, without the lock (published by the release store of the state).
    if (atomic_load_explicit(&c->vstate[m], memory_order_acquire) == 2) return c->variants[m];
    [c->pipe_lock lock];
    uint8_t st = atomic_load_explicit(&c->vstate[m], memory_order_relaxed);
    id<MTLRenderPipelineState> p = st == 2 ? c->variants[m] : nil;
    bool sync = c->pipes_sync;
    bool ask = st == 0 && (sync || allow_queue_variant) && want_variant_locked(c, m);
    [c->pipe_lock unlock];
    if (p) return p;
    if (ask) {
        if (sync) {
            build_variant(c, m);
            [c->pipe_lock lock];
            p = atomic_load_explicit(&c->vstate[m], memory_order_relaxed) == 2 ? c->variants[m] : nil;
            [c->pipe_lock unlock];
            if (p) return p;
        } else {
            queue_variant(c, m);
        }
    }
    atomic_fetch_add(&c->pipes_fallbacks, 1);
    if (m == 64u || (m & ~ZR_PS_SIMPLE) == 0u) return c->pipeline_simple;
    if ((m & 128u) == 0u) return ensure_fallback_pipeline(c, ZR_PS_NO_IMAGE);
    if ((m & ~ZR_PS_IMAGE_SIMPLE) == 0u) {
        id<MTLRenderPipelineState> ip = ensure_fallback_pipeline(c, ZR_PS_IMAGE_SIMPLE);
        if (ip) return ip;
    }
    return ensure_fallback_pipeline(c, ZR_PS_GENERAL);
}

void zr_mtl_image_stats_get(zr_mtl *ctx, zr_mtl_image_stats *out) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || !out) return;
    [c->img_lock lock];
    out->textures = c->pics.count;
    out->bytes = c->image_bytes;
    out->frames = c->image_frame;
    [c->img_lock unlock];
    out->uploads = atomic_load(&c->img_uploads);
    out->upload_bytes = atomic_load(&c->img_upload_bytes);
    out->evictions = atomic_load(&c->img_evictions);
    out->levels = atomic_load(&c->img_levels);
    out->failed = atomic_load(&c->img_failed);
    out->hits = atomic_load(&c->img_hits);
    out->deferred = atomic_load(&c->img_deferred);
    out->last_deferred = atomic_load(&c->img_last_deferred);
    out->forgotten = atomic_load(&c->img_forgotten);
    out->rolled_back = atomic_load(&c->img_rolled_back);
    out->dropped = atomic_load(&c->img_dropped);
    out->frame_failures = atomic_load(&c->img_frame_failures);
}

void zr_mtl_image_limits(zr_mtl *ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c) return;
    [c->img_lock lock];
    if (budget_bytes) c->image_budget = budget_bytes;
    if (idle_frames) c->image_idle = idle_frames;
    if (frame_budget_bytes) c->image_frame_budget = frame_budget_bytes;
    [c->img_lock unlock];
}

#ifdef ZR_TEST_HOOKS
void zr_mtl_image_fault(zr_mtl *ctx, uint32_t mask) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (c) atomic_store(&c->img_fault, mask);
}
#endif

void zr_mtl_image_forget(zr_mtl *ctx, const uint64_t *keys, uint32_t n) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || (n && !keys)) return;
    @autoreleasepool {
        [c->img_lock lock];
        drain_drops(c);
        for (uint32_t i = 0; i < n; i++) {
            if (pic_get(&c->pics, keys[i])) atomic_fetch_add(&c->img_forgotten, 1);
            drop_key(c, keys[i]);
        }
        [c->img_lock unlock];
    }
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

void zr_mtl_image_retain_only(zr_mtl *ctx, const uint64_t *keys, uint32_t n) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || (n && !keys)) return;
    @autoreleasepool {
        uint64_t *keep = n ? malloc((size_t)n * sizeof *keep) : NULL;
        if (n && !keep) return; // out of memory: the pictures age out by the LRU rules instead
        if (n) memcpy(keep, keys, (size_t)n * sizeof *keep);
        qsort(keep, n, sizeof *keep, cmp_u64);
        [c->img_lock lock];
        drain_drops(c);
        if (evict_reserve(c, c->pics.count)) {
            uint32_t m = 0;
            for (uint32_t i = 0; i < c->pics.cap; i++) {
                uint64_t k = c->pics.slots[i].key;
                if (k != 0 && !(n && bsearch(&k, keep, n, sizeof *keep, cmp_u64))) c->evict_buf[m++] = k;
            }
            for (uint32_t i = 0; i < m; i++) {
                atomic_fetch_add(&c->img_forgotten, 1);
                drop_key(c, c->evict_buf[i]);
            }
        }
        [c->img_lock unlock];
        free(keep);
    }
}

uint32_t zr_mtl_image_take_uploaded(zr_mtl *ctx, uint64_t *out, uint32_t cap) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || !out || cap == 0) return 0;
    uint32_t n = 0;
    @autoreleasepool {
        [c->img_lock lock];
        if (c->uploaded_count > 0) {
            n = c->uploaded_count < cap ? c->uploaded_count : cap;
            memcpy(out, c->uploaded_keys, (size_t)n * sizeof *out);
            if (n < c->uploaded_count) {
                memmove(c->uploaded_keys, c->uploaded_keys + n, (size_t)(c->uploaded_count - n) * sizeof *out);
            }
            c->uploaded_count -= n;
        }
        [c->img_lock unlock];
    }
    return n;
}

int zr_mtl_image_update(zr_mtl *ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format, const uint8_t *pixels, size_t len) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    const uint32_t bpp = image_bpp(format);
    if (!c || key == 0 || !pixels || w == 0 || h == 0 || w > ZR_MTL_IMAGE_MAX_SIDE || h > ZR_MTL_IMAGE_MAX_SIDE ||
        bpp == 0 || len != (size_t)w * h * bpp) {
        return 0;
    }
    const MTLPixelFormat want_fmt = format == ZR_MTL_IMAGE_R8 ? MTLPixelFormatR8Unorm : MTLPixelFormatRGBA8Unorm;
    int updated = 0;
    @autoreleasepool {
        [c->img_lock lock];
        drain_drops(c);
        ZrTexture *z = pic_get(&c->pics, key);
        if (z) {
            if (z->w == w && z->h == h && z->levels[0].pixelFormat == want_fmt &&
                atomic_load_explicit(&c->async_inflight, memory_order_acquire) == 0) {
                [z->levels[0] replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:pixels bytesPerRow:(NSUInteger)w * bpp];
                z->valid = 1;
                z->gen++;
                atomic_fetch_add(&c->img_upload_bytes, (uint64_t)w * h * bpp);
                updated = 1;
            } else if (z->pinned) {
                zr_mtl_image rep = { .key = key, .w = w, .h = h, .pixels = pixels, .format = format, .reserved = ZR_MTL_IMAGE_PINNED };
                ZrTexture *nz = make_picture(c, &rep);
                if (nz) {
                    nz->gen = z->gen + 1;
                    nz->used = z->used;
                    drop_key(c, key);
                    if (pic_put(&c->pics, key, nz)) {
                        c->image_bytes += nz->bytes;
                        updated = 1;
                    }
                } else {
                    drop_key(c, key);
                }
            } else {
                drop_key(c, key);
            }
        }
        [c->img_lock unlock];
    }
    return updated;
}

void zr_mtl_pipelines_configure(zr_mtl *ctx, int sync, uint64_t fail_mask) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c) return;
    [c->pipe_lock lock];
    c->pipes_sync = sync != 0;
    c->pipes_fail_mask = fail_mask;
    [c->pipe_lock unlock];
}

void zr_mtl_pipelines_wait(zr_mtl *ctx) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (c) dispatch_sync(c->pipe_queue, ^{
    });
}

void zr_mtl_pipeline_stats(zr_mtl *ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c) return;
    if (built) *built = atomic_load(&c->pipes_built);
    if (failed) *failed = atomic_load(&c->pipes_failed);
    if (fallbacks) *fallbacks = atomic_load(&c->pipes_fallbacks);
}

#ifdef ZR_PROFILE
void zr_mtl_surface_profile(zr_mtl_surface *surface, const zr_profile_sink *p) {
    ZrSurface *s=(__bridge ZrSurface *)surface;
    if (s) s->profile=p?*p:(zr_profile_sink){0};
}
static void profile_completed(zr_profile_sink p, id<MTLCommandBuffer> done) {
    bool valid=done.status==MTLCommandBufferStatusCompleted && done.GPUStartTime>0 && done.GPUEndTime>=done.GPUStartTime;
    profile_emit(p,0,P_GPU,1,valid?0:3,valid?(uint64_t)(done.GPUStartTime*1e9):0,valid?(uint64_t)(done.GPUEndTime*1e9):0);
    profile_emit(p,5,P_GPU,1,valid?6:3,0,0);
    if (p.release) p.release(p.ctx);
}
static void profile_commit(ZrSurface *s, id<MTLCommandBuffer> cb) {
    zr_profile_sink p=s->profile;
    uint64_t start=profile_start(p);
    [cb commit];
    profile_end(p,P_COMMIT,0,start);
    profile_emit(p,5,P_COMMIT,0,5,0,0);
}
static void profile_wait(ZrSurface *s, id<MTLCommandBuffer> cb) {
    uint64_t start=profile_start(s->profile);
    [cb waitUntilCompleted];
    profile_end(s->profile,P_WAIT,cb.status==MTLCommandBufferStatusCompleted?0:3,start);
}
#endif /* ZR_PROFILE */
static NSArray<NSNumber *> *copy_change_keys(NSArray<ZrChange *> *changes) {
    if (!changes.count) return nil;
    NSMutableArray<NSNumber *> *keys = [NSMutableArray arrayWithCapacity:changes.count];
    for (ZrChange *ch in changes) [keys addObject:@(ch->key)];
    return keys;
}

static const uint32_t ZR_EXT_FLAG = 0x80000000u;
static const uint32_t ZR_WORLD_FLAG = 0x40000000u;
static const uint32_t ZR_ROW_MASK = ~(0x80000000u | 0x40000000u);

typedef struct {
    float rect[4];
    float radii[4];
    float color[4];
    float kind;
    float extra;
    uint32_t border;
    uint32_t clip;
} zr_mtl_inst;
_Static_assert(sizeof(zr_mtl_inst) == 64, "zr_mtl_inst must be 64 bytes");

static inline bool can_coalesce_proj(const zr_mtl_inst *insts, uint32_t count, const zr_mtl_batch *x) {
    if (x->image != 0 || x->count == 0 || x->w == 0 || x->h == 0) return false;
    if (x->first >= count || x->count > count - x->first) return false;
    const zr_mtl_inst *base = &insts[x->first];
    if ((base->clip & ZR_WORLD_FLAG) == 0) return false;
    const uint32_t row1 = base->clip & ZR_ROW_MASK;
    if (row1 == 0 || row1 >= count) return false;
    const zr_mtl_inst *desc = &insts[row1 - 1];
    const zr_mtl_inst *cov = &insts[row1];
    if (desc->radii[2] != 0.0f || desc->radii[3] != 0.0f || desc->color[0] != 1.0f) return false;
    if (cov->extra != 0.0f || cov->border != 0 || cov->rect[2] != 0.0f || cov->rect[3] != 0.0f) return false;
    return true;
}

#include "metal_fx6a.inc"

void zr_mtl_fx6a_stats_get(zr_mtl *ctx, zr_mtl_fx6a_stats *out) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || !out) return;
    *out = (zr_mtl_fx6a_stats){ .bytes = atomic_load(&c->fx6a_bytes), .cap = FX6A_CONTEXT_BYTES, .peak = c->fx6a_peak, .evictions = c->fx6a_evictions,
                                .busy_frames = c->fx6a_busy_frames, .device_allocated = c->device.currentAllocatedSize,
                                .allocations = atomic_load(&c->fx6a_allocations), .taken = atomic_load(&c->fx6a_taken),
                                .released = atomic_load(&c->fx6a_released), .released_idle = atomic_load(&c->fx6a_released_idle),
                                .kept = atomic_load(&c->fx6a_kept) };
    os_unfair_lock_lock(&c->fx6a_lock);
    for (uint32_t i = 0; i < c->fx6a_nsurfaces; i++) {
        ZrSurface *o = (__bridge ZrSurface *)c->fx6a_surfaces[i];
        for (uint32_t j = 0; j < ZR_MTL_FRAMES; j++)
            for (uint32_t k = 0; k < ZR_MTL_INDICES; k++)
                if (o->scratch_cost[j][k]) out->allocated += o->scratch[j][k].allocatedSize;
                else if (o->scratch[j][k]) out->canvas += o->scratch[j][k].allocatedSize;
    }
    os_unfair_lock_unlock(&c->fx6a_lock);
}

void zr_mtl_surface_fx6a_stats_get(zr_mtl_surface *surface, zr_mtl_surface_fx6a_stats *out) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!out) return;
    *out = (zr_mtl_surface_fx6a_stats){ 0 };
    if (!s) return;
    out->allocations = atomic_load(&s->fx6a_allocations);
    out->released = atomic_load(&s->fx6a_released);
    out->released_idle = atomic_load(&s->fx6a_released_idle);
    os_unfair_lock_lock(&s->c->fx6a_lock);
    for (uint32_t j = 0; j < ZR_MTL_FRAMES; j++) {
        out->bytes += s->scratch_bytes[j];
        for (uint32_t k = 0; k < ZR_MTL_INDICES; k++) {
            if (!s->scratch[j][k]) continue;
            out->textures++;
            if (!s->scratch_cost[j][k]) out->canvas += s->scratch[j][k].allocatedSize;
        }
    }
    out->bytes += out->canvas;
    os_unfair_lock_unlock(&s->c->fx6a_lock);
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void gpu_stats_flush_locked(ZrMtl *g) {
    if (!g->gpu_stats_file || g->gs_n == 0) return;
    uint32_t n = g->gs_n;
    double w[64], e[64], t[64];
    memcpy(w, g->gs_wait_ms, n * sizeof(double));
    memcpy(e, g->gs_exec_ms, n * sizeof(double));
    memcpy(t, g->gs_total_ms, n * sizeof(double));
    qsort(w, n, sizeof(double), cmp_double);
    qsort(e, n, sizeof(double), cmp_double);
    qsort(t, n, sizeof(double), cmp_double);
    uint32_t i50 = n / 2;
    uint32_t i95 = (uint32_t)((double)n * 0.95);
    if (i95 >= n) i95 = n - 1;
    double fn = g->gs_enc_frames ? (double)g->gs_enc_frames : (double)n;
    fprintf(g->gpu_stats_file,
            "[gpu-stats] n=%u enc=%u size=%ux%u wait_p50=%.2fms exec_p50=%.2fms total_p50=%.2fms wait_p95=%.2fms exec_p95=%.2fms | "
            "insts=%.0f batches=%.0f draws=%.0f sw=%.0f fb=%u | "
            "fill=%.0f(%.2fMpx) opq=%.0f(%.2fMpx) sh=%.0f(%.2fMpx) gl=%.0f(%.2fMpx) img=%.0f clip=%.0f ext=%.0f | "
            "dmg=%llu/%llu/%llu dirty=%.1f%%\n",
            n, g->gs_enc_frames, g->gs_last_w, g->gs_last_h, w[i50], e[i50], t[i50], w[i95], e[i95],
            (double)g->gs_insts / fn, (double)g->gs_batches / fn, (double)g->gs_draws / fn, (double)g->gs_switches / fn,
            atomic_load(&g->pipes_fallbacks),
            (double)g->gs_cnt[0] / fn, g->gs_area[0] / (fn * 1e6),
            (double)g->gs_opaque_insts / fn, g->gs_opaque_area / (fn * 1e6),
            (double)g->gs_cnt[1] / fn, g->gs_area[1] / (fn * 1e6),
            (double)(g->gs_cnt[2] + g->gs_cnt[3]) / fn, (g->gs_area[2] + g->gs_area[3]) / (fn * 1e6),
            (double)g->gs_cnt[6] / fn, (double)g->gs_cnt[4] / fn, (double)g->gs_cnt[5] / fn,
            (unsigned long long)g->gs_dmg_hits, (unsigned long long)g->gs_dmg_scrolls, (unsigned long long)g->gs_dmg_full,
            g->gs_dmg_total_px > 0.0 ? (100.0 * g->gs_dmg_dirty_px / g->gs_dmg_total_px) : 0.0);
    if (g->gs_pclass_n > 0) {
        fprintf(g->gpu_stats_file, "[gpu-stats] pclasses:");
        for (uint32_t i = 0; i < g->gs_pclass_n; i++) {
            uint32_t pk = g->gs_pclass_key[i];
            uint32_t vst = (pk & 0x80000000u) ? atomic_load(&g->vstate[canon_class(pk & 255u)]) : 255;
            fprintf(g->gpu_stats_file, " 0x%x(b=%.1f,i=%.0f,st=%u)", pk & 0x1ffu, (double)g->gs_pclass_batches[i] / fn, (double)g->gs_pclass_insts[i] / fn, vst);
        }
        fprintf(g->gpu_stats_file, "\n");
    }
    fflush(g->gpu_stats_file);
    g->gs_n = g->gs_enc_frames = g->gs_pclass_n = 0;
    g->gs_insts = g->gs_batches = g->gs_draws = g->gs_switches = g->gs_opaque_insts = 0;
    g->gs_dmg_hits = g->gs_dmg_scrolls = g->gs_dmg_full = 0;
    g->gs_opaque_area = g->gs_dmg_dirty_px = g->gs_dmg_total_px = 0;
    memset(g->gs_cnt, 0, sizeof g->gs_cnt);
    memset(g->gs_area, 0, sizeof g->gs_area);
}

static void gpu_stats_record_encode(ZrMtl *g, uint32_t w, uint32_t h, const zr_mtl_inst *insts, uint32_t count,
                                    const zr_mtl_batch *batches, uint32_t nbatches, uint32_t draws, uint32_t switches) {
    os_unfair_lock_lock(&g->gpu_stats_lock);
    g->gs_enc_frames++;
    g->gs_last_w = w;
    g->gs_last_h = h;
    g->gs_insts += count;
    g->gs_batches += nbatches;
    g->gs_draws += draws;
    g->gs_switches += switches;
    for (uint32_t b = 0; b < nbatches; b++) {
        const zr_mtl_batch *x = &batches[b];
        if (!x->count) continue;
        uint32_t pk = x->pclass & 0x800001ffu;
        uint32_t slot = g->gs_pclass_n;
        for (uint32_t i = 0; i < g->gs_pclass_n; i++) {
            if (g->gs_pclass_key[i] == pk) { slot = i; break; }
        }
        if (slot == g->gs_pclass_n && slot < 16) {
            g->gs_pclass_key[slot] = pk;
            g->gs_pclass_batches[slot] = 0;
            g->gs_pclass_insts[slot] = 0;
            g->gs_pclass_n++;
        }
        if (slot < 16) {
            g->gs_pclass_batches[slot]++;
            g->gs_pclass_insts[slot] += x->count;
        }
        if (insts && x->first < count && x->count <= count - x->first) {
            bool is_opaque = (x->pclass & 0x80000040u) == 0x80000040u;
            for (uint32_t k = x->first; k < x->first + x->count; k++) {
                const zr_mtl_inst *in = &insts[k];
                int kind = (int)(in->kind + 0.25f);
                if (kind < 0 || kind > 6) continue;
                g->gs_cnt[kind]++;
                if (kind == 4 || kind == 5) continue;
                float e = (kind == 1) ? (3.0f * in->extra + 1.0f) : ((kind == 0) ? 1.0f : 0.0f);
                float ix0 = fmaxf(in->rect[0] - e, (float)x->x);
                float iy0 = fmaxf(in->rect[1] - e, (float)x->y);
                float ix1 = fminf(in->rect[0] + in->rect[2] + e, (float)(x->x + x->w));
                float iy1 = fminf(in->rect[1] + in->rect[3] + e, (float)(x->y + x->h));
                double area = (double)fmaxf(0.0f, ix1 - ix0) * (double)fmaxf(0.0f, iy1 - iy0);
                g->gs_area[kind] += area;
                if (is_opaque && kind == 0) {
                    g->gs_opaque_insts++;
                    g->gs_opaque_area += area;
                }
            }
        }
    }
    os_unfair_lock_unlock(&g->gpu_stats_lock);
}

static void gpu_stats_record_done(ZrMtl *g, double commit_t, double start_t, double end_t) {
    if (!g || !g->gpu_stats || !(end_t > 0)) return;
    os_unfair_lock_lock(&g->gpu_stats_lock);
    if (g->gs_n < 64) {
        uint32_t idx = g->gs_n++;
        g->gs_wait_ms[idx] = (start_t > commit_t ? start_t - commit_t : 0.0) * 1e3;
        g->gs_exec_ms[idx] = (end_t > start_t ? end_t - start_t : 0.0) * 1e3;
        g->gs_total_ms[idx] = (end_t > commit_t ? end_t - commit_t : 0.0) * 1e3;
    }
    if (g->gs_n >= 30) gpu_stats_flush_locked(g);
    os_unfair_lock_unlock(&g->gpu_stats_lock);
}

enum { ZR_DMG_MAX_RECTS = 16 };
typedef struct {
    bool active;
    __unsafe_unretained id<MTLTexture> prev_tex;
    bool has_scroll;
    bool verified_plain;
    int32_t dx, dy;
    uint32_t kx0, ky0, kx1, ky1;
    uint32_t ndirty;
    MTLScissorRect dirty[ZR_DMG_MAX_RECTS];
} ZrDamagePlan;

static bool ensure_clear_pipeline(ZrMtl *g) {
    if (g->clear_pipeline) return true;
    // Fast path: reuse the already-compiled opaque-core pipeline (`vs` + `ps_core`, blendingEnabled = NO).
    if (atomic_load_explicit(&g->vstate[64u], memory_order_acquire) == 2u) {
        [g->pipe_lock lock];
        if (!g->clear_pipeline && g->variants[64u]) g->clear_pipeline = g->variants[64u];
        bool ok = g->clear_pipeline != nil;
        [g->pipe_lock unlock];
        if (ok) return true;
    }
    [g->pipe_lock lock];
    if (!g->clear_pipeline && !g->clear_pipe_failed) {
        // Zero runtime newLibraryWithSource: compile directly from the prebuilt library's `vs` + `ps_core`.
        if (g->variants[64u]) {
            g->clear_pipeline = g->variants[64u];
        } else if (g->library && g->pipeline_desc) {
            NSError *err = nil;
            MTLRenderPipelineDescriptor *d = [g->pipeline_desc copy];
            d.fragmentFunction = [g->library newFunctionWithName:@"ps_core"];
            d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
            d.colorAttachments[0].blendingEnabled = NO;
            if (d.vertexFunction && d.fragmentFunction) {
                g->clear_pipeline = [g->device newRenderPipelineStateWithDescriptor:d error:&err];
            }
        }
        if (!g->clear_pipeline) g->clear_pipe_failed = true;
    }
    bool ok = g->clear_pipeline != nil;
    [g->pipe_lock unlock];
    return ok;
}

static void encode_dmg_clear_rects(id<MTLRenderCommandEncoder> enc, ZrMtl *g, uint32_t tw, uint32_t th,
                                   const float clear[4], const MTLScissorRect *rects, uint32_t nrects) {
    if (!nrects) return;
    // `clear` is premultiplied RGBA; `ps_core` outputs `premul(color)`, so un-premultiply RGB when alpha > 0.
    const float ca = clear[3];
    const float cr = ca > 0.0f ? (clear[0] / ca) : 0.0f;
    const float cg = ca > 0.0f ? (clear[1] / ca) : 0.0f;
    const float cb_col = ca > 0.0f ? (clear[2] / ca) : 0.0f;
    const zr_mtl_inst clear_inst = {
        .rect = { 0.0f, 0.0f, (float)tw, (float)th },
        .radii = { 0.0f, 0.0f, 0.0f, 0.0f },
        .color = { cr, cg, cb_col, ca },
        .kind = 0.0f,
        .extra = 0.0f,
        .border = 0u,
        .clip = 0u,
    };
    const float clear_push[4] = { (float)tw, (float)th, 0.0f, 0.0f };
    [enc setRenderPipelineState:g->clear_pipeline];
    [enc setVertexBytes:&clear_inst length:sizeof(clear_inst) atIndex:0];
    [enc setVertexBytes:clear_push length:sizeof(clear_push) atIndex:1];
    [enc setFragmentBytes:&clear_inst length:sizeof(clear_inst) atIndex:0];
    for (uint32_t d = 0; d < nrects; d++) {
        [enc setScissorRect:rects[d]];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    }
}

static inline void dmg_blit_rect(id<MTLBlitCommandEncoder> blit, id<MTLTexture> src, id<MTLTexture> dst,
                                 uint32_t sx, uint32_t sy, uint32_t w, uint32_t h, uint32_t dx, uint32_t dy) {
    if (!w || !h) return;
    [blit copyFromTexture:src sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(sx, sy, 0)
               sourceSize:MTLSizeMake(w, h, 1) toTexture:dst destinationSlice:0 destinationLevel:0
        destinationOrigin:MTLOriginMake(dx, dy, 0)];
}

typedef struct {
    uint32_t cseq;
    bool is_async;
    bool count_presented;
    double gs_commit_t;
    _Atomic uint32_t *plane_a;
    _Atomic uint32_t *plane_b;
    __unsafe_unretained id hold_a;
    __unsafe_unretained id hold_b;
} ZrPresentDone;

// Copies the instances into the slot's buffer (growing it) and encodes the pass into a new command buffer whose
// completion hands the slot back. On failure the slot is already released.
static id<MTLCommandBuffer> encode_inner(ZrSurface *c, uint32_t slot, id<MTLTexture> tex, uint32_t tw, uint32_t th, const void *instances,
                                   uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches, const zr_mtl_image *images,
                                   uint32_t nimages, const float clear[4], const ZrDamagePlan *dmg, const ZrPresentDone *pdone, bool *pdone_used,
                                   char *err, size_t err_cap, int *rc) {
    (void)ZR_EXT_FLAG;
    if (tex.pixelFormat == MTLPixelFormatRGBA16Float && (c->effect_count || !c->c->wide_pipeline)) {
        set_err(err, err_cap, @"float16 requires its own pipeline and cannot use FX6a scratch/copy");
        dispatch_semaphore_signal(c->slots);
        *rc = ZR_MTL_INVALID;
        return nil;
    }
    if (count && nbatches && !(dmg && dmg->verified_plain) && !instances_ok(instances, c->c->stride, count, batches, nbatches)) {
        set_err(err, err_cap, @"invalid extended/world/clip instance reference");
        dispatch_semaphore_signal(c->slots);
        *rc = ZR_MTL_INVALID;
        return nil;
    }
    profile_stage(&c->c->profile,P_UPLOAD);
    // Soft single-flight serialization for plain (non-FX6a, ungated) frames: on Apple Silicon each
    // concurrent command buffer reserves ~8-9 MiB of TBDR tiler + IOAccelerator pool memory.
    // Waiting briefly (up to 4 ms, 0 CPU time) lets the previous <2 ms frame finish and recycle
    // its command buffer pool while leaving >4 ms headroom for 120 Hz fps/p99; if the GPU is
    // genuinely busy, fall back to pipelining after 4 ms.
    bool got_sf = false;
    if (!c->effect_count && !c->gate && c->single_flight) {
        if (dispatch_semaphore_wait(c->single_flight, DISPATCH_TIME_NOW) == 0) {
            got_sf = true;
        } else if (c->sf_skip) {
            c->sf_skip--;
        } else {
            got_sf = dispatch_semaphore_wait(c->single_flight, dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_MSEC)) == 0;
            if (!got_sf) c->sf_skip = 120; // frames that keep the GPU this long gain nothing by waiting
        }
    }
    // Reuse the lowest-index idle instance buffer so steady-state 1-in-flight frames keep only 1 MTLBuffer alive
    // instead of rotating across all ZR_MTL_FRAMES slots, and grow with 1.25x headroom rounded to 256 instances (16 KiB).
    uint32_t bi = 0;
    for (;;) {
        uint32_t mask = atomic_load_explicit(&c->inst_busy, memory_order_acquire);
        bi = 0;
        while (bi < ZR_MTL_FRAMES && (mask & (1u << bi)) != 0u) bi++;
        if (bi >= ZR_MTL_FRAMES) {
            set_err(err, err_cap, @"no free instance buffer slot");
            if (got_sf) dispatch_semaphore_signal(c->single_flight);
            dispatch_semaphore_signal(c->slots);
            *rc = ZR_MTL_BUSY;
            return nil;
        }
        if (atomic_compare_exchange_weak_explicit(&c->inst_busy, &mask, mask | (1u << bi), memory_order_acq_rel, memory_order_acquire)) break;
    }
    c->slot_inst[slot] = bi;
    if (count > c->capacity[bi] || (!c->instances[bi] && (nbatches > 0 || c->effect_count > 0))) {
        uint32_t want = count < 128 ? 128 : count;
        uint32_t n = want + (want >> 2);
        if (n < want) n = want;
        n = (n + 255u) & ~255u;
        if (n < want) n = want;
        if (n > c->c->max_instances) n = c->c->max_instances;
        id<MTLBuffer> b = make_instances(c->c, n);
        if (!b) {
            atomic_fetch_and_explicit(&c->inst_busy, ~(1u << bi), memory_order_release);
            set_err(err, err_cap, @"cannot grow the instance buffer");
            if (got_sf) dispatch_semaphore_signal(c->single_flight);
            dispatch_semaphore_signal(c->slots);
            *rc = c->effect_count ? ZR_MTL_NO_MEMORY : ZR_MTL_RESOURCE;
            return nil;
        }
        c->instances[bi] = b; // this buffer is not in flight (we claimed its bit)
        c->capacity[bi] = n;
    }
    if (count) memcpy(c->instances[bi].contents, instances, (size_t)count * c->c->stride);
    profile_stage(&c->c->profile,P_ENCODE);
    if (c->effect_count) return encode_fx6a(c, slot, tex, tw, th, instances, count, batches, nbatches, images, nimages, clear, err, err_cap, rc);
    bool use_dmg = dmg && dmg->active && dmg->prev_tex;
    // When partial damage has many disjoint scissor rects over a large instance list, re-submitting the
    // whole batch per scissor rect multiplies TBDR tiler parameter-buffer footprint (e.g. 15 * 6442 quads).
    // Collapse the dirty rects into their bounding box (one disjoint superset) when projected submissions
    // exceed the threshold, or fall back to a full clear+draw if that union covers the whole target.
    uint32_t eff_ndirty = use_dmg ? dmg->ndirty : 0;
    const MTLScissorRect *eff_dirty = use_dmg ? dmg->dirty : NULL;
    MTLScissorRect merged_dirty;
    if (use_dmg && eff_ndirty > 2 && nbatches > 0 && (uint64_t)count * (uint64_t)eff_ndirty > 12288u) {
        NSUInteger ux0 = dmg->dirty[0].x;
        NSUInteger uy0 = dmg->dirty[0].y;
        NSUInteger ux1 = ux0 + dmg->dirty[0].width;
        NSUInteger uy1 = uy0 + dmg->dirty[0].height;
        for (uint32_t d = 1; d < eff_ndirty; d++) {
            NSUInteger rx0 = dmg->dirty[d].x;
            NSUInteger ry0 = dmg->dirty[d].y;
            NSUInteger rx1 = rx0 + dmg->dirty[d].width;
            NSUInteger ry1 = ry0 + dmg->dirty[d].height;
            if (rx0 < ux0) ux0 = rx0;
            if (ry0 < uy0) uy0 = ry0;
            if (rx1 > ux1) ux1 = rx1;
            if (ry1 > uy1) uy1 = ry1;
        }
        if (ux1 > tw) ux1 = tw;
        if (uy1 > th) uy1 = th;
        uint64_t apart = 0;
        for (uint32_t d = 0; d < eff_ndirty; d++) apart += (uint64_t)dmg->dirty[d].width * dmg->dirty[d].height;
        // A few that are far apart (a caret here, a spinner there) stay on their own: their box would be nearly the whole window.
        if (ux0 < ux1 && uy0 < uy1 && (eff_ndirty > 5 || (uint64_t)(ux1 - ux0) * (uy1 - uy0) <= apart * 2)) {
            if (!dmg->has_scroll && ux0 == 0 && uy0 == 0 && ux1 == tw && uy1 == th) {
                use_dmg = false;
                eff_ndirty = 0;
                eff_dirty = NULL;
            } else {
                merged_dirty = (MTLScissorRect){ ux0, uy0, ux1 - ux0, uy1 - uy0 };
                eff_dirty = &merged_dirty;
                eff_ndirty = 1;
            }
        }
    }
    MTLRenderPassDescriptor *rp = c->rp;
    if (!rp) {
        rp = [MTLRenderPassDescriptor new];
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        c->rp = rp;
    }
    rp.colorAttachments[0].texture = tex;
    rp.colorAttachments[0].loadAction = use_dmg ? MTLLoadActionLoad : MTLLoadActionClear;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(clear[0], clear[1], clear[2], clear[3]);
    ZrMtl *g = c->c;
    id<MTLCommandBuffer> cb = [g->queue commandBuffer];
    if (cb && c->gate) [cb encodeWaitForEvent:c->gate value:1];
    NSArray<ZrChange *> *changes = nil;
    NSArray *pictures = cb ? resolve_pictures(g, cb, batches, nbatches, images, nimages, NULL, 0, &changes) : nil;
    if (cb && use_dmg) {
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        if (!blit) {
            rollback(g, changes);
            rp.colorAttachments[0].texture = nil;
            set_err(err, err_cap, @"cannot create blit encoder");
            atomic_fetch_and_explicit(&c->inst_busy, ~(1u << bi), memory_order_release);
            if (got_sf) dispatch_semaphore_signal(c->single_flight);
            dispatch_semaphore_signal(c->slots);
            *rc = ZR_MTL_RESOURCE;
            return nil;
        }
        if (dmg->has_scroll) {
            uint32_t borders[4][4] = {
                { 0, 0, tw, dmg->ky0 },
                { 0, dmg->ky1, tw, th - dmg->ky1 },
                { 0, dmg->ky0, dmg->kx0, dmg->ky1 - dmg->ky0 },
                { dmg->kx1, dmg->ky0, tw - dmg->kx1, dmg->ky1 - dmg->ky0 },
            };
            for (int bi = 0; bi < 4; bi++) {
                uint32_t bx = borders[bi][0], by = borders[bi][1], bw = borders[bi][2], bh = borders[bi][3];
                if (!bw || !bh) continue;
                bool covered = false;
                for (uint32_t d = 0; d < eff_ndirty; d++) {
                    if (eff_dirty[d].x <= bx && eff_dirty[d].y <= by &&
                        eff_dirty[d].x + eff_dirty[d].width >= bx + bw &&
                        eff_dirty[d].y + eff_dirty[d].height >= by + bh) {
                        covered = true;
                        break;
                    }
                }
                if (!covered) dmg_blit_rect(blit, dmg->prev_tex, tex, bx, by, bw, bh, bx, by);
            }
            dmg_blit_rect(blit, dmg->prev_tex, tex, (uint32_t)((int32_t)dmg->kx0 - dmg->dx), (uint32_t)((int32_t)dmg->ky0 - dmg->dy),
                          dmg->kx1 - dmg->kx0, dmg->ky1 - dmg->ky0, dmg->kx0, dmg->ky0);
        } else if (eff_ndirty == 1) {
            uint32_t dx0 = (uint32_t)eff_dirty[0].x;
            uint32_t dy0 = (uint32_t)eff_dirty[0].y;
            uint32_t dx1 = dx0 + (uint32_t)eff_dirty[0].width;
            uint32_t dy1 = dy0 + (uint32_t)eff_dirty[0].height;
            if (dx1 > tw) dx1 = tw;
            if (dy1 > th) dy1 = th;
            dmg_blit_rect(blit, dmg->prev_tex, tex, 0, 0, tw, dy0, 0, 0);
            dmg_blit_rect(blit, dmg->prev_tex, tex, 0, dy1, tw, th - dy1, 0, dy1);
            dmg_blit_rect(blit, dmg->prev_tex, tex, 0, dy0, dx0, dy1 - dy0, 0, dy0);
            dmg_blit_rect(blit, dmg->prev_tex, tex, dx1, dy0, tw - dx1, dy1 - dy0, dx1, dy0);
        } else {
            dmg_blit_rect(blit, dmg->prev_tex, tex, 0, 0, tw, th, 0, 0);
        }
        [blit endEncoding];
    }
    bool need_render = !(use_dmg && eff_ndirty == 0);
    id<MTLRenderCommandEncoder> enc = nil;
    if (cb && need_render) {
#ifdef ZR_TEST_HOOKS
        if (changes.count && (atomic_load(&g->img_fault) & ZR_MTL_FAULT_RENDER_ENCODER)) atomic_fetch_and(&g->img_fault, ~(uint32_t)ZR_MTL_FAULT_RENDER_ENCODER);
        else
#endif
            enc = [cb renderCommandEncoderWithDescriptor:rp];
    }
    rp.colorAttachments[0].texture = nil;
    if (!cb || (need_render && !enc)) {
        rollback(g, changes); // the command buffer is dropped uncommitted: the levels the compute pass was to fill stay empty
        set_err(err, err_cap, @"cannot create a command buffer or render encoder");
        atomic_fetch_and_explicit(&c->inst_busy, ~(1u << bi), memory_order_release);
        if (got_sf) dispatch_semaphore_signal(c->single_flight);
        dispatch_semaphore_signal(c->slots);
        *rc = ZR_MTL_RESOURCE;
        return nil;
    }
    uint64_t deferred = 0;
    if (enc) {
        const zr_mtl_inst *inst_rows = c->c->stride == sizeof(zr_mtl_inst) ? (const zr_mtl_inst *)instances : NULL;
        bool full_opaque_bg = false;
        if (use_dmg && nbatches > 0 && inst_rows && tex.pixelFormat == MTLPixelFormatBGRA8Unorm) {
            const zr_mtl_batch *b0 = &batches[0];
            if (b0->count > 0 && b0->first < count && b0->image == 0 &&
                (b0->pclass & (ZR_WORLD_FLAG | ZR_CLASS_REPLACE)) == 0 &&
                b0->x == 0 && b0->y == 0 && b0->w >= tw && b0->h >= th) {
                const zr_mtl_inst *i0 = &inst_rows[b0->first];
                if (i0->kind == 0.0f && i0->clip == 0 && i0->border == 0 && i0->extra == 0.0f &&
                    i0->color[3] == 1.0f &&
                    i0->radii[0] == 0.0f && i0->radii[1] == 0.0f && i0->radii[2] == 0.0f && i0->radii[3] == 0.0f &&
                    i0->rect[0] <= 0.0f && i0->rect[1] <= 0.0f &&
                    i0->rect[0] + i0->rect[2] >= (float)tw && i0->rect[1] + i0->rect[3] >= (float)th) {
                    full_opaque_bg = true;
                }
            }
        }
        if (use_dmg && !full_opaque_bg) {
            encode_dmg_clear_rects(enc, g, tw, th, clear, eff_dirty, eff_ndirty);
        }
        if (nbatches) {
            const float push[4] = {(float)tw, (float)th, 0, 0};
            id<MTLRenderPipelineState> bound = nil;
            [enc setVertexBuffer:c->instances[bi] offset:0 atIndex:0];
            [enc setVertexBytes:push length:sizeof push atIndex:1];
            [enc setFragmentBuffer:c->instances[bi] offset:0 atIndex:0];
            [enc setFragmentBytes:push length:sizeof push atIndex:1];
            // Slots 0 .. ZR_MAX_LEVELS - 1 hold a picture's levels (generated SPIRV-Cross MSL binding order), each a valid texture: the empty one while
            // no picture is bound; mask and color atlases follow at 14 and 15, imageSampler at sampler 0.
            // Specialized non-image pipelines (`kImage == false`, `ps_core`) never read slots 0..13 or imageSampler, so bind them lazily on first use.
            __unsafe_unretained id<MTLTexture> slots[ZR_MAX_LEVELS];
            bool image_slots_bound = false;
            [enc setFragmentTexture:g->atlas[0] atIndex:14]; // the command buffer retains both until it completes
            [enc setFragmentTexture:g->atlas[1] atIndex:15];
            uint32_t bound_image = 0, gs_draws = 0, gs_switches = 0;
            for (uint32_t b = 0; b < nbatches; b++) {
                const zr_mtl_batch *x = &batches[b];
                if (x->count == 0) continue;
                uint32_t run_first = x->first;
                uint32_t run_end = x->first + x->count;
                uint32_t sx0 = x->x;
                uint32_t sy0 = x->y;
                uint32_t sx1 = x->x + x->w;
                uint32_t sy1 = x->y + x->h;
                if (inst_rows && can_coalesce_proj(inst_rows, count, x)) {
                    while (b + 1 < nbatches) {
                        const zr_mtl_batch *nx = &batches[b + 1];
                        if (nx->count == 0 || nx->pclass != x->pclass || nx->first < run_end) break;
                        if (!can_coalesce_proj(inst_rows, count, nx)) break;
                        bool gap_ok = true;
                        for (uint32_t k = run_end; k < nx->first; k++) {
                            const float kd = inst_rows[k].kind;
                            if (!(kd > 3.5f && kd < 5.5f)) {
                                gap_ok = false;
                                break;
                            }
                        }
                        if (!gap_ok) break;
                        run_end = nx->first + nx->count;
                        if (nx->x < sx0) sx0 = nx->x;
                        if (nx->y < sy0) sy0 = nx->y;
                        if (nx->x + nx->w > sx1) sx1 = nx->x + nx->w;
                        if (nx->y + nx->h > sy1) sy1 = nx->y + nx->h;
                        b++;
                    }
                }
                bool any_dirty = !use_dmg;
                if (use_dmg) {
                    for (uint32_t d = 0; d < eff_ndirty; d++) {
                        uint32_t cx0 = sx0 > (uint32_t)eff_dirty[d].x ? sx0 : (uint32_t)eff_dirty[d].x;
                        uint32_t cy0 = sy0 > (uint32_t)eff_dirty[d].y ? sy0 : (uint32_t)eff_dirty[d].y;
                        uint32_t dx1 = (uint32_t)(eff_dirty[d].x + eff_dirty[d].width);
                        uint32_t dy1 = (uint32_t)(eff_dirty[d].y + eff_dirty[d].height);
                        uint32_t cx1 = sx1 < dx1 ? sx1 : dx1;
                        uint32_t cy1 = sy1 < dy1 ? sy1 : dy1;
                        if (cx0 < cx1 && cy0 < cy1) {
                            any_dirty = true;
                            break;
                        }
                    }
                }
                if (!any_dirty) continue;
                if (x->image != 0 && x->image != bound_image) {
                    id p = pictures[x->image - 1];
                    if (p == kDeferredPicture || [p isKindOfClass:NSNumber.class]) {
                        deferred++; // the frame's upload budget was spent: the batch is left undrawn, the picture comes in a later frame
                        continue;
                    }
                    if (p == NSNull.null) {
                        atomic_fetch_add(&g->img_failed, 1); // the device could not make its textures: the batch is left undrawn
                        continue;
                    }
                    ZrTexture *z = p;
                    // A level the batch asks for beyond the last valid level reads the last valid one.
                    for (uint32_t k = 0; k < ZR_MAX_LEVELS; k++) slots[k] = z->levels[k < z->valid ? k : z->valid - 1];
                    [enc setFragmentTextures:slots withRange:NSMakeRange(0, ZR_MAX_LEVELS)];
                    if (!image_slots_bound) {
                        [enc setFragmentSamplerState:g->fx6a_sampler atIndex:0];
                        image_slots_bound = true;
                    }
                    bound_image = x->image;
                }
                // A float16 opaque core still blends: rasterizer half-ULP seams
                // survive a plain write. Keep ALL classes on the wide general pipe, except ZR_CLASS_REPLACE which uses dual-source `ps_replace`.
                id<MTLRenderPipelineState> want = tex.pixelFormat == MTLPixelFormatRGBA16Float
                    ? ((x->pclass & ZR_CLASS_REPLACE) ? (g->wide_replace ? g->wide_replace : build_replace_pipeline(g, MTLPixelFormatRGBA16Float)) : g->wide_pipeline)
                    : pipeline_for(g, x->pclass, c->bound == nil || atomic_load_explicit(&c->committed, memory_order_relaxed) > 0);
                if (!want) {
                    [enc endEncoding];
                    rollback(g, changes);
                    set_err(err, err_cap, @"render pipeline state is nil");
                    atomic_fetch_and_explicit(&c->inst_busy, ~(1u << bi), memory_order_release);
                    if (got_sf) dispatch_semaphore_signal(c->single_flight);
                    dispatch_semaphore_signal(c->slots);
                    *rc = ZR_MTL_RESOURCE;
                    return nil;
                }
                if (!image_slots_bound && (want == g->pipeline || want == g->wide_pipeline || (x->pclass & (128u | ZR_CLASS_REPLACE)) != 0)) {
                    for (int k = 0; k < ZR_MAX_LEVELS; k++) slots[k] = g->image_empty;
                    [enc setFragmentTextures:slots withRange:NSMakeRange(0, ZR_MAX_LEVELS)];
                    [enc setFragmentSamplerState:g->fx6a_sampler atIndex:0];
                    image_slots_bound = true;
                }
                if (want != bound) {
                    [enc setRenderPipelineState:want];
                    bound = want;
                    gs_switches++;
                }
                if (!use_dmg) {
                    MTLScissorRect sr = {sx0, sy0, sx1 - sx0, sy1 - sy0};
                    [enc setScissorRect:sr];
                    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:(run_end - run_first) baseInstance:run_first];
                    gs_draws++;
                } else {
                    for (uint32_t d = 0; d < eff_ndirty; d++) {
                        uint32_t cx0 = sx0 > (uint32_t)eff_dirty[d].x ? sx0 : (uint32_t)eff_dirty[d].x;
                        uint32_t cy0 = sy0 > (uint32_t)eff_dirty[d].y ? sy0 : (uint32_t)eff_dirty[d].y;
                        uint32_t dx1 = (uint32_t)(eff_dirty[d].x + eff_dirty[d].width);
                        uint32_t dy1 = (uint32_t)(eff_dirty[d].y + eff_dirty[d].height);
                        uint32_t cx1 = sx1 < dx1 ? sx1 : dx1;
                        uint32_t cy1 = sy1 < dy1 ? sy1 : dy1;
                        if (cx0 >= cx1 || cy0 >= cy1) continue;
                        MTLScissorRect sr = {cx0, cy0, cx1 - cx0, cy1 - cy0};
                        [enc setScissorRect:sr];
                        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:(run_end - run_first) baseInstance:run_first];
                        gs_draws++;
                    }
                }
            }
            if (g->gpu_stats) gpu_stats_record_encode(g, tw, th, inst_rows, count, batches, nbatches, gs_draws, gs_switches);
        }
        [enc endEncoding];
    } else if (g->gpu_stats && nbatches) {
        const zr_mtl_inst *inst_rows = c->c->stride == sizeof(zr_mtl_inst) ? (const zr_mtl_inst *)instances : NULL;
        gpu_stats_record_encode(g, tw, th, inst_rows, count, batches, nbatches, 0, 0);
    }
    atomic_store(&g->img_last_deferred, deferred);
    if (deferred) atomic_fetch_add(&g->img_deferred, deferred);
    // The levels this frame's compute pass fills exist only if the command buffer completes: when it fails, the pictures are dropped (on the
    // render thread, at its next frame) and made again from their pixels.
    NSArray<NSNumber *> *filled = copy_change_keys(changes);
    bool inject = false;
    if (filled) {
#ifdef ZR_TEST_HOOKS
        if (atomic_load(&g->img_fault) & ZR_MTL_FAULT_COMPLETION) {
            atomic_fetch_and(&g->img_fault, ~(uint32_t)ZR_MTL_FAULT_COMPLETION);
            inject = true;
        }
#endif
    }
    bool cmd_fault = false;
#ifdef ZR_TEST_HOOKS
    if (atomic_load(&g->img_fault) & ZR_MTL_FAULT_COMMAND_BUFFER) {
        atomic_fetch_and(&g->img_fault, ~(uint32_t)ZR_MTL_FAULT_COMMAND_BUFFER);
        cmd_fault = true;
    }
#endif
    c->last_slot = slot; // from here the frame is committed by the caller on every path
    c->next_slot = (slot + 1) % ZR_MTL_FRAMES;
    fx6a_idle_frame(c); // a frame without effects: after a ring of them the window lets go of its FX6a scratch
    PROFILE(zr_profile_sink profile=c->profile;
    if (profile.retain) profile.retain(profile.ctx);)
    dispatch_group_t group = g->cb_group;
    dispatch_group_enter(group);
    const bool has_pdone = pdone != NULL;
    const uint32_t pd_cseq = has_pdone ? pdone->cseq : 0;
    const bool pd_async = has_pdone && pdone->is_async;
    const bool pd_count_pres = has_pdone && pdone->count_presented;
    const bool was_dmg = use_dmg;
    const double pd_gs_t = has_pdone ? pdone->gs_commit_t : 0.0;
    ZrMtl *pd_gs_mtl = (has_pdone && g->gpu_stats) ? g : nil;
    _Atomic uint32_t *pd_pa = has_pdone ? pdone->plane_a : NULL;
    _Atomic uint32_t *pd_pb = has_pdone ? pdone->plane_b : NULL;
    id pd_ha = has_pdone ? pdone->hold_a : nil;
    id pd_hb = has_pdone ? pdone->hold_b : nil;
    if (has_pdone) {
        if (pd_async) atomic_fetch_add_explicit(&g->async_inflight, 1, memory_order_release);
        if (pd_pa) atomic_fetch_add_explicit(pd_pa, 1, memory_order_release);
        if (pd_pb) atomic_fetch_add_explicit(pd_pb, 1, memory_order_release);
        if (pdone_used) *pdone_used = true;
    }
    [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
        // Every failed command buffer counts, with or without picture uploads (the window reads it as a failed frame).
        if (cmd_fault || done.status == MTLCommandBufferStatusError) atomic_fetch_add(&c->gpu_errors, 1);
        if (filled && (inject || done.status == MTLCommandBufferStatusError)) {
            [g->drop_lock lock];
            [g->drop_keys addObjectsFromArray:filled];
            atomic_store_explicit(&g->has_pic_work, 1u, memory_order_release);
            [g->drop_lock unlock];
            atomic_fetch_add(&g->img_frame_failures, 1);
        }
        profile_completed(profile,done);
        double end = done.GPUEndTime;
        double start = done.GPUStartTime;
        if (end > start) {
            uint64_t gns = (uint64_t)((end - start) * 1e9);
            atomic_store(&c->last_gpu_ns, gns);
            if (!was_dmg && gns > 0 && pd_cseq >= 2u) {
                uint64_t prev = atomic_load_explicit(&c->full_gpu_ema_ns, memory_order_relaxed);
                uint64_t next = prev ? ((prev * 3ULL + gns) / 4ULL) : gns;
                atomic_store_explicit(&c->full_gpu_ema_ns, next, memory_order_relaxed);
            }
        }
        if (has_pdone) {
            if (isfinite(end) && end > 0 && end < (double)UINT64_MAX / 1e9) {
                uint32_t idx = atomic_fetch_add(&c->gpu_ended, 1);
                uint32_t mslot = idx % ZR_METRIC_RING;
                atomic_store(&c->gpu_metric[mslot].ts, (uint64_t)(end * 1e9));
                atomic_store(&c->gpu_metric[mslot].gpu_ns, end > start ? (uint64_t)((end - start) * 1e9) : 0);
                atomic_store(&c->gpu_metric[mslot].seq, pd_cseq);
                atomic_store(&c->gpu_metric[mslot].gidx, idx);
                if (pd_gs_mtl) gpu_stats_record_done(pd_gs_mtl, pd_gs_t, start, end);
            }
            if (pd_count_pres) atomic_fetch_add(&c->presented, 1);
            if (pd_pa) atomic_fetch_sub_explicit(pd_pa, 1, memory_order_release);
            if (pd_pb) atomic_fetch_sub_explicit(pd_pb, 1, memory_order_release);
            (void)pd_ha;
            (void)pd_hb;
            if (pd_async) atomic_fetch_sub_explicit(&g->async_inflight, 1, memory_order_release);
        }
        atomic_fetch_add(&c->completed, 1);
        if (atomic_load_explicit(&c->has_completion_sink, memory_order_acquire) != 0) {
            @synchronized(c) {
                if (c->completed_sink) atomic_fetch_add_explicit((_Atomic uint32_t *)c->completed_sink, 1, memory_order_release);
                if (c->notify) c->notify(c->notify_user);
            }
        }
        atomic_fetch_and_explicit(&c->inst_busy, ~(1u << bi), memory_order_release);
        if (got_sf) dispatch_semaphore_signal(c->single_flight);
        dispatch_semaphore_signal(c->slots);
        dispatch_group_leave(group);
    }];
    *rc = ZR_MTL_OK;
    return cb;
}

#ifdef ZR_PROFILE
static id<MTLCommandBuffer> encode(ZrSurface *c, uint32_t slot, id<MTLTexture> tex, uint32_t tw, uint32_t th, const void *instances,
    uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches, const zr_mtl_image *images, uint32_t nimages, const float clear[4],
    const ZrDamagePlan *dmg, const ZrPresentDone *pdone, bool *pdone_used, char *err, size_t err_cap, int *rc) {
    c->c->profile=(ZrProfileWork){ .sink=c->profile, .stage=P_ENCODE, .start=profile_start(c->profile) };
    id<MTLCommandBuffer> cb=encode_inner(c,slot,tex,tw,th,instances,count,batches,nbatches,images,nimages,clear,dmg,pdone,pdone_used,err,err_cap,rc);
    profile_end(c->profile,c->c->profile.stage,cb?0:(*rc==ZR_MTL_BUSY?4:3),c->c->profile.start);
    c->c->profile=(ZrProfileWork){0};
    return cb;
}
#else
#define encode encode_inner
#endif /* ZR_PROFILE */

static int grow_max_instances(ZrMtl *g, uint32_t count) {
    if (count <= g->max_instances) return 1;
    if ((uint64_t)count * g->stride > (1u << 30)) return 0;
    uint32_t next = g->max_instances ? g->max_instances : 128;
    while (next < count) {
        if (next > UINT32_MAX / 2) { next = count; break; }
        next *= 2;
    }
    uint32_t cap_max = (uint32_t)((1u << 30) / g->stride);
    if (next > cap_max) next = cap_max;
    g->max_instances = next;
    return count <= g->max_instances;
}

// The offscreen frame of a surface; `wait` false returns after commit (the caller waits with zr_mtl_surface_wait_idle).
static int render_target(zr_mtl_surface *surface, const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                         const zr_mtl_image *images, uint32_t nimages, const float clear[4], bool wait, uint64_t *encode_ns,
                         uint64_t *gpu_ns, char *err, size_t err_cap) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !clear || (count && !instances) || !grow_max_instances(c->c, count) || (nbatches && !batches) || (nimages && !images) ||
        !batches_ok(batches, nbatches, count, c->w + 2*c->effect_pad, c->h + 2*c->effect_pad, nimages)) {
        set_err(err, err_cap, @"invalid render arguments, too many instances or a batch outside the target");
        return ZR_MTL_INVALID;
    }
    @autoreleasepool {
        if (!c->target) {
            c->target = make_target(c->c, c->w, c->h);
            if (!c->target) {
                set_err(err, err_cap, @"cannot create the target texture");
                return ZR_MTL_RESOURCE;
            }
        }
        uint64_t t0 = now_ns();
        profile_emit(c->profile,0,P_PRESENT,0,2,0,0); // offscreen has no presentation
        profile_emit(c->profile,0,P_DRAWABLE,0,2,0,0);
        uint32_t slot = 0;
        int rc;
        id<MTLCommandBuffer> cb = nil;
        // An FX6a frame the context budget puts off while other frames hold it in flight (`fx6a_reclaim`) is encoded again once one of them completed:
        // this path blocks by design. Bounded: a frame held by a test gate never completes on its own, and 2 s pass at most.
        uint64_t deadline = now_ns() + 2 * (uint64_t)NSEC_PER_SEC;
        for (;;) {
            PROFILE(uint64_t slot_start=profile_start(c->profile);)
            acquire(c, -1, &slot); // blocking by design: this is the offscreen/test path
            profile_end(c->profile,P_SLOT,0,slot_start);
            [c->c->fx6a_done lock];
            uint32_t before = c->c->fx6a_inflight;
            [c->c->fx6a_done unlock];
            cb = encode(c, slot, c->target, c->w, c->h, instances, count, batches, nbatches, images, nimages, clear, NULL, NULL, NULL, err, err_cap, &rc);
            if (cb || rc != ZR_MTL_BUSY || c->scratch_limit != 3) break;
            // One of the frames in flight before this attempt completed: its slot can be let go now. None (only held frames hold the budget): put off.
            [c->c->fx6a_done lock];
            while (c->c->fx6a_inflight >= before && before > 0 && now_ns() < deadline)
                (void)[c->c->fx6a_done waitUntilDate:[NSDate dateWithTimeIntervalSinceNow:(double)(deadline - now_ns()) / 1e9]];
            bool progress = c->c->fx6a_inflight < before;
            [c->c->fx6a_done unlock];
            if (!progress) break;
        }
        if (!cb) return rc;
        if (!wait) {
            ZrMtl *ag = c->c;
            atomic_fetch_add_explicit(&ag->async_inflight, 1, memory_order_release);
            dispatch_group_t agroup = ag->cb_group;
            dispatch_group_enter(agroup);
            [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
                (void)done;
                atomic_fetch_sub_explicit(&ag->async_inflight, 1, memory_order_release);
                dispatch_group_leave(agroup);
            }];
        }
        profile_commit(c,cb);
        if (encode_ns) *encode_ns = now_ns() - t0;
        if (!wait) {
            profile_emit(c->profile,0,P_WAIT,0,1,0,0);
            return ZR_MTL_OK;
        }
        profile_wait(c,cb);
        if (cb.status != MTLCommandBufferStatusCompleted) {
            set_err(err, err_cap, cb.error ? cb.error.localizedDescription : @"command buffer did not complete");
            return ZR_MTL_FRAME;
        }
        if (gpu_ns) *gpu_ns = (uint64_t)((cb.GPUEndTime - cb.GPUStartTime) * 1e9);
        return ZR_MTL_OK;
    }
}

static int convert_bgra_to_rgba(const uint8_t *src, uint8_t *dst, size_t nbytes, int straight) {
    if (!straight) {
        size_t i = 0;
        uint32_t ok = 1u;
#if defined(__aarch64__)
        uint8x16_t min_a = vdupq_n_u8(255u);
        for (; i + 64 <= nbytes; i += 64) {
            uint8x16x4_t px = vld4q_u8(src + i);
            min_a = vminq_u8(min_a, px.val[3]);
            uint8x16_t b = px.val[0];
            px.val[0] = px.val[2];
            px.val[2] = b;
            vst4q_u8(dst + i, px);
        }
        ok = (vminvq_u8(min_a) == 255u) ? 1u : 0u;
#endif
        for (; i + 4 <= nbytes; i += 4) {
            uint8_t b = src[i];
            uint8_t g = src[i + 1];
            uint8_t r = src[i + 2];
            uint8_t a = src[i + 3];
            ok &= (a == 255u) ? 1u : 0u;
            dst[i] = r;
            dst[i + 1] = g;
            dst[i + 2] = b;
            dst[i + 3] = a;
        }
        return ok ? ZR_MTL_OK : ZR_MTL_ERR_NOT_OPAQUE;
    }
    size_t i = 0;
#if defined(__aarch64__)
    for (; i + 64 <= nbytes; i += 64) {
        uint8x16x4_t px = vld4q_u8(src + i);
        if (vminvq_u8(px.val[3]) == 255u) {
            uint8x16_t b = px.val[0];
            px.val[0] = px.val[2];
            px.val[2] = b;
            vst4q_u8(dst + i, px);
        } else {
            for (size_t j = 0; j < 64; j += 4) {
                uint8_t b = src[i + j];
                uint8_t g = src[i + j + 1];
                uint8_t r = src[i + j + 2];
                uint32_t a = src[i + j + 3];
                if (a == 255u) {
                    dst[i + j] = r;
                    dst[i + j + 1] = g;
                    dst[i + j + 2] = b;
                    dst[i + j + 3] = 255u;
                } else if (a == 0u) {
                    dst[i + j] = 0u;
                    dst[i + j + 1] = 0u;
                    dst[i + j + 2] = 0u;
                    dst[i + j + 3] = 0u;
                } else {
                    uint32_t half = a / 2u;
                    uint32_t nr = ((uint32_t)r * 255u + half) / a;
                    uint32_t ng = ((uint32_t)g * 255u + half) / a;
                    uint32_t nb = ((uint32_t)b * 255u + half) / a;
                    dst[i + j] = (uint8_t)(nr > 255u ? 255u : nr);
                    dst[i + j + 1] = (uint8_t)(ng > 255u ? 255u : ng);
                    dst[i + j + 2] = (uint8_t)(nb > 255u ? 255u : nb);
                    dst[i + j + 3] = (uint8_t)a;
                }
            }
        }
    }
#endif
    for (; i + 4 <= nbytes; i += 4) {
        uint8_t b = src[i];
        uint8_t g = src[i + 1];
        uint8_t r = src[i + 2];
        uint32_t a = src[i + 3];
        if (a == 255u) {
            dst[i] = r;
            dst[i + 1] = g;
            dst[i + 2] = b;
            dst[i + 3] = 255u;
        } else if (a == 0u) {
            dst[i] = 0u;
            dst[i + 1] = 0u;
            dst[i + 2] = 0u;
            dst[i + 3] = 0u;
        } else {
            uint32_t half = a / 2u;
            uint32_t nr = ((uint32_t)r * 255u + half) / a;
            uint32_t ng = ((uint32_t)g * 255u + half) / a;
            uint32_t nb = ((uint32_t)b * 255u + half) / a;
            dst[i] = (uint8_t)(nr > 255u ? 255u : nr);
            dst[i + 1] = (uint8_t)(ng > 255u ? 255u : ng);
            dst[i + 2] = (uint8_t)(nb > 255u ? 255u : nb);
            dst[i + 3] = (uint8_t)a;
        }
    }
    return ZR_MTL_OK;
}

static bool encode_readback_blit(ZrSurface *c, id<MTLCommandBuffer> cb, id<MTLTexture> tex, uint32_t tw, uint32_t th) {
    size_t need = (size_t)tw * (size_t)th * 4u;
    if (!c->readback || c->readback.length < need) {
        c->readback = [c->c->device newBufferWithLength:need options:MTLResourceStorageModeShared];
    }
    if (!c->readback) return false;
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    if (!blit) return false;
    [blit copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(tw, th, 1)
                 toBuffer:c->readback destinationOffset:0 destinationBytesPerRow:(NSUInteger)tw * 4u destinationBytesPerImage:need];
    [blit endEncoding];
    return true;
}

int zr_mtl_render_readback_rgba(zr_mtl_surface *surface, const void *instances, uint32_t count,
                                const zr_mtl_batch *batches, uint32_t nbatches,
                                const zr_mtl_image *images, uint32_t nimages,
                                const float clear[4], int straight,
                                uint8_t *out_rgba, size_t out_len,
                                uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !clear || !out_rgba || out_len != (size_t)c->w * c->h * 4u ||
        (count && !instances) || !grow_max_instances(c->c, count) || (nbatches && !batches) || (nimages && !images) ||
        !batches_ok(batches, nbatches, count, c->w + 2 * c->effect_pad, c->h + 2 * c->effect_pad, nimages)) {
        set_err(err, err_cap, @"invalid render/readback arguments, too many instances or a batch outside the target");
        return ZR_MTL_INVALID;
    }
    @autoreleasepool {
        if (!c->target) {
            c->target = make_target(c->c, c->w, c->h);
            if (!c->target) {
                set_err(err, err_cap, @"cannot create the target texture");
                return ZR_MTL_RESOURCE;
            }
        }
        uint64_t t0 = now_ns();
        profile_emit(c->profile, 0, P_PRESENT, 0, 2, 0, 0);
        profile_emit(c->profile, 0, P_DRAWABLE, 0, 2, 0, 0);
        uint32_t slot = 0;
        int rc;
        id<MTLCommandBuffer> cb = nil;
        uint64_t deadline = now_ns() + 2 * (uint64_t)NSEC_PER_SEC;
        for (;;) {
            PROFILE(uint64_t slot_start = profile_start(c->profile);)
            acquire(c, -1, &slot);
            profile_end(c->profile, P_SLOT, 0, slot_start);
            [c->c->fx6a_done lock];
            uint32_t before = c->c->fx6a_inflight;
            [c->c->fx6a_done unlock];
            cb = encode(c, slot, c->target, c->w, c->h, instances, count, batches, nbatches, images, nimages, clear, NULL, NULL, NULL, err, err_cap, &rc);
            if (cb || rc != ZR_MTL_BUSY || c->scratch_limit != 3) break;
            [c->c->fx6a_done lock];
            while (c->c->fx6a_inflight >= before && before > 0 && now_ns() < deadline)
                (void)[c->c->fx6a_done waitUntilDate:[NSDate dateWithTimeIntervalSinceNow:(double)(deadline - now_ns()) / 1e9]];
            bool progress = c->c->fx6a_inflight < before;
            [c->c->fx6a_done unlock];
            if (!progress) break;
        }
        if (!cb) return rc;
        if (!encode_readback_blit(c, cb, c->target, c->w, c->h)) {
            [cb commit];
            profile_wait(c, cb);
            set_err(err, err_cap, @"cannot create readback buffer or blit encoder");
            return ZR_MTL_RESOURCE;
        }
        profile_commit(c, cb);
        if (encode_ns) *encode_ns = now_ns() - t0;
        profile_wait(c, cb);
        if (cb.status != MTLCommandBufferStatusCompleted) {
            set_err(err, err_cap, cb.error ? cb.error.localizedDescription : @"command buffer did not complete");
            return ZR_MTL_FRAME;
        }
        if (gpu_ns) *gpu_ns = (uint64_t)((cb.GPUEndTime - cb.GPUStartTime) * 1e9);
        const uint8_t *src = (const uint8_t *)c->readback.contents;
        return convert_bgra_to_rgba(src, out_rgba, out_len, straight);
    }
}

int zr_mtl_render(zr_mtl_surface *surface, const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                  const zr_mtl_image *images, uint32_t nimages, const float clear[4], uint64_t *encode_ns, uint64_t *gpu_ns, char *err,
                  size_t err_cap) {
    return render_target(surface, instances, count, batches, nbatches, images, nimages, clear, true, encode_ns, gpu_ns, err, err_cap);
}

int zr_mtl_render_async(zr_mtl_surface *surface, const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                        const zr_mtl_image *images, uint32_t nimages, const float clear[4], char *err, size_t err_cap) {
    return render_target(surface, instances, count, batches, nbatches, images, nimages, clear, false, NULL, NULL, err, err_cap);
}

// The pre-commit hook of a frame being presented (owner thread): ZR_MTL_COMMIT_BEFORE, then COMMITTED or ABORTED, with the drawable's size.
static void call_pre_commit(ZrSurface *c, uint32_t cseq, uint32_t phase, uint32_t w, uint32_t h) {
    if (c->pre_commit) c->pre_commit(c->pre_commit_user, cseq, phase, w, h);
}

// Whether this frame's commit fails after BEFORE (zr_mtl_test_fail_commit; never outside a test-hooks build). Taken once per frame, before its
// presented handler would be added: a frame that will not be presented gets no handler, its report is `aborted_commit`'s.
static bool take_commit_fault(ZrSurface *c) {
#ifdef ZR_TEST_HOOKS
    bool f = c->fail_commit;
    c->fail_commit = false;
    return f;
#else
    (void)c;
    return false;
#endif
}

// A frame whose commit failed after the BEFORE call: the hook takes back what it set (ABORTED), and the frame, counted committed, is reported not
// presented so its window does not wait for a presentation that will not come.
static int aborted_commit(ZrSurface *c, uint32_t cseq, uint32_t w, uint32_t h, char *err, size_t err_cap) {
    call_pre_commit(c, cseq, ZR_MTL_COMMIT_ABORTED, w, h);
    surface_presented(c, cseq, 0, ZR_MTL_TIMING_EXACT);
    set_err(err, err_cap, @"the frame's commit to the window system failed");
    return ZR_MTL_FRAME;
}

#include "metal_composition.inc"

enum { ZR_MTL_PRESENT_IOSURFACE = 3u };

int zr_mtl_present(zr_mtl_surface *surface, const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                   const zr_mtl_image *images, uint32_t nimages, const float clear[4], uint32_t want_w, uint32_t want_h, uint32_t mode,
                   uint8_t *capture, size_t capture_cap, uint32_t *cw, uint32_t *ch, uint64_t *encode_ns, char *err, size_t err_cap) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !c->bound || !clear || (count && !instances) || !grow_max_instances(c->c, count) || (nbatches && !batches) || (nimages && !images) ||
        mode > ZR_MTL_PRESENT_IOSURFACE || (mode == ZR_MTL_PRESENT_CAPTURE && !capture) ||
        (mode == ZR_MTL_PRESENT_IOSURFACE && (!capture || capture_cap < 8)) || want_w == 0 || want_h == 0 || want_w > 16384 ||
        want_h > 16384) {
        set_err(err, err_cap, @"invalid render arguments, too many instances, or no layer bound");
        return ZR_MTL_INVALID;
    }
    @autoreleasepool {
        if (atomic_load_explicit(&c->c->device_lost, memory_order_acquire)) {
            stop_composition(c);
            set_err(err, err_cap, @"Metal device was removed");
            return ZR_MTL_NO_DEVICE;
        }
        uint64_t t0 = now_ns();
        atomic_store(&c->last_readback_ns, 0);
        CAMetalLayer *ml = c->bound;
        if (mode == ZR_MTL_PRESENT_IOSURFACE) {
#if TARGET_OS_IPHONE
            const char *env = getenv("ZROWUI_IOS_IDLE_PARK");
            if (env && strcmp(env, "0") == 0) return ZR_MTL_INVALID;
            if (ml.pixelFormat != MTLPixelFormatBGRA8Unorm) return ZR_MTL_INVALID;
            size_t bpr = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, (size_t)want_w * 4);
            if (bpr * (size_t)want_h > (32u << 20)) return ZR_MTL_INVALID;
            if (!batches_ok(batches, nbatches, count, want_w + 2 * c->effect_pad, want_h + 2 * c->effect_pad, nimages)) return ZR_MTL_INVALID;
            uint32_t slot = 0;
            if (acquire(c, 50 * (int64_t)NSEC_PER_MSEC, &slot) != ZR_MTL_OK) return ZR_MTL_BUSY;
            NSDictionary *props = @{
                (__bridge NSString *)kIOSurfaceWidth: @(want_w),
                (__bridge NSString *)kIOSurfaceHeight: @(want_h),
                (__bridge NSString *)kIOSurfaceBytesPerElement: @4,
                (__bridge NSString *)kIOSurfaceBytesPerRow: @(bpr),
                (__bridge NSString *)kIOSurfacePixelFormat: @((uint32_t)'BGRA'),
            };
            IOSurfaceRef surf = IOSurfaceCreate((__bridge CFDictionaryRef)props);
            if (!surf) { dispatch_semaphore_signal(c->slots); return ZR_MTL_FRAME; }
            CFStringRef srgb = kCGColorSpaceSRGB;
            IOSurfaceSetValue(surf, kIOSurfaceColorSpace, srgb);
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:want_w height:want_h mipmapped:NO];
            td.storageMode = MTLStorageModeShared;
            td.usage = MTLTextureUsageRenderTarget;
            id<MTLTexture> tex = [c->c->device newTextureWithDescriptor:td iosurface:surf plane:0];
            if (!tex) { CFRelease(surf); dispatch_semaphore_signal(c->slots); return ZR_MTL_FRAME; }
            bool pdone_used = false;
            int rc = 0;
            id<MTLCommandBuffer> cb = encode(c, slot, tex, want_w, want_h, instances, count, batches, nbatches, images, nimages, clear, NULL, NULL, &pdone_used, err, err_cap, &rc);
            if (!cb) { CFRelease(surf); return rc; }
            atomic_fetch_add(&c->committed, 1);
            [cb commit];
            [cb waitUntilCompleted];
            if (cb.status != MTLCommandBufferStatusCompleted) { CFRelease(surf); return ZR_MTL_FRAME; }
            uint64_t raw = (uint64_t)(uintptr_t)surf;
            memcpy(capture, &raw, 8);
            if (cw) *cw = want_w;
            if (ch) *ch = want_h;
            if (encode_ns) *encode_ns = now_ns() - t0;
            return ZR_MTL_OK;
#else
            return ZR_MTL_INVALID;
#endif
        }
        // The window shim owns the drawable size (it sets it on resize, and the window reads it back as its size): a frame laid out for another size
        // is not drawn into it. Busy: the window draws again at its next tick, at the size it then reads.
        if (ml.drawableSize.width != want_w || ml.drawableSize.height != want_h) {
            set_err(err, err_cap, @"the layer's drawable size is not the wanted size");
            return ZR_MTL_BUSY;
        }
        if (mode == ZR_MTL_PRESENT_CAPTURE && ml.pixelFormat != MTLPixelFormatBGRA8Unorm) {
            set_err(err, err_cap, @"RGBA8 capture requires a fresh sRGB fallback frame");
            return ZR_MTL_INVALID;
        }
        uint32_t slot = 0;
        // A steady-state frame never waits for the GPU: no free slot means the previous frames are still in flight.
        PROFILE(uint64_t slot_start=profile_start(c->profile);)
        if (acquire(c, mode == ZR_MTL_PRESENT_ASYNC ? 0 : 50 * (int64_t)NSEC_PER_MSEC, &slot) != ZR_MTL_OK) {
            profile_end(c->profile,P_SLOT,4,slot_start);
            set_err(err, err_cap, @"all frame slots are in flight");
            return ZR_MTL_BUSY;
        }
        // The compositor can still own every drawable even at one frame per display tick.
        profile_end(c->profile,P_SLOT,0,slot_start);
        if (c->effect_count && ml.pixelFormat == MTLPixelFormatRGBA16Float) {
            // FX6a scratch/copy pipelines target BGRA8Unorm: fall back cleanly to SDR while effects are active.
            (void)zr_mtl_surface_wide(surface, 0);
        }
        // A skipped transaction is evidence that this display needs FIFO pacing.
        // Only the owner mutates the layer. Do not switch back mid-stream: that
        // would discard frames already queued. The window rearms on resume.
        if (mode == ZR_MTL_PRESENT_ASYNC && ml.presentsWithTransaction) {
            uint64_t folded = atomic_exchange(&c->folded_at_ns, 0);
            if (folded && t0 - folded < 100 * NSEC_PER_MSEC) ml.presentsWithTransaction = NO;
        }
        if (mode == ZR_MTL_PRESENT_TRANSACTION && !ml.presentsWithTransaction) {
            ml.presentsWithTransaction = YES;
        }
        if (c->composition && mode == ZR_MTL_PRESENT_ASYNC && !ml.presentsWithTransaction) ml.presentsWithTransaction = YES;
        const bool window_frame = mode == ZR_MTL_PRESENT_ASYNC && ml.presentsWithTransaction;
        PROFILE(uint64_t drawable_start=profile_start(c->profile);)
        uint64_t wait_start = now_ns();
        ZrPlane *plane = nil;
        if (mode == ZR_MTL_PRESENT_ASYNC && !c->drawables_only && !c->gate && !c->pre_commit && can_compose(ml, want_w, want_h)) {
#ifdef ZR_TEST_HOOKS
            if (!c->fail_commit)
#endif
            if (translate_plane(c, instances, count, batches, nbatches, nimages, clear, want_w, want_h)) {
                c->composition->pace.last_ns = now_ns();
                dispatch_semaphore_signal(c->slots);
                atomic_store(&c->last_drawable_ns, 0);
                atomic_store(&c->c->img_last_deferred, 0);
                if (cw) *cw = want_w;
                if (ch) *ch = want_h;
                if (encode_ns) *encode_ns = now_ns() - t0;
                return ZR_MTL_OK;
            }
            bool busy = false;
            plane = next_plane(c, want_w, want_h, &busy);
            if (busy) {
                profile_end(c->profile,P_DRAWABLE,4,drawable_start);
                dispatch_semaphore_signal(c->slots);
                set_err(err, err_cap, @"all composition planes are in use");
                return ZR_MTL_BUSY;
            }
        }
        id<CAMetalDrawable> drawable = plane ? nil : [ml nextDrawable];
        uint64_t acquired = now_ns();
        atomic_store(&c->last_drawable_ns, acquired - wait_start);
        profile_end(c->profile,P_DRAWABLE,(plane || drawable)?0:4,drawable_start);
        if (!plane && !drawable) {
            stop_composition(c);
            dispatch_semaphore_signal(c->slots);
            set_err(err, err_cap, @"no drawable available");
            return ZR_MTL_BUSY;
        }
        id<MTLTexture> tex = plane ? plane->texture : drawable.texture;
        uint32_t tw = (uint32_t)tex.width, th = (uint32_t)tex.height;
        if (cw) *cw = tw;
        if (ch) *ch = th;
        size_t need = (size_t)tw * th * 4;
        if (!batches_ok(batches, nbatches, count, tw + 2*c->effect_pad, th + 2*c->effect_pad, nimages) || (mode == ZR_MTL_PRESENT_CAPTURE && (capture_cap < need || ml.framebufferOnly))) {
            dispatch_semaphore_signal(c->slots);
            set_err(err, err_cap, @"a batch lies outside the drawable, or the capture buffer is too small or the layer is framebuffer only");
            return ZR_MTL_INVALID;
        }
        int rc;
        ZrDamagePlan dmg = {0};
        ZrPlane *dmg_src = nil;
        if (plane && !c->effect_count && !nimages && mode == ZR_MTL_PRESENT_ASYNC) {
            damage_plan(c, plane, instances, count, batches, nbatches, nimages, clear, tw, th, &dmg, &dmg_src);
        }
        PROFILE(ZrProfileLease *lease=profile_lease(c->profile);)
        // This frame's commit sequence: `committed` counts the frames committed before it (the increment follows the handler).
        uint32_t cseq = atomic_load(&c->committed);
        const bool fail_commit = take_commit_fault(c);
        // A frame spent mostly waiting for a drawable was already backpressured.
        // Folding it can drain the backlog; switching to FIFO would refill it.
        const bool watch_fold = window_frame && acquired - wait_start <= now_ns() - acquired;
        const bool need_present_handler = watch_fold
            || atomic_load_explicit(&c->has_present_observer, memory_order_acquire) != 0
            || atomic_load_explicit(&c->first_present_ns, memory_order_acquire) == 0
#ifdef ZR_PROFILE
            || lease != nil
#endif
            ;
        const bool is_async_cb = (mode != ZR_MTL_PRESENT_CAPTURE);
        ZrPlane *comp_plane = (plane && !fail_commit) ? plane : nil;
        ZrPlane *comp_blit_src = (plane && !fail_commit) ? dmg_src : nil;
        ZrPresentDone pdone = {
            .cseq = cseq,
            .is_async = is_async_cb,
            .count_presented = (drawable && !fail_commit && !need_present_handler),
            .gs_commit_t = c->c->gpu_stats ? CACurrentMediaTime() : 0.0,
            .plane_a = comp_plane ? &comp_plane->in_flight : NULL,
            .plane_b = comp_blit_src ? &comp_blit_src->in_flight : NULL,
            .hold_a = comp_plane,
            .hold_b = comp_blit_src,
        };
        bool pdone_used = false;
        id<MTLCommandBuffer> cb = encode(c, slot, tex, tw, th, instances, count, batches, nbatches, images, nimages, clear, dmg.active ? &dmg : NULL, &pdone, &pdone_used, err, err_cap, &rc);
        if (!cb) return rc;
        bool blitted = false;
        if (mode == ZR_MTL_PRESENT_CAPTURE) {
            if (!c->readback || c->readback.length < need) c->readback = [c->c->device newBufferWithLength:need options:MTLResourceStorageModeShared];
            id<MTLBlitCommandEncoder> blit = c->readback ? [cb blitCommandEncoder] : nil;
            if (blit) {
                [blit copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(tw, th, 1)
                             toBuffer:c->readback destinationOffset:0 destinationBytesPerRow:(NSUInteger)tw * 4 destinationBytesPerImage:need];
                [blit endEncoding];
                blitted = true;
            }
            // No buffer or encoder (out of memory): the frame still captures, through the slow texture read below.
        }
#if !TARGET_OS_SIMULATOR
        if (drawable && !fail_commit && need_present_handler) [drawable addPresentedHandler:^(id<MTLDrawable> d) {
            // Metal's presentedTime is a point, NOT an observed zero-duration present span.
            double presented = d.presentedTime;
            bool valid = isfinite(presented) && presented > 0 && presented < (double)UINT64_MAX / 1e9;
            if (watch_fold) {
                uint64_t prev = atomic_load(&c->last_present_ns);
                // Ordering a window in can initially report no presentation at all.
                if (prev && t0 <= prev + 100 * NSEC_PER_MSEC && (!valid || prev == (uint64_t)(presented * 1e9)))
                    atomic_store(&c->folded_at_ns, t0);
            }
            PROFILE(if (lease) profile_emit(lease->sink,4,P_PRESENT,1,valid?7:3,0,valid?(uint64_t)(presented*1e9):0);)
            surface_presented(c, cseq, valid ? (uint64_t)(presented * 1e9) : 0, ZR_MTL_TIMING_EXACT);
        }];
#else
        (void)watch_fold;
        if (drawable && !fail_commit) {
            surface_presented(c, cseq, now_ns(), ZR_MTL_TIMING_ESTIMATED);
        }
#endif
        ZrMtl *gs_mtl = c->c->gpu_stats ? c->c : nil;
        __block double gs_commit_t = pdone.gs_commit_t;
        if (!pdone_used) {
            dispatch_group_t pgroup = c->c->cb_group;
            dispatch_group_enter(pgroup);
            ZrMtl *async_mtl = is_async_cb ? c->c : nil;
            if (is_async_cb) atomic_fetch_add_explicit(&c->c->async_inflight, 1, memory_order_release);
            if (comp_plane) {
                atomic_fetch_add_explicit(&comp_plane->in_flight, 1, memory_order_release);
                if (comp_blit_src) atomic_fetch_add_explicit(&comp_blit_src->in_flight, 1, memory_order_release);
            }
            const bool count_pres = pdone.count_presented;
            [cb addCompletedHandler:^(id<MTLCommandBuffer> buf) {
                double end = buf.GPUEndTime;
                if (isfinite(end) && end > 0 && end < (double)UINT64_MAX / 1e9) {
                    uint32_t idx = atomic_fetch_add(&c->gpu_ended, 1);
                    uint32_t slot = idx % ZR_METRIC_RING;
                    atomic_store(&c->gpu_metric[slot].ts, (uint64_t)(end * 1e9));
                    double start = buf.GPUStartTime;
                    atomic_store(&c->gpu_metric[slot].gpu_ns, end > start ? (uint64_t)((end - start) * 1e9) : 0);
                    atomic_store(&c->gpu_metric[slot].seq, cseq);
                    atomic_store(&c->gpu_metric[slot].gidx, idx); // marker last: a reader that sees it sees ts and seq
                    if (gs_mtl) gpu_stats_record_done(gs_mtl, gs_commit_t, start, end);
                }
                if (count_pres) atomic_fetch_add(&c->presented, 1);
                if (comp_plane) {
                    atomic_fetch_sub_explicit(&comp_plane->in_flight, 1, memory_order_release);
                    if (comp_blit_src) atomic_fetch_sub_explicit(&comp_blit_src->in_flight, 1, memory_order_release);
                }
                if (async_mtl) atomic_fetch_sub_explicit(&async_mtl->async_inflight, 1, memory_order_release);
                dispatch_group_leave(pgroup);
            }];
        }
        atomic_fetch_add(&c->committed, 1);
        if (plane && !fail_commit) {
            remember_plane(c, plane, instances, count, batches, nbatches, nimages, clear, tw, th);
            if (gs_mtl) gs_commit_t = CACurrentMediaTime();
            profile_commit(c,cb);
            publish_scheduled(c, plane, cb, cseq);
            if (encode_ns) *encode_ns = now_ns() - t0;
            return ZR_MTL_OK;
        }
        if (fail_commit && c->composition) {
            c->composition->count = 0;
            c->composition->snapshot_plane = nil;
            c->composition->prev_draws_valid = false;
            c->composition->curr_draws_valid = false;
        }
        if (mode == ZR_MTL_PRESENT_ASYNC && !window_frame) {
            profile_emit(c->profile,0,P_WAIT,0,1,0,0);
            call_pre_commit(c, cseq, ZR_MTL_COMMIT_BEFORE, tw, th);
            if (fail_commit) {
                if (gs_mtl) gs_commit_t = CACurrentMediaTime();
                profile_commit(c,cb); // the GPU work still runs and gives its slot back; the drawable is not presented
                if (encode_ns) *encode_ns = now_ns() - t0;
                return aborted_commit(c, cseq, tw, th, err, err_cap);
            }
            PROFILE(uint64_t present_start=profile_start(c->profile);)
            stop_composition(c);
#if TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR
            // Pace consecutive 120 Hz ProMotion frames apart so two frames cannot collapse onto the
            // same VSync while staying safely below 8.33 ms @ 120 Hz and 16.67 ms @ 60 Hz.
            [cb presentDrawable:drawable afterMinimumDuration:0.006];
#else
            [cb presentDrawable:drawable];
#endif
            profile_end(c->profile,P_PRESENT,0,present_start);
            if (gs_mtl) gs_commit_t = CACurrentMediaTime();
            profile_commit(c,cb);
            call_pre_commit(c, cseq, ZR_MTL_COMMIT_COMMITTED, tw, th);
            if (encode_ns) *encode_ns = now_ns() - t0;
            return ZR_MTL_OK;
        }
        if (gs_mtl) gs_commit_t = CACurrentMediaTime();
        profile_commit(c,cb);
        if (encode_ns) *encode_ns = now_ns() - t0;
        if (mode == ZR_MTL_PRESENT_TRANSACTION || window_frame) {
            PROFILE(uint64_t scheduled_start=profile_start(c->profile);)
            [cb waitUntilScheduled];
            profile_end(c->profile,P_WAIT,0,scheduled_start);
            call_pre_commit(c, cseq, ZR_MTL_COMMIT_BEFORE, tw, th);
            if (fail_commit) return aborted_commit(c, cseq, tw, th, err, err_cap);
            PROFILE(uint64_t present_start=profile_start(c->profile);)
            stop_composition(c);
            [drawable present];
            // Leaving the implicit transaction to the next run-loop turn can add a refresh.
            // Live resize belongs to AppKit's own transaction and must not flush it here.
            if (window_frame) [CATransaction flush];
            profile_end(c->profile,P_PRESENT,0,present_start);
            call_pre_commit(c, cseq, ZR_MTL_COMMIT_COMMITTED, tw, th);
            return ZR_MTL_OK;
        }
        uint64_t readback_start = now_ns();
        profile_wait(c,cb);
        if (cb.status != MTLCommandBufferStatusCompleted) {
            set_err(err, err_cap, cb.error ? cb.error.localizedDescription : @"command buffer did not complete");
            return ZR_MTL_FRAME;
        }
        if (blitted) memcpy(capture, c->readback.contents, need);
        else [tex getBytes:capture bytesPerRow:(NSUInteger)tw * 4 fromRegion:MTLRegionMake2D(0, 0, tw, th) mipmapLevel:0];
        if (mode == ZR_MTL_PRESENT_CAPTURE) {
            uint64_t took = now_ns() - readback_start;
            atomic_store(&c->last_readback_ns, took ? took : 1); // nonzero marks a capture frame
        }
        call_pre_commit(c, cseq, ZR_MTL_COMMIT_BEFORE, tw, th);
        if (fail_commit) return aborted_commit(c, cseq, tw, th, err, err_cap);
        PROFILE(uint64_t present_start=profile_start(c->profile);)
        stop_composition(c);
        [drawable present];
        profile_end(c->profile,P_PRESENT,0,present_start);
        call_pre_commit(c, cseq, ZR_MTL_COMMIT_COMMITTED, tw, th);
        return ZR_MTL_OK;
    }
}

int zr_mtl_surface_wide(zr_mtl_surface *surface, int on) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    CAMetalLayer *l = s ? s->bound : nil;
    if (!s || !l) return 0;
    ZrMtl *g = s->c;
    if (!on && l.pixelFormat == MTLPixelFormatBGRA8Unorm) return 0;
    if (on && l.pixelFormat == MTLPixelFormatRGBA16Float && g->wide_pipeline) return 1;
    @autoreleasepool {
        CGColorSpaceRef space = CGColorSpaceCreateWithName(on ? kCGColorSpaceExtendedSRGB : kCGColorSpaceSRGB);
        if (on && !g->wide_pipeline && !g->wide_failed && space) {
            MTLRenderPipelineDescriptor *d = [g->pipeline_desc copy];
            NSError *error = nil;
            d.fragmentFunction = ps_function(g->library, ZR_PS_GENERAL, &error);
            d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA16Float;
            d.colorAttachments[0].blendingEnabled = YES;
            if (d.fragmentFunction) g->wide_pipeline = [g->device newRenderPipelineStateWithDescriptor:d error:&error];
            g->wide_failed = g->wide_pipeline == nil;
        }
        if (on && (!space || !g->wide_pipeline)) {
            if (space) CGColorSpaceRelease(space);
            space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            on = 0; // caller builds the explicit fallback colors, never clamps a wide draw
        }
        MTLPixelFormat format = on ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
        if (l.pixelFormat != format) {
            stop_composition(s);
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            l.pixelFormat = format;
            l.colorspace = space;
            [CATransaction commit];
        }
        if (space) CGColorSpaceRelease(space);
        return on != 0;
    }
}

void zr_mtl_surface_set_transparent(zr_mtl_surface *surface, int transparent) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s || !s->bound) return;
    BOOL opaque = transparent ? NO : YES;
    if (s->bound.opaque == opaque && (!s->composition || !s->composition->root || s->composition->root.opaque == opaque)) return;
#if TARGET_OS_IPHONE
    if (!NSThread.isMainThread) {
        CAMetalLayer *ml = s->bound;
        CALayer *root = s->composition ? s->composition->root : nil;
        dispatch_async(dispatch_get_main_queue(), ^{
            @autoreleasepool {
                [CATransaction begin];
                [CATransaction setDisableActions:YES];
                ml.opaque = opaque;
                if (root) root.opaque = opaque;
                [CATransaction commit];
            }
        });
        return;
    }
#endif
    @autoreleasepool {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        s->bound.opaque = opaque;
        if (s->composition && s->composition->root) {
            s->composition->root.opaque = opaque;
        }
        [CATransaction commit];
    }
}

#ifdef ZR_TEST_HOOKS
// Raw half-float readback deliberately cannot be reached by render_rgba*.
int zr_mtl_test_render_half(zr_mtl_surface *surface, uint32_t w, uint32_t h, const void *instances, uint32_t count,
                           const zr_mtl_batch *batches, uint32_t nbatches, uint16_t *out, size_t components) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s || !out || !w || !h || w > 4096 || h > 4096 || components < (size_t)w*h*4 ||
        (count && !instances) || (nbatches && !batches) || !grow_max_instances(s->c, count) ||
        !batches_ok(batches,nbatches,count,w,h,0)) return ZR_MTL_INVALID;
    @autoreleasepool {
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:w height:h mipmapped:NO];
        d.usage = MTLTextureUsageRenderTarget;
        d.storageMode = MTLStorageModeShared;
        id<MTLTexture> texture = [s->c->device newTextureWithDescriptor:d];
        if (!texture) return ZR_MTL_RESOURCE;
        uint32_t slot = 0;
        acquire(s,-1,&slot);
        const float clear[4] = {0,0,0,0};
        char err[512];
        int rc = ZR_MTL_OK;
        id<MTLCommandBuffer> cb = encode(s,slot,texture,w,h,instances,count,batches,nbatches,NULL,0,clear,NULL,NULL,NULL,err,sizeof err,&rc);
        if (!cb) return rc;
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) return ZR_MTL_FRAME;
        [texture getBytes:out bytesPerRow:(NSUInteger)w*8 fromRegion:MTLRegionMake2D(0,0,w,h) mipmapLevel:0];
        return ZR_MTL_OK;
    }
}
#endif

void *zr_mtl_layer_create(zr_mtl *ctx, uint32_t w, uint32_t h) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || w == 0 || h == 0 || w > 16384 || h > 16384) return NULL;
    @autoreleasepool {
        CAMetalLayer *l = [CAMetalLayer layer];
        l.device = c->device;
        l.pixelFormat = MTLPixelFormatBGRA8Unorm;
        l.framebufferOnly = NO;
        l.drawableSize = CGSizeMake(w, h);
        return (void *)CFBridgingRetain(l);
    }
}

void zr_mtl_layer_destroy(void *layer) {
    if (layer) CFRelease(layer);
}

void zr_mtl_slot_state(zr_mtl_surface *surface, uint32_t *next_slot, uint32_t *last_slot) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c) return;
    if (next_slot) *next_slot = c->next_slot;
    if (last_slot) *last_slot = c->last_slot;
}

uint64_t zr_mtl_presented_at(zr_mtl_surface *surface, uint32_t index) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || index >= ZR_PRESENT_RING) return 0;
    zr_present_slot *chunk = atomic_load_explicit(&c->present_chunks[index / ZR_PRESENT_CHUNK], memory_order_acquire);
    return chunk ? atomic_load_explicit(&chunk[index % ZR_PRESENT_CHUNK], memory_order_relaxed) : 0;
}

int zr_mtl_presented_entry(zr_mtl_surface *surface, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !out_seq || !out_ts || !out_timing) return 0;
    uint32_t slot = pidx % ZR_METRIC_RING;
    if (atomic_load(&c->metric[slot].pidx) != pidx) return 0; // not yet, or overwritten by a later presentation
    uint64_t ts = atomic_load(&c->metric[slot].ts);
    uint32_t seq = atomic_load(&c->metric[slot].seq);
    uint32_t timing = atomic_load(&c->metric[slot].timing);
    // Re-check after the reads: a later presentation may have overwritten the slot meanwhile (the reader was a whole ring behind).
    if (ts == 0 || atomic_load(&c->metric[slot].pidx) != pidx) return 0;
    *out_seq = seq;
    *out_ts = ts;
    *out_timing = timing;
    return 1;
}

void zr_mtl_surface_target_bytes(zr_mtl_surface *surface, zr_mtl_target_bytes *out) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!out) return;
    *out = (zr_mtl_target_bytes){0, 0, 0};
    if (!c) return;
    CAMetalLayer *l = c->bound;
    if (l) {
        const uint64_t bpp = l.pixelFormat == MTLPixelFormatRGBA16Float ? 8 : 4;
        out->drawables = (uint64_t)l.maximumDrawableCount * (uint64_t)l.drawableSize.width * (uint64_t)l.drawableSize.height * bpp;
    }
    if (c->target) out->targets = (uint64_t)c->target.allocatedSize;
    out->targets += composition_bytes(c);
    for (unsigned i = 0; i < ZR_MTL_FRAMES; i++) if (c->instances[i]) out->instances += (uint64_t)c->instances[i].allocatedSize;
}

void zr_mtl_get_stats(zr_mtl_surface *surface, zr_mtl_stats *out) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !out) return;
    out->committed = atomic_load(&c->committed);
    out->completed = atomic_load(&c->completed);
    out->gpu_errors = atomic_load(&c->gpu_errors);
    out->presented = atomic_load(&c->presented);
    out->first_present_ns = atomic_load(&c->first_present_ns);
    out->last_gpu_ns = atomic_load(&c->last_gpu_ns);
    out->last_present_ns = atomic_load(&c->last_present_ns);
}

void zr_mtl_reset_stats(zr_mtl_surface *surface, uint64_t epoch_ns) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c) return;
    atomic_store(&c->committed, 0);
    atomic_store(&c->completed, 0);
    atomic_store(&c->first_present_ns, 0);
    atomic_store(&c->last_gpu_ns, 0);
    atomic_store(&c->last_present_ns, 0);
    @synchronized(c) { // the presentation count and its entries are written under the lock (`surface_presented`)
        atomic_store(&c->presented, 0);
        atomic_store(&c->timing_last, 0);
        for (uint32_t i = 0; i < ZR_PRESENT_CHUNKS; i++) {
            zr_present_slot *chunk = atomic_load_explicit(&c->present_chunks[i], memory_order_relaxed);
            if (chunk) {
                for (uint32_t j = 0; j < ZR_PRESENT_CHUNK; j++) atomic_store(&chunk[j], 0);
            }
        }
        for (uint32_t i = 0; i < ZR_METRIC_RING; i++) {
            atomic_store(&c->metric[i].ts, 0);
            atomic_store(&c->metric[i].pidx, UINT32_MAX);
        }
    }
    for (uint32_t i = 0; i < ZR_METRIC_RING; i++) {
        atomic_store(&c->gpu_metric[i].ts, 0);
        atomic_store(&c->gpu_metric[i].gidx, UINT32_MAX);
    }
    atomic_store(&c->gpu_ended, 0);
    atomic_store(&c->last_drawable_ns, 0);
    atomic_store(&c->epoch_ns, epoch_ns);
}

uint64_t zr_mtl_last_readback_ns(zr_mtl_surface *surface) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    return c ? atomic_load(&c->last_readback_ns) : 0;
}

uint64_t zr_mtl_last_drawable_ns(zr_mtl_surface *surface) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    return c ? atomic_load(&c->last_drawable_ns) : 0;
}

int zr_mtl_gpu_entry(zr_mtl_surface *surface, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !out_seq || !out_ts || !out_gpu_ns) return 0;
    uint32_t slot = gidx % ZR_METRIC_RING;
    if (atomic_load(&c->gpu_metric[slot].gidx) != gidx) return 0;
    uint64_t ts = atomic_load(&c->gpu_metric[slot].ts);
    uint64_t gpu_ns = atomic_load(&c->gpu_metric[slot].gpu_ns);
    uint32_t seq = atomic_load(&c->gpu_metric[slot].seq);
    if (ts == 0 || atomic_load(&c->gpu_metric[slot].gidx) != gidx) return 0;
    *out_seq = seq;
    *out_ts = ts;
    *out_gpu_ns = gpu_ns;
    return 1;
}

uint32_t zr_mtl_gpu_count(zr_mtl_surface *surface) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    return c ? atomic_load(&c->gpu_ended) : 0;
}

static int blit_target_wait(ZrSurface *c) {
    if (!c->target) {
        c->target = make_target(c->c, c->w, c->h);
        if (!c->target) return ZR_MTL_RESOURCE;
    }
    id<MTLCommandBuffer> cb = [c->c->queue commandBuffer];
    if (!cb || !encode_readback_blit(c, cb, c->target, c->w, c->h)) return ZR_MTL_RESOURCE;
    [cb commit];
    [cb waitUntilCompleted];
    return (cb.status == MTLCommandBufferStatusCompleted) ? ZR_MTL_OK : ZR_MTL_FRAME;
}

int zr_mtl_readback(zr_mtl_surface *surface, uint8_t *out, size_t out_len) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !out || out_len != (size_t)c->w * c->h * 4) return ZR_MTL_INVALID;
    @autoreleasepool {
        int rc = blit_target_wait(c);
        if (rc != ZR_MTL_OK) return rc;
        memcpy(out, c->readback.contents, out_len);
    }
    return ZR_MTL_OK;
}

int zr_mtl_readback_rgba(zr_mtl_surface *surface, uint8_t *out, size_t out_len, int straight) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || !out || out_len != (size_t)c->w * c->h * 4) return ZR_MTL_INVALID;
    @autoreleasepool {
        int rc = blit_target_wait(c);
        if (rc != ZR_MTL_OK) return rc;
        return convert_bgra_to_rgba((const uint8_t *)c->readback.contents, out, out_len, straight);
    }
}

void zr_mtl_destroy(zr_mtl *ctx) {
    if (!ctx) return;
    @autoreleasepool {
        ZrMtl *c = (__bridge ZrMtl *)ctx;
#if !TARGET_OS_IPHONE
        if (c->device_observer) {
            MTLRemoveDeviceObserver(c->device_observer);
            c->device_observer = nil;
        }
#endif
        ZrSurface *main_surf = c->main;
        if (main_surf) {
            zr_mtl_surface *ms = (zr_mtl_surface *)(__bridge void *)main_surf;
            zr_mtl_surface_set_present_sink(ms, NULL, NULL, NULL, NULL, NULL, NULL);
            zr_mtl_surface_set_present_hook(ms, NULL, NULL);
            zr_mtl_surface_notify(ms, NULL, NULL);
            zr_mtl_surface_gate(ms, 0);
            (void)zr_mtl_surface_unbind(ms);
            @synchronized(main_surf) {
                main_surf->fx6a_ready = NULL;
                main_surf->fx6a_ready_user = NULL;
            }
            // Bounded: a command buffer that never completes (lost device) must not hang teardown.
            (void)wait_idle(main_surf, 2 * (int64_t)NSEC_PER_SEC);
        }
        // Drain all in-flight completion handlers before releasing context ownership. If this times out, main_surf->keep keeps ZrMtl alive until stragglers finish.
        if (c->cb_group) (void)dispatch_group_wait(c->cb_group, dispatch_time(DISPATCH_TIME_NOW, 2 * (int64_t)NSEC_PER_SEC));
        // Effect compiles hold the device and library: wait for every reported one (each is bounded by the compiler, not by a frame).
        if (c->effect_group) dispatch_group_wait(c->effect_group, DISPATCH_TIME_FOREVER);
        os_unfair_lock_lock(&c->fx_slots_lock);
        for (uint32_t i = 0; i < ZR_MTL_MAX_EFFECTS; i++) {
            if (c->fx_slots[i].pipeline) {
                zr_mtl_effect_pipeline_release(c->fx_slots[i].pipeline);
                c->fx_slots[i].pipeline = NULL;
            }
            c->fx_slots[i].ready = 0;
            c->fx_slots[i].busy = 0;
        }
        os_unfair_lock_unlock(&c->fx_slots_lock);
        // Stop asking for pipelines, drop queued builds that have not started, and let any build in flight finish before the library goes.
        [c->pipe_lock lock];
        c->pipes_closed = true;
        [c->pipe_lock unlock];
        dispatch_sync(c->pipe_queue, ^{
        });
        // The warm-up's archive write was queued behind them: drain it too, so no write of this context's prep runs after the destroy.
        if (c->prep) dispatch_sync(c->prep->save_queue, ^{
        });
        c->main = nil;
        c = (ZrMtl *)CFBridgingRelease(ctx);
        c = nil;
        main_surf = nil;
    }
}

static bool probe_plan(zr_mtl_surface *surface,
                       const void *prev_insts, uint32_t prev_count, const zr_mtl_batch *prev_batches, uint32_t prev_nbatches,
                       const void *curr_insts, uint32_t curr_count, const zr_mtl_batch *curr_batches, uint32_t curr_nbatches,
                       uint32_t w, uint32_t h, ZrDamagePlan *dmg) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s || !s->c || !w || !h) return false;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
    td.storageMode = MTLStorageModePrivate;
    td.usage = MTLTextureUsageRenderTarget;
    id<MTLTexture> t0 = [s->c->device newTextureWithDescriptor:td];
    id<MTLTexture> t1 = [s->c->device newTextureWithDescriptor:td];
    if (!t0 || !t1) return false;
    ZrPlane *p0 = [ZrPlane new], *p1 = [ZrPlane new];
    p0->texture = t0;
    p1->texture = t1;
    ZrComposition *saved = s->composition;
    s->composition = [ZrComposition new];
    float clear[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    remember_plane(s, p0, prev_insts, prev_count, prev_batches, prev_nbatches, 0, clear, w, h);
    ZrPlane *src = nil;
    bool ok = damage_plan(s, p1, curr_insts, curr_count, curr_batches, curr_nbatches, 0, clear, w, h, dmg, &src);
    s->composition = saved;
    return ok;
}

int zr_mtl_damage_probe(zr_mtl_surface *surface,
                        const void *prev_insts, uint32_t prev_count, const zr_mtl_batch *prev_batches, uint32_t prev_nbatches,
                        const void *curr_insts, uint32_t curr_count, const zr_mtl_batch *curr_batches, uint32_t curr_nbatches,
                        uint32_t w, uint32_t h, int32_t *out_has_scroll, int32_t *out_dx, int32_t *out_dy, uint64_t *out_dirty_px) {
    @autoreleasepool {
        ZrDamagePlan dmg = {0};
        bool ok = probe_plan(surface, prev_insts, prev_count, prev_batches, prev_nbatches, curr_insts, curr_count, curr_batches, curr_nbatches, w, h, &dmg);
        uint64_t area = 0;
        for (uint32_t i = 0; ok && i < dmg.ndirty; i++) area += (uint64_t)dmg.dirty[i].width * (uint64_t)dmg.dirty[i].height;
        if (out_has_scroll) *out_has_scroll = ok && dmg.has_scroll ? 1 : 0;
        if (out_dx) *out_dx = ok ? dmg.dx : 0;
        if (out_dy) *out_dy = ok ? dmg.dy : 0;
        if (out_dirty_px) *out_dirty_px = area;
        return ok ? 1 : 0;
    }
}

// Stateful multi-frame damage_plan + remember_plane driver for testing backoff & recovery.
// mode: 0 = step, 1 = reset fresh composition & step, 2 = tear down test composition only.
int zr_mtl_damage_seq_step(zr_mtl_surface *surface,
                           const void *insts, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                           uint32_t w, uint32_t h, const float clear[4], int mode,
                           uint32_t *out_consec_full, uint32_t *out_full_probe_skip, int32_t *out_has_snapshot) {
    @autoreleasepool {
        ZrSurface *s = (__bridge ZrSurface *)surface;
        if (!s || !s->c) return 0;
        if (mode == 2) {
            s->composition = nil;
            return 0;
        }
        if (!w || !h || !clear) return 0;
        if (mode == 1 || !s->composition) {
            s->composition = [ZrComposition new];
        }
        ZrComposition *p = s->composition;
        if (!p->pool[0] || !p->pool[1] || p->pool[0]->texture.width != w || p->pool[0]->texture.height != h) {
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
            td.storageMode = MTLStorageModePrivate;
            td.usage = MTLTextureUsageRenderTarget;
            id<MTLTexture> t0 = [s->c->device newTextureWithDescriptor:td];
            id<MTLTexture> t1 = [s->c->device newTextureWithDescriptor:td];
            if (!t0 || !t1) return 0;
            p->pool[0] = [ZrPlane new];
            p->pool[1] = [ZrPlane new];
            p->pool[0]->texture = t0;
            p->pool[1]->texture = t1;
        }
        ZrPlane *dst = (p->snapshot_plane == p->pool[0]) ? p->pool[1] : p->pool[0];
        ZrDamagePlan dmg = {0};
        ZrPlane *src = nil;
        bool ok = damage_plan(s, dst, insts, count, batches, nbatches, 0, clear, w, h, &dmg, &src);
        remember_plane(s, dst, insts, count, batches, nbatches, 0, clear, w, h);
        if (out_consec_full) *out_consec_full = p->consec_full;
        if (out_full_probe_skip) *out_full_probe_skip = p->full_probe_skip;
        if (out_has_snapshot) *out_has_snapshot = p->snapshot_plane != nil ? 1 : 0;
        return ok ? 1 : 0;
    }
}

// Exercises ensure_clear_pipeline + encode_dmg_clear_rects directly (zero newLibraryWithSource).
int zr_mtl_clear_rect_probe(zr_mtl_surface *surface, uint32_t w, uint32_t h,
                            const float clear[4], uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh,
                            uint8_t *out_rgba, size_t out_len) {
    @autoreleasepool {
        ZrSurface *s = (__bridge ZrSurface *)surface;
        if (!s || !s->c || !w || !h || w > 1024 || h > 1024 || !clear || !out_rgba || out_len != (size_t)w * h * 4u) return ZR_MTL_INVALID;
        if (sx >= w || sy >= h || sw == 0 || sh == 0 || (uint64_t)sx + sw > w || (uint64_t)sy + sh > h) return ZR_MTL_INVALID;
        if (!ensure_clear_pipeline(s->c)) return ZR_MTL_RESOURCE;
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
        td.storageMode = MTLStorageModeShared;
        td.usage = MTLTextureUsageRenderTarget;
        id<MTLTexture> tex = [s->c->device newTextureWithDescriptor:td];
        id<MTLCommandBuffer> cb = [s->c->queue commandBuffer];
        if (!tex || !cb) return ZR_MTL_RESOURCE;
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = tex;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(1.0, 1.0, 1.0, 1.0);
        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        if (!enc) return ZR_MTL_RESOURCE;
        MTLScissorRect rect = { sx, sy, sw, sh };
        encode_dmg_clear_rects(enc, s->c, w, h, clear, &rect, 1u);
        [enc endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted) return ZR_MTL_FRAME;
        [tex getBytes:out_rgba bytesPerRow:(NSUInteger)w * 4u fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
        return ZR_MTL_OK;
    }
}

// A stand-in for the shader that keeps what matters to a partial redraw: the order of the draws, what is seen through
// them, and which of their pixels look the same after a shift. Integer arithmetic, so frames can be compared exactly.
static void dmg_model_paint(uint64_t *px, const zr_mtl_inst *in, const zr_mtl_batch *batches, uint32_t nbatches, uint32_t w, uint32_t h) {
    for (size_t i = 0; i < (size_t)w * h; i++) px[i] = 1;
    for (uint32_t b = 0; b < nbatches; b++) {
        const zr_mtl_batch *x = &batches[b];
        ZrDmgBox sc = dmg_box_and((ZrDmgBox){ (int32_t)x->x, (int32_t)x->y, (int32_t)(x->x + x->w), (int32_t)(x->y + x->h) },
                                  (ZrDmgBox){ 0, 0, (int32_t)w, (int32_t)h });
        for (uint32_t i = x->first; i < x->first + x->count; i++) {
            const zr_mtl_inst *q = &in[i];
            int32_t x0 = (int32_t)floorf(q->rect[0]), y0 = (int32_t)floorf(q->rect[1]);
            int32_t x1 = (int32_t)ceilf(q->rect[0] + q->rect[2]), y1 = (int32_t)ceilf(q->rect[1] + q->rect[3]);
            ZrDmgBox v = dmg_box_and((ZrDmgBox){ x0, y0, x1, y1 }, sc);
            bool flat = (int)(q->kind + 0.25f) == 0 && q->extra == 0.0f && q->border == 0 && dmg_on_pixels(q->rect);
            float frac[2] = { q->rect[0] - floorf(q->rect[0]), q->rect[1] - floorf(q->rect[1]) };
            uint64_t body = dmg_hash_bytes(dmg_hash_bytes(7, frac, sizeof frac), &q->rect[2], 56);
            uint64_t ink = dmg_hash_bytes(11, q->color, sizeof q->color);
            for (int32_t py = v.y0; py < v.y1; py++) {
                for (int32_t pxl = v.x0; pxl < v.x1; pxl++) {
                    uint64_t *at = &px[(size_t)py * w + (size_t)pxl];
                    bool right = pxl * 2 >= x0 + x1, low = py * 2 >= y0 + y1;
                    float r = fabsf(q->radii[low ? (right ? 2 : 3) : (right ? 1 : 0)]);
                    int32_t ex = right ? x1 - 1 - pxl : pxl - x0, ey = low ? y1 - 1 - py : py - y0;
                    if (flat && !((float)ex < r && (float)ey < r)) {
                        *at = q->color[3] >= 1.0f ? ink : dmg_mix64(*at * 3 + ink);
                    } else {
                        uint64_t local = ((uint64_t)(uint32_t)(pxl - x0) << 32) | (uint32_t)(py - y0);
                        *at = dmg_mix64(*at * 3 + dmg_mix64(body ^ local));
                    }
                }
            }
        }
    }
}

// Pixels a partial redraw would leave wrong, or -1 when the planner asks for a whole one.
int64_t zr_mtl_damage_wrong_px(zr_mtl_surface *surface,
                               const void *prev_insts, uint32_t prev_count, const zr_mtl_batch *prev_batches, uint32_t prev_nbatches,
                               const void *curr_insts, uint32_t curr_count, const zr_mtl_batch *curr_batches, uint32_t curr_nbatches,
                               uint32_t w, uint32_t h) {
    @autoreleasepool {
        ZrDamagePlan dmg = {0};
        if (!probe_plan(surface, prev_insts, prev_count, prev_batches, prev_nbatches, curr_insts, curr_count, curr_batches, curr_nbatches, w, h, &dmg)) return -1;
        uint64_t *was = malloc((size_t)w * h * 8), *now = malloc((size_t)w * h * 8);
        int64_t wrong = -1;
        if (was && now) {
            dmg_model_paint(was, prev_insts, prev_batches, prev_nbatches, w, h);
            dmg_model_paint(now, curr_insts, curr_batches, curr_nbatches, w, h);
            wrong = 0;
            for (uint32_t y = 0; y < h; y++) {
                for (uint32_t x = 0; x < w; x++) {
                    bool fresh = false;
                    for (uint32_t i = 0; i < dmg.ndirty && !fresh; i++) {
                        MTLScissorRect r = dmg.dirty[i];
                        fresh = x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
                    }
                    if (fresh) continue;
                    bool moved = dmg.has_scroll && x >= dmg.kx0 && x < dmg.kx1 && y >= dmg.ky0 && y < dmg.ky1;
                    int64_t sx = (int64_t)x - (moved ? dmg.dx : 0), sy = (int64_t)y - (moved ? dmg.dy : 0);
                    if (sx < 0 || sy < 0 || sx >= w || sy >= h || was[(size_t)sy * w + (size_t)sx] != now[(size_t)y * w + x]) wrong++;
                }
            }
        }
        free(was);
        free(now);
        return wrong;
    }
}

#include "metal_effects.inc"
