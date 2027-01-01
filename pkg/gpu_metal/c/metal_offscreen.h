// Small Metal shim for the U1 renderer: a device, one pipeline compiled from MSL source at run time, glyph
// atlas textures, a ring of ZR_MTL_FRAMES instance buffers with a semaphore bounding the frames in flight, and
// two ways to draw a frame: blocking into an offscreen BGRA8 texture with CPU readback (tests, zrowui_render_rgba),
// or without waiting for the GPU into a CAMetalLayer drawable (the window). Plain C ABI, fixed-width types.
// Thread affinity: a context is used from one thread at a time (no AppKit needed for the offscreen path); command
// buffer completion handlers run on Metal's threads and touch only atomics and the semaphore.
#ifndef ZROW_METAL_OFFSCREEN_H
#define ZROW_METAL_OFFSCREEN_H
#include <stddef.h>
#include <stdint.h>

typedef struct zr_mtl zr_mtl;                  // shared half: device, queue, pipeline, atlases
typedef struct zr_mtl_surface zr_mtl_surface;  // per-target half: frame ring, semaphore, offscreen target, statistics
#ifdef ZR_PROFILE
// Internal bench seam, NOT the public zrowui layout ABI. Keep in sync with core/profile.zig.
typedef struct {
    uint16_t schema;
    uint8_t kind, stage, clock_domain, validity;
    uint16_t status;
    uint64_t frame_id;
    uint32_t surface, generation;
    uint64_t txn, start_ns, end_ns;
    uint32_t op_count, instance_count, batch_count, glyph_count;
} zr_profile_record;
typedef struct {
    void *ctx;
    void (*emit)(void *, const zr_profile_record *);
    void (*retain)(void *);
    void (*release)(void *);
    struct { uint64_t frame_id; uint32_t surface, generation; uint64_t txn; } identity;
} zr_profile_sink;
void zr_mtl_surface_profile(zr_mtl_surface *surface, const zr_profile_sink *sink);
#endif /* ZR_PROFILE */

enum {
    ZR_MTL_OK = 0,
    ZR_MTL_NO_DEVICE = 1,
    ZR_MTL_COMPILE = 2,   // MSL compile or pipeline failure; message in err
    ZR_MTL_RESOURCE = 3,  // texture/buffer/queue creation failed
    ZR_MTL_INVALID = 4,   // bad argument (size, capacity, null)
    ZR_MTL_FRAME = 5,     // command buffer finished with an error
    ZR_MTL_BUSY = 6,      // no frame slot or drawable free right now (layer draws never wait on the GPU); retry
};

// FX6a private shim statuses; mapped to existing public LIMIT/NO_MEMORY.
enum { ZR_MTL_LIMIT = 7, ZR_MTL_NO_MEMORY = 8, ZR_MTL_ERR_NOT_OPAQUE = 10 };
typedef struct {
    uint32_t first, end, image, kind;   /* kind: 0 layer, 1 material, 2 shade (render/ops.zig Effect) */
    int32_t x, y;
    uint32_t w, h, downsample, radius;
    float sigma;
    uint32_t tint;
    uint32_t shade;
} zr_mtl_effect;
_Static_assert(sizeof(zr_mtl_effect) == 52, "zr_mtl_effect mirrors render/ops.zig Effect (52 bytes)");
// The per-pass arguments of an effect step: the GLSL Fx6aArgs layout (gpu/shader_layout.zig), 40 bytes.
typedef struct { uint32_t d, radius; float sigma; uint32_t vertical; int32_t x, y; uint32_t tint, rgba; int32_t dx, dy; } zr_mtl_args;
// One step of the effect plan (render/effect_plan.zig, 80 bytes: the Zig `Step`). Kinds and passes are the plan's.
enum { ZR_MTL_STEP_NEED = 1, ZR_MTL_STEP_DRAW = 2, ZR_MTL_STEP_KERNEL = 3, ZR_MTL_STEP_PUBLISH = 4, ZR_MTL_STEP_PRESENT = 5, ZR_MTL_STEP_SHADE = 6 };
/* CE8b: a shade step's `flag` bit for the content-blur input (the program mask bit 3, effect_plan.content_blur_input): its `image` is the blurred content, bound at texture 3. */
#define ZR_MTL_SHADE_CONTENT_BLUR (1u << 3)
// One shade of the frame (render/ops.zig Shade, 56 bytes in Zig with its program's pipeline): `pipeline` is the device table's pipeline of the program
// (NULL while it is not ready: the layer is then cleared and nothing is drawn), `block` its uniform block (`words` little-endian u32 words, or NULL),
// `scale` the device pixels per point. CE8c: `images` are 1 + the index in the frame's `images` of the pictures `image0` and `image1` (0: none); the
// shim binds their level 0 at texture and sampler 4 and 5 (`zr_image0(uv)`, `zr_image1(uv)`). Borrowed for the call that sets them, like the steps.
typedef struct { void *pipeline; const uint32_t *block; uint32_t words; float scale; float time; float local[2]; float box[2]; uint32_t images[2]; } zr_mtl_shade;
_Static_assert(sizeof(zr_mtl_shade) == 56, "zr_mtl_shade mirrors the shade records handed to the shim (gpu/metal/metal.zig)");
enum { ZR_MTL_PASS_DOWN = 1, ZR_MTL_PASS_GAUSSIAN = 2 };
typedef struct {
    uint32_t kind, op, target, source, first, end, image, w, h, flag;
    zr_mtl_args args;
} zr_mtl_step;
// Refusals of the plan (`Refusal` in effect_plan.zig), as the backend maps them: 0 none.
enum { ZR_MTL_PLAN_NONE = 0, ZR_MTL_PLAN_MALFORMED = 1, ZR_MTL_PLAN_KERNEL = 2, ZR_MTL_PLAN_SCRATCH = 3, ZR_MTL_PLAN_SAMPLES = 4 };
// Render-thread only. Copies <=8 records; the steps are borrowed for this call only (cleared by a call with null steps).
__attribute__((visibility("hidden"))) void zr_mtl_surface_effects(zr_mtl_surface *surface, const zr_mtl_effect *effects, uint32_t count, uint32_t pad,
                                                                  const zr_mtl_step *steps, uint32_t nsteps, uint32_t refusal,
                                                                  const zr_mtl_shade *shades, uint32_t nshades);

// Owner-thread only: the bound layer's format (zr_mtl_surface_bind; 0 when none is bound). Lazily compiles the float16 general
// pipeline; returns actual mode (0 => explicit sRGB fallback). No public ABI.
__attribute__((visibility("hidden"))) int zr_mtl_surface_wide(zr_mtl_surface *surface, int on);
__attribute__((visibility("hidden"))) void zr_mtl_surface_set_transparent(zr_mtl_surface *surface, int transparent);
enum { ZR_MTL_FRAMES = 3 }; // frames in flight
// FX6a table sizes (CE7-1, `effects.max_effects` in Zig): the layers of a frame and its shades, and the scratch indices a plan names (the canvas, and four per
// layer: `effect_plan.zig` sourceOf/downOf/horizontalOf/verticalOf). The indices are names; textures are pooled by shape (`fx6a_texture`).
enum { ZR_MTL_KEEP = 8 }; // backdrop layers a surface keeps across frames (metal_fx6a.inc `fx6a_keep_plan`): the first ones of a frame
enum { ZR_MTL_MAX_EFFECTS = 64, ZR_MTL_MAX_SHADES = 64, ZR_MTL_INDICES = 4 * ZR_MTL_MAX_EFFECTS + 1, ZR_MTL_INDEX_WORDS = (ZR_MTL_INDICES + 63) / 64 };

// How zr_mtl_present presents.
enum {
    ZR_MTL_PRESENT_ASYNC = 0,       // no completion wait; transaction-backed windows present after scheduling and flush
    ZR_MTL_PRESENT_TRANSACTION = 1, // live resize: present after scheduling, leave the flush to AppKit
    ZR_MTL_PRESENT_CAPTURE = 2,     // commit, wait for completion, copy the drawable into `capture`, present (tests; layer.framebufferOnly must be NO)
};

// Pipeline preparation (shader-startup). Compiling the MSL (library, general pipeline, `halve`) takes 1-2 s, so it runs on a background
// queue: zr_mtl_prepare returns at once, builds with the asynchronous Metal API and, when `cache_dir` is given, keeps the compiled
// pipelines in an MTLBinaryArchive file there. A prebuilt metallib (metallib-prebuilt) replaces the MSL compile, not the pipelines.
// The file name carries a hash of the MSL, of the prebuilt metallib when it is the library, the device and the OS version, so a changed
// shader, library origin, GPU or OS is a different file (`pipelines-*.bin` files nobody has written for a week, or beyond 64 MiB, are removed). A file ends with its own
// SHA-256; one that is not whole, does not load, or is over ZR_MTL_ARCHIVE_MAX bytes, is deleted and rebuilt (archive = CORRUPT). A pipeline the file
// lacks, for example after a changed descriptor, is a miss: it is compiled and added. `done(user)` runs once on a background thread when the state
// leaves PENDING (it may be NULL). A prep may serve any number of contexts and must be released with zr_mtl_prep_release.
typedef struct zr_mtl_prep zr_mtl_prep;
enum { ZR_MTL_PREP_PENDING = 0, ZR_MTL_PREP_READY = 1, ZR_MTL_PREP_FAILED = 2 };
enum { ZR_MTL_ARCHIVE_NONE = 0, ZR_MTL_ARCHIVE_HIT = 1, ZR_MTL_ARCHIVE_MISS = 2, ZR_MTL_ARCHIVE_CORRUPT = 3 };
enum { ZR_MTL_ARCHIVE_MAX = 32 << 20 };
// Where the library came from (metal.zig `Prep.Library`). SOURCE: no prebuilt library given, the MSL is compiled. PREBUILT: the given
// metallib was loaded (newLibraryWithData), no MSL compile. CORRUPT and STALE are decided by the caller (metallib.zig `check`: a malformed
// container, or one of other MSL) and passed in with no library; LOAD_FAILED is decided here (Metal refused the metallib, it lacks vs, ps
// or halve, or a function of it did not specialize or a pipeline of it was refused: then the prep starts again, once, from the MSL compile,
// with the source library's archive file). Each of the three is a fallback: the MSL is compiled instead.
enum { ZR_MTL_LIBRARY_SOURCE = 0, ZR_MTL_LIBRARY_PREBUILT = 1, ZR_MTL_LIBRARY_CORRUPT = 2, ZR_MTL_LIBRARY_STALE = 3, ZR_MTL_LIBRARY_LOAD_FAILED = 4 };
typedef struct zr_mtl_prep_info {
    uint32_t state;      // ZR_MTL_PREP_*
    int32_t status;      // ZR_MTL_* of the failure (0 unless FAILED)
    uint32_t archive;    // ZR_MTL_ARCHIVE_*: how the general pipeline was found
    uint32_t library;    // ZR_MTL_LIBRARY_*: where the library came from
    uint64_t library_ns; // the prebuilt library's load, or newLibraryWithSource as its completion handler saw it (after a fallback: both)
    uint64_t pipeline_ns;// vs/ps functions (ps specialized) + general render + halve pipelines (archive lookup or compile) of the final library
    uint64_t ready_ns;   // from zr_mtl_prepare to the state change
    uint64_t archive_bytes; // size of the archive file as loaded (0: none)
} zr_mtl_prep_info;
// `lib` (lib_len bytes, copied before the call returns; NULL with 0: none) is a metallib compiled from exactly `msl`, which the caller has
// checked; it is loaded instead of compiling `msl`, and `msl` is compiled when Metal refuses it. `lib_state` is ZR_MTL_LIBRARY_PREBUILT
// with a lib, else SOURCE, CORRUPT or STALE (what the caller found; reported in the info).
int zr_mtl_prepare(const char *msl, size_t msl_len, const uint8_t *lib, size_t lib_len, uint32_t lib_state, const char *cache_dir,
                   void (*done)(void *), void *user, zr_mtl_prep **out);
// Test seam: zr_mtl_prepare whose background start waits until zr_mtl_prep_unhold (or release), so a test sees PENDING without racing
// the compile. zr_mtl_prep_unhold is idempotent and a no-op on a prep that is not held.
int zr_mtl_prepare_held(const char *msl, size_t msl_len, const uint8_t *lib, size_t lib_len, uint32_t lib_state, const char *cache_dir,
                        void (*done)(void *), void *user, zr_mtl_prep **out);
// Zero-copy embedded shader preparation: creates MTLDevice, validates the embedded ZRMTLLB container SHA-256,
// and loads the prebuilt metallib directly from static .rodata on the background queue.
// When defer_archive != 0 and the prebuilt metallib loads, opening the binary archive is deferred until a
// specialized pipeline or compute kernel actually requests it.
int zr_mtl_prepare_embedded(const char *cache_dir, int held, int defer_archive, zr_mtl_prep **out);
// Test seam: the library's function names, sorted, each followed by '\n', into out (at most cap bytes, whole names only); returns the bytes
// written. 0 while PENDING or after FAILED.
size_t zr_mtl_prep_function_names(zr_mtl_prep *prep, char *out, size_t cap);
void zr_mtl_prep_unhold(zr_mtl_prep *prep);
// Waits at most timeout_ms for the state to leave PENDING; returns the state.
int zr_mtl_prep_wait(zr_mtl_prep *prep, uint32_t timeout_ms);
// Returns the MTLDevice (`id<MTLDevice>`) chosen synchronously when prep started, or NULL if none.
void *zr_mtl_prep_device(zr_mtl_prep *prep);
// Fills *info; on FAILED the message is copied to err.
void zr_mtl_prep_info_get(zr_mtl_prep *prep, zr_mtl_prep_info *info, char *err, size_t err_cap);
#ifdef ZR_TEST_HOOKS
// Tests: parks the prep's archive now (saved first), as an idle period without pipeline builds would; 1 when parked afterwards. And whether
// it is parked (a later pipeline build opens it again from its file).
int zr_mtl_test_prep_park(zr_mtl_prep *prep);
int zr_mtl_test_prep_parked(zr_mtl_prep *prep);
#endif
// Writes the archive now if it has unsaved pipelines (normally done in the background). Waits for it.
void zr_mtl_prep_flush(zr_mtl_prep *prep);
void zr_mtl_prep_release(zr_mtl_prep *prep);

// Creates a context with an offscreen target of w x h pixels and the vertex function `vs` and
// fragment function `ps` of `msl` (UTF-8, msl_len bytes, not retained). With a `prep` (made from the same msl) the context takes its
// device, library and pipelines: ZR_MTL_BUSY while it is PENDING, its failure status when FAILED. Without one the call prepares from
// `msl` alone (no archive, no prebuilt library; metal.zig always passes a prep) and waits, up to 120 s. A frame holds up to max_instances
// instances (each of the ZR_MTL_FRAMES instance buffers starts small and grows on demand up to
// max_instances * stride bytes). On failure *out is NULL and err (NUL-terminated, truncated to err_cap) says why.
int zr_mtl_create(const char *msl, size_t msl_len, zr_mtl_prep *prep, uint32_t w, uint32_t h, uint32_t stride,
                  uint32_t max_instances, zr_mtl **out, char *err, size_t err_cap);

// The pclass bit of the backdrop-replace composite (render/batch.zig class_replace = 1 << 8).
#define ZR_CLASS_REPLACE 256u

// A draw of `count` instances starting at instance `first`, scissored to the
// pixel rect x, y, w, h (must lie inside the target).
typedef struct {
    uint32_t first, count, x, y, w, h;
    // Pipeline class (render/batch.zig class_*): bit 31 set = specialized, bits 0..5 the shader paths the batch uses, bit 6 drawn without blending (an opaque core), bit 7 pictures, bit 8 the backdrop-replace composite (ZR_CLASS_REPLACE: dual-source `ps_replace`); 0 = general.
    uint32_t pclass;
    // 1 + the index in the frame's `images` of the picture the batch's image instances sample, 0 for none (G0b), and 1 + the deepest mip
    // level any of its draws samples (the levels the context must have made for the picture).
    uint32_t image, levels;
} zr_mtl_batch;

// A picture an image instance draws (G0b). `key` names it for the context's texture cache: a picture's key is never reused for another
// picture. `pixels` (w * h pixels of `format`, rows tight: ZR_MTL_IMAGE_RGBA8 premultiplied, 4 bytes, or ZR_MTL_IMAGE_R8, one byte of
// coverage that the shader reads as RGBA (0, 0, 0, coverage); every level of a picture has its format; any other format is refused like a
// side over the limit) is read only when the cache has no texture for the key yet, during the
// zr_mtl_render* call that first draws it; it is not retained. The context makes the textures of a key at its first draw, shared by every surface:
// level 0 from the pixels, and each further level a texture of its own, half the size of the one before rounded up (the odd last row and column
// counted twice), made by the GPU (a compute kernel, `halve`, with integer ceiling rounding) when a batch first samples it (`zr_mtl_batch.levels`);
// a picture unused for ZR_MTL_IMAGE_IDLE_FRAMES frames (one frame = one zr_mtl_render* call on any surface of the context),
// or the least recently used ones while the textures pass ZR_MTL_IMAGE_BUDGET bytes, are dropped (frames in flight keep theirs), and so is every
// picture named to zr_mtl_image_forget / zr_mtl_image_retain_only (a freed resource gives its GPU memory back without a frame).
// A side over ZR_MTL_IMAGE_MAX_SIDE is refused (no texture, the batch is undrawn and counted in `failed`).
//
// Per-frame upload budget: a frame starts texture work for a picture (the level 0 upload, the levels the GPU makes) only while it has made
// fewer than ZR_MTL_IMAGE_FRAME_BUDGET bytes of texture; the picture that starts under it is made whole, so one larger than the budget
// still uploads, alone. The others are skipped in this frame (their batches undrawn, counted in `deferred` / `last_deferred`) and made in
// later frames: the caller keeps the window dirty while `last_deferred` is not 0.
//
// Levels the GPU makes (the compute pass) exist only if the command buffer completes. If the frame cannot be encoded the levels it added are
// taken off again (`rolled_back`), and the pictures of a command buffer that completes with an error are dropped at the context's next frame
// (`dropped`, `frame_failures`): both are made again from the pixels.
typedef struct {
    uint64_t key;
    uint32_t w, h;
    const uint8_t *pixels;
    uint32_t format, reserved; // ZR_MTL_IMAGE_RGBA8 / ZR_MTL_IMAGE_R8 (render/ops.zig ImageFormat); reserved 0
} zr_mtl_image;

// A picture that is a texture already (a camera, a video): `pixels` is a `zr_mtl_live *`, `reserved` a number that changes with each picture of the
// key. Nothing is copied and no smaller level is made. The context retains both objects until the GPU is done with them, so the texture may be one
// of a `CVMetalTextureCache` with its `CVMetalTexture` as the owner.
typedef struct {
    void *texture;  // id<MTLTexture>
    void *owner;    // an object that keeps the memory of the texture, or NULL
} zr_mtl_live;

enum { ZR_MTL_IMAGE_RGBA8 = 0, ZR_MTL_IMAGE_R8 = 1, ZR_MTL_IMAGE_LIVE = 2 };
enum { ZR_MTL_IMAGE_PINNED = 1 }; // bit 0 of zr_mtl_image.reserved when format != ZR_MTL_IMAGE_LIVE
uint32_t zr_mtl_image_take_uploaded(zr_mtl *ctx, uint64_t *out, uint32_t cap);

enum { ZR_MTL_IMAGE_IDLE_FRAMES = 120, ZR_MTL_IMAGE_MAX_SIDE = 8192 };
#define ZR_MTL_IMAGE_BUDGET (96ull << 20)
#define ZR_MTL_IMAGE_FRAME_BUDGET (16ull << 20)

// Counters of the picture texture cache (since the context was created).
typedef struct {
    uint64_t textures;       // pictures live now
    uint64_t bytes;          // GPU bytes of the levels made of the live pictures
    uint64_t uploads;        // pictures created (level 0 uploaded)
    uint64_t upload_bytes;   // pixel bytes copied to the GPU for them
    uint64_t evictions;      // pictures dropped by the LRU rules
    uint64_t failed;         // batches left undrawn because a picture's textures could not be made
    uint64_t hits;           // lookups answered by a live picture
    uint64_t frames;         // zr_mtl_render* calls counted for the idle rule
    uint64_t levels;         // mip levels made by the GPU (level 0 is the upload)
    uint64_t deferred;       // batches left undrawn because the frame's upload budget was spent (all frames)
    uint64_t last_deferred;  // the same in the last frame: not 0 means a picture is still waiting for a later frame
    uint64_t forgotten;      // pictures dropped by zr_mtl_image_forget / zr_mtl_image_retain_only
    uint64_t rolled_back;    // pictures whose levels were taken off because the frame could not be encoded
    uint64_t dropped;        // pictures dropped because their command buffer failed
    uint64_t frame_failures; // command buffers that added levels and then failed
} zr_mtl_image_stats;
void zr_mtl_image_stats_get(zr_mtl *ctx, zr_mtl_image_stats *out);
// The FX6a scratch the context budget counts (every surface and slot; the canvas, target-sized, is not counted). Owner (render) thread.
typedef struct {
    uint64_t bytes;            // counted now: each texture's device allocation (its allocatedSize, or its texel bytes when larger)
    uint64_t cap;              // the context budget
    uint64_t peak;             // the most counted at once since the context was made
    uint64_t allocated;        // the allocatedSize Metal reports for the counted textures the surfaces hold now
    uint64_t evictions;        // completed slots let go to make room for another frame
    uint64_t busy_frames;      // frames put off (ZR_MTL_BUSY) while frames in flight held the budget
    uint64_t device_allocated; // MTLDevice currentAllocatedSize: everything the process allocated on the device
    uint64_t allocations;      // scratch textures made (newTexture: counted ones and canvases) since the context was made
    uint64_t canvas;           // the allocatedSize of the canvases the surfaces hold now (not counted: at most one per slot of a surface, target-sized)
    uint64_t taken;            // textures a frame took from a completed slot of its own surface instead of making one, since the context was made
    uint64_t released;         // times a surface let go of all its scratch (canvas included) after FX6A_IDLE_FRAMES frames without effects
    uint64_t released_idle;    // times a surface let go of all its scratch when its window went idle (zr_mtl_surface_fx6a_idle)
    uint64_t kept;             // backdrop layers (a material or a shade) a frame published again without their passes: their inputs repeated
} zr_mtl_fx6a_stats;
void zr_mtl_fx6a_stats_get(zr_mtl *ctx, zr_mtl_fx6a_stats *out);
// One surface's (one window's) FX6a scratch now, and its share of the counters since it was made. Any thread (reads under the context's fx6a_lock).
typedef struct {
    uint64_t bytes;         // held now: the counted scratch (as zr_mtl_fx6a_stats.bytes counts it) plus the canvases' allocatedSize
    uint64_t canvas;        // of which canvases (allocatedSize)
    uint64_t textures;      // scratch textures held now, canvases included, every slot
    uint64_t allocations;   // scratch textures made by this surface
    uint64_t released;      // times it let go of all its scratch after FX6A_IDLE_FRAMES frames without effects
    uint64_t released_idle; // times it let go of all its scratch when its window went idle
} zr_mtl_surface_fx6a_stats;
void zr_mtl_surface_fx6a_stats_get(zr_mtl_surface *surface, zr_mtl_surface_fx6a_stats *out);
// The surface's window went idle (its display link stopped: nothing more is drawn until something changes). When the last frame committed carried
// no effects, the surface lets go of its FX6a scratch, canvas included, without waiting for the ring of frames without effects (`fx6a_idle_frame`).
// Owner (render) thread of the surface. ZR_MTL_OK: let go, or nothing to let go (the last frame carried effects, or nothing is held).
// ZR_MTL_BUSY: an FX6a frame of the surface is in flight; nothing is let go, and `ready(user)` (when not NULL) is called once, on a Metal
// completion thread under the surface's lock, when the last of them completes: it must not block, and only schedules another call of this on
// the owner thread. A new call replaces a pending `ready`; zr_mtl_surface_destroy clears it.
int zr_mtl_surface_fx6a_idle(zr_mtl_surface *surface, void (*ready)(void *), void *user);
// Replaces the byte budget, the idle-frame limit and the per-frame upload budget of the cache (0 keeps the current value).
void zr_mtl_image_limits(zr_mtl *ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes);
// Drops the textures of the pictures with these keys (unknown keys are ignored). Any thread; a frame being encoded on another thread finishes
// first. Command buffers in flight keep their references.
void zr_mtl_image_forget(zr_mtl *ctx, const uint64_t *keys, uint32_t n);
// Drops every picture whose key is not among `keys`: the way back to the live set when more pictures were freed than a caller could list.
void zr_mtl_image_retain_only(zr_mtl *ctx, const uint64_t *keys, uint32_t n);
// Updates a cached picture's level 0 in place when cached with matching size/format and no async frame is in flight, invalidating mip levels 1.. for GPU regeneration.
// Drops the cached key if size/format changed or an async frame is in flight so the next draw uploads fresh. Returns 1 if updated in place, 0 otherwise.
int zr_mtl_image_update(zr_mtl *ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format, const uint8_t *pixels, size_t len);
// Tests (compiled only with ZR_TEST_HOOKS, i.e. `-Dtest-hooks=true` and the test/bench modules; the shipped dylib has no such symbol): one-shot failures of the next frame that has something to fail (ZR_MTL_FAULT_*; a mask replaces the pending one, 0 clears it).
enum {
    ZR_MTL_FAULT_COMPUTE_ENCODER = 1, // the next compute pass has no encoder (the levels it would fill are rolled back)
    ZR_MTL_FAULT_RENDER_ENCODER = 2,  // the next frame that added levels has no render encoder (ZR_MTL_RESOURCE; the levels are rolled back)
    ZR_MTL_FAULT_COMPLETION = 4,      // the next frame that added levels completes "with an error" (its pictures are dropped)
    ZR_MTL_FAULT_COMMAND_BUFFER = 16, // the next frame (picture uploads or not) counts as a command buffer that completed with an error (zr_mtl_stats.gpu_errors)
};
void zr_mtl_image_fault(zr_mtl *ctx, uint32_t mask);
#ifdef ZR_TEST_HOOKS
__attribute__((visibility("hidden"))) int zr_mtl_test_render_half(zr_mtl_surface *surface, uint32_t w, uint32_t h,
    const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches, uint16_t *out, size_t components);
#endif

// Pipelines: variants of the fragment function specialized by batch class (zr_mtl_batch.pclass) are built in the
// background (a first set from the first frame that needs one); a frame draws with the general pipeline, same pixels, until one is ready, and
// forever with it if a build fails. Test hooks: `sync` builds a variant at its first use, `fail_mask` (bit m = the class with
// bits m & 63) makes those builds fail; _wait returns when the queued builds are done; _stats counts builds, failures and the
// batches drawn with the general pipeline for want of a specialized one.
void zr_mtl_pipelines_configure(zr_mtl *ctx, int sync, uint64_t fail_mask);
void zr_mtl_pipelines_wait(zr_mtl *ctx);
void zr_mtl_pipeline_stats(zr_mtl *ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks);

// The MTLDevice (not retained; valid until zr_mtl_destroy), for CAMetalLayer.device.
void *zr_mtl_device(zr_mtl *ctx);

// Surfaces (W0a). A context has a main surface (made by zr_mtl_create, w x h; borrowed, goes with the context) and any
// number of created ones, one per window. A surface has its own ZR_MTL_FRAMES instance buffers, semaphore, next_slot /
// last_slot ring and presented statistics; nothing but the context's device, queue, pipeline and atlas textures is shared.
// Atlas replacement (zr_mtl_set_atlas / zr_mtl_update_atlas) is safe with frames in flight on every surface: a replaced
// texture stays alive for the command buffers that bound it. The context is used from one thread at a time (surfaces
// too, each by one thread at a time); completion handlers touch only a surface's atomics and semaphore.
zr_mtl_surface *zr_mtl_main_surface(zr_mtl *ctx);
// A surface with an offscreen target of w x h (1..16384; window surfaces pass 1 x 1 and only use zr_mtl_present).
int zr_mtl_surface_create(zr_mtl *ctx, uint32_t w, uint32_t h, zr_mtl_surface **out, char *err, size_t err_cap);
// Waits (bounded, ~2 s) for the surface's frames in flight, then releases it. NULL and the main surface are ignored.
void zr_mtl_surface_destroy(zr_mtl_surface *surface);
// Tests: armed, every frame committed on the surface is held on the GPU (it waits for a shared event) until the gate is released
// (armed = 0), which signals it; frames committed while armed are therefore provably in flight, whatever the GPU's speed. ZR_MTL_INVALID if
// already armed. A surface destroyed while armed releases the gate first.
int zr_mtl_surface_gate(zr_mtl_surface *surface, int armed);
// 0 once none of the surface's frames is in flight, ZR_MTL_BUSY when they are still after timeout_ms.
int zr_mtl_surface_wait_idle(zr_mtl_surface *surface, uint32_t timeout_ms);
// Calls fn(user) from the thread that completes each frame committed on the surface after this returns (the Metal completion thread, not the caller's),
// so an owner thread that does not block on the GPU is woken when a frame is done. fn must not block. Passing fn = NULL clears it, and when this returns
// no call is running or will start: clear it before the surface or `user` goes. The state is per surface.
void zr_mtl_surface_notify(zr_mtl_surface *surface, void (*fn)(void *), void *user);
// Whether a presented time was measured (EXACT: Metal's presented handler, or a window system report that measures it) or estimated
// (core/presentation.zig Timing; the values are its).
enum { ZR_MTL_TIMING_EXACT = 0, ZR_MTL_TIMING_ESTIMATED = 1 };
// The stale detector's atomics: count all valid presentations, publish the newest presented commit sequence, its timestamp and that report's timing
// (ZR_MTL_TIMING_*), and count GPU completions and invalid callbacks.
// All pointers must remain valid until cleared together with NULL. Once clear returns no callback can touch them.
void zr_mtl_surface_set_present_sink(zr_mtl_surface *surface, uint32_t *sink, uint64_t *seq, uint64_t *time_ns, uint32_t *timing, uint32_t *completed,
                                     uint32_t *invalid);
// Every presentation report of the surface's layer frames, from the Metal thread that reports it: the frame's commit sequence, Metal's presented
// time (0: Metal reported the drawable as not presented, e.g. presented while its window was not on screen, or replaced before it was shown) and the
// surface's committed count at the report (`committed == cseq + 1`: the newest committed frame). Called under the surface's lock, in report order;
// it must not block. NULL clears it, and once this returns no call is running or will start: clear it before `user` goes.
typedef void (*zr_mtl_present_hook)(void *user, uint32_t cseq, uint64_t presented_ns, uint32_t committed);
void zr_mtl_surface_set_present_hook(zr_mtl_surface *surface, zr_mtl_present_hook hook, void *user);
// Effect programs (CE3, docs/decisions/custom-effects.md): a reflected binding of an effect's fragment function. `type` is one of the
// ZR_MTL_BINDING_* values below; `name` is the MSL name, NUL-terminated (cut at 63 bytes).
enum { ZR_MTL_BINDING_BUFFER = 0, ZR_MTL_BINDING_TEXTURE = 1, ZR_MTL_BINDING_SAMPLER = 2, ZR_MTL_BINDING_OTHER = 3 };
// `size` is the bytes the function reads from a buffer binding (0 for the others).
typedef struct { uint32_t type; uint32_t index; uint32_t size; char name[64]; } zr_mtl_effect_binding;
enum { ZR_MTL_EFFECT_MAX_BINDINGS = 8 };
// Compiles `msl` (one fragment entry point) on the context's device, pipelines it with the shipped vertex stage and returns its fragment bindings
// in `out` (`cap` entries; `count` is the number the function has, also when it exceeds `cap`, which is ZR_MTL_LIMIT). `compile_ns` is the MSL
// `library_ns` is the MSL compile (newLibraryWithSource) and `pipeline_ns` the pipeline state with the vertex stage, timed apart: the archive
// decision reads both. Blocking; for tests and the program create path (never the frame path). ZR_MTL_COMPILE with `err` on refused MSL.
int zr_mtl_effect_reflect(zr_mtl *ctx, const char *msl, size_t len, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count, uint64_t *library_ns,
                          uint64_t *pipeline_ns, char *err, size_t err_cap);
// Releases a pipeline a compile returned (zr_mtl_effect_done's `pipeline`). NULL is a no-op.
// The pipeline of a prebuilt effect metallib (CE7-2: a built-in package's MSL compiled at build time, found by its hash), built synchronously on
// the caller's thread: `newLibraryWithData` of `lib` (which must outlive the call; the embedded container is static), then the same pipeline and
// reflection as the source path. `pipeline` receives a retained pipeline state on ZR_MTL_OK.
int zr_mtl_effect_build_prebuilt(zr_mtl *ctx, const uint8_t *lib, size_t len, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count,
                                 uint64_t *library_ns, uint64_t *pipeline_ns, void **pipeline, char *err, size_t err_cap);
void zr_mtl_effect_pipeline_release(void *pipeline);
// Asynchronous compile of an effect's MSL (the same build as zr_mtl_effect_reflect) on a queue of at most 4 concurrent compiles. `done` runs once
// on a compile thread, with the status (ZR_MTL_OK or the reflect statuses), the retained pipeline (ZR_MTL_OK only; the callee owns it), the reflected
// bindings (`count` may exceed ZR_MTL_EFFECT_MAX_BINDINGS: the caller refuses it), the compile time and the message. It must not block on this device.
typedef void (*zr_mtl_effect_done)(void *user, int status, void *pipeline, const zr_mtl_effect_binding *bindings, uint32_t count, uint64_t library_ns,
                                   uint64_t pipeline_ns, const char *err);
int zr_mtl_effect_compile_async(zr_mtl *ctx, const char *msl, size_t len, zr_mtl_effect_done done, void *user);
// The prebuilt build of zr_mtl_effect_build_prebuilt on the same compile queue (CE7-2 prewarm: never the frame path). `lib` must outlive the build
// (the embedded container is static). `done` as for zr_mtl_effect_compile_async; zr_mtl_effect_drain waits for it too.
int zr_mtl_effect_prebuilt_async(zr_mtl *ctx, const uint8_t *lib, size_t len, zr_mtl_effect_done done, void *user);
// Takes one more reference to a pipeline a build returned (released with zr_mtl_effect_pipeline_release). NULL is a no-op.
void zr_mtl_effect_pipeline_retain(void *pipeline);
// Waits until every compile reported by zr_mtl_effect_compile_async has called its `done` (teardown and tests).
void zr_mtl_effect_drain(zr_mtl *ctx);
// Counts custom effect pipeline binary archive lookups on this context: hits, misses (archive present, cold build succeeded), and inserts.
void zr_mtl_effect_archive_stats(zr_mtl *ctx, uint32_t *hits, uint32_t *misses, uint32_t *inserts);
#ifdef ZR_TEST_HOOKS
// Tests: the size and field offsets of the FX6a kernels' argument struct (metal_fx6a.inc FX6aArgs), compared with gpu/shader_layout.zig.
__attribute__((visibility("hidden"))) void zr_mtl_test_fx6a_args_layout(uint32_t out[11]);
#endif
// A presentation report from outside the Metal handler (gpu/contract.zig `Surface.notePresented`; tests drive the handler's bookkeeping with
// it): the frame committed with sequence `seq` was presented at `ts` (absolute ns, now_ns() base) with `timing` (ZR_MTL_TIMING_*), or not
// presented (ts = 0). The same bookkeeping as the presented handler: statistics, metrics ring, sink and hook. Any thread.
void zr_mtl_surface_note_presented(zr_mtl_surface *surface, uint32_t seq, uint64_t ts, uint32_t timing);
// The timing of the surface's newest presented report since the last zr_mtl_reset_stats: 1 + ZR_MTL_TIMING_*, or 0 while there is none. Any thread.
uint32_t zr_mtl_surface_present_timing(zr_mtl_surface *surface);
// The window's pre-commit hook (gpu/types.zig CommitHook, CommitPhase): called on the presenting thread with BEFORE immediately before a
// frame's drawable is presented, then COMMITTED right after it was (or ABORTED when the present failed after BEFORE: the frame is then
// reported not presented), with the frame's commit sequence and the drawable's pixel size. A frame refused before that calls none. Must not block.
enum { ZR_MTL_COMMIT_BEFORE = 0, ZR_MTL_COMMIT_COMMITTED = 1, ZR_MTL_COMMIT_ABORTED = 2 };
typedef void (*zr_mtl_commit_hook)(void *user, uint32_t cseq, uint32_t phase, uint32_t w, uint32_t h);
// Binds the surface to `layer` (a CAMetalLayer whose device is the context's), retained until zr_mtl_surface_unbind (or the surface's destroy),
// with the pre-commit hook (NULL: none). ZR_MTL_INVALID when the surface is already bound, `layer` is NULL or its device is not the
// context's. Owner thread.
// Another number whenever the layer may no longer show the last presented frame (bound, format changed, a frame failed on the GPU);
// 0 when no layer is bound or a picture of the last frame was put off.
uint64_t zr_mtl_surface_shown_state(zr_mtl_surface *surface);
// Owner thread: resets transient presentation state (stale composition planes, kept backdrop layers, folded-frame timer) after wake/invalidation.
void zr_mtl_surface_reset(zr_mtl_surface *surface);
// Any thread: returns 1 if MTLDeviceWasRemovedNotification fired for this context's device, else 0.
int zr_mtl_device_lost(zr_mtl *ctx);
int zr_mtl_surface_bind(zr_mtl_surface *surface, void *layer, zr_mtl_commit_hook pre_commit, void *user);
// Releases the test frame gate (zr_mtl_surface_gate), waits (bounded, 2 s) for the surface's frames in flight, then lets go of the bound layer and
// the hook: once this returns, no present reaches the layer and the hook is not called again (drawables Metal still holds keep their own
// reference to the layer, so letting go after a timed-out wait is safe on Metal). 0 when the wait reached idle (or nothing was bound), -1 when
// it timed out. Idempotent. Owner thread.
int zr_mtl_surface_unbind(zr_mtl_surface *surface);
#ifdef ZR_TEST_HOOKS
// Tests: the bound layer (NULL when none).
void *zr_mtl_test_surface_bound(zr_mtl_surface *surface);
// Tests: the next present that reaches its commit fails right after the BEFORE call of the pre-commit hook (the drawable is not presented,
// the frame is reported not presented, the hook gets ABORTED and the present returns ZR_MTL_FRAME): the path a failed window-system commit takes.
void zr_mtl_test_fail_commit(zr_mtl_surface *surface);
// Tests: a CAMetalLayer whose device is not the context's (none), for the bind refusal. Release with zr_mtl_layer_destroy.
void *zr_mtl_test_layer_foreign(uint32_t w, uint32_t h);
// Tests: a weak reference to `object` (an Objective-C object such as a layer); alive answers whether it still exists, after committing Core
// Animation's implicit transaction (which holds the layers it changed). Free with zr_mtl_test_weak_free.
void *zr_mtl_test_weak_new(void *object);
int zr_mtl_test_weak_alive(void *probe);
void zr_mtl_test_weak_free(void *probe);
#endif

// Recreates the offscreen target at w x h (1..16384) when the size differs. Waits for the surface's frames in flight first.
int zr_mtl_resize_target(zr_mtl_surface *surface, uint32_t w, uint32_t h, char *err, size_t err_cap);

// Replaces an atlas texture: which = 0 mask (R8, w*h bytes), 1 color (RGBA8
// premultiplied, w*h*4 bytes). pixels are copied before return. Until set, the
// atlas is a 1x1 empty texture. Sizes 1..16384.
int zr_mtl_set_atlas(zr_mtl *ctx, uint32_t which, uint32_t w, uint32_t h, const uint8_t *pixels, size_t len,
                     char *err, size_t err_cap);

// An atlas set (LX9a, the chrome kit's borrowed device; gpu/contract.zig `atlas` group): a second pair of glyph atlas textures of the
// same context, 1x1 and empty when made. `zr_mtl_atlas_set_swap` exchanges the context's current pair with the set's (a second swap
// restores them): every atlas upload and every frame encoded in between uses the set's pair, frames already encoded keep the textures
// their command buffers retain. Owner thread, like every atlas call. `zr_mtl_atlas_set_destroy` swaps back first when the set is in,
// then releases its pair (a frame in flight keeps what it retained); NULL is a no-op.
typedef struct zr_mtl_atlas_set zr_mtl_atlas_set;
int zr_mtl_atlas_set_create(zr_mtl *ctx, zr_mtl_atlas_set **out, char *err, size_t err_cap);
void zr_mtl_atlas_set_swap(zr_mtl *ctx, zr_mtl_atlas_set *set);
void zr_mtl_atlas_set_destroy(zr_mtl *ctx, zr_mtl_atlas_set *set);

// Uploads part of an atlas: the texels x, y, w, h that glyphs were added to or reclaimed at since the last upload. `pixels` is the
// whole atlas (full_w x full_h texels, rows tightly packed, as for zr_mtl_set_atlas); the rectangle is staged in a shared buffer and
// copied into the texture by a blit on the context's queue, committed before return and not waited for. The copy is ordered after
// every frame already submitted (they may sample the texels it rewrites, and keep the values they read) and before every frame after.
// `replace` = 1 creates a new texture with the whole atlas; `replace` = 2 marks an in-place shelf reclaim overwriting existing texels
// (bumping `atlas_gen`); `replace` = 0 appends into untouched cells without invalidating kept FX6a layers over prior glyphs.
int zr_mtl_update_atlas(zr_mtl *ctx, uint32_t which, uint32_t full_w, uint32_t full_h, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h, int replace, const uint8_t *pixels, size_t len, char *err, size_t err_cap);

// Draws `count` instances (count * stride bytes, copied before return) as one
// instanced triangle strip quad each, grouped into `nbatches` scissored draws,
// into the target, cleared to clear_rgba (premultiplied, 0..1), commits and
// waits for completion. Batches must lie inside [0, count) and the target. *encode_ns is
// the CPU time from the start of the call until commit; *gpu_ns the command buffer's
// GPUEndTime - GPUStartTime. Both may be NULL.
int zr_mtl_render(zr_mtl_surface *surface, const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                  const zr_mtl_image *images, uint32_t nimages,
                  const float clear_rgba[4], uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap);
// As zr_mtl_render but returns after commit; wait for the result with zr_mtl_surface_wait_idle, then zr_mtl_readback.
int zr_mtl_render_async(zr_mtl_surface *surface, const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                        const zr_mtl_image *images, uint32_t nimages,
                        const float clear_rgba[4], char *err, size_t err_cap);

// An asynchronous SDR AppKit window without a pre-commit hook can publish a completed IOSurface, or (if opaque) translate
// proven reusable pixels, with estimated feedback on the display link. A busy plane pool returns ZR_MTL_BUSY.
// Otherwise draws like zr_mtl_render but into the next drawable of the bound layer (zr_mtl_surface_bind; BGRA8Unorm or the wide
// format, device = zr_mtl_device; ZR_MTL_INVALID when none is bound) at want_w x want_h (1..16384) and never waits for the GPU: with no
// frame slot free (ZR_MTL_FRAMES in flight), no drawable, or a layer whose drawableSize is not want_w x want_h (the window shim owns the
// drawable size: the window draws again once it follows) it returns ZR_MTL_BUSY and draws nothing. The pre-commit hook runs before and after
// the drawable is presented. `mode` is a ZR_MTL_PRESENT_*; TRANSACTION and CAPTURE wait (CAPTURE for
// completion, TRANSACTION for scheduling, at most ~50 ms for a free slot). In CAPTURE mode the drawable (*cw x *ch
// BGRA premultiplied) is copied to `capture` (capture_cap bytes, ZR_MTL_INVALID if too small). Batches must lie in
// the drawable. *encode_ns: CPU time of the call until commit.
int zr_mtl_present(zr_mtl_surface *surface, const void *instances, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                   const zr_mtl_image *images, uint32_t nimages, const float clear_rgba[4], uint32_t want_w, uint32_t want_h, uint32_t mode,
                   uint8_t *capture, size_t capture_cap, uint32_t *cw, uint32_t *ch, uint64_t *encode_ns, char *err, size_t err_cap);

// A CAMetalLayer that is not in any window (BGRA8Unorm, device = this context's, w x h drawables, readable), for tests
// and tools that exercise zr_mtl_present without a screen. Release with zr_mtl_layer_destroy.
void *zr_mtl_layer_create(zr_mtl *ctx, uint32_t w, uint32_t h);
void zr_mtl_layer_destroy(void *layer);

// The ring position (tests): the slot the next frame will use and the one the last committed frame used. A frame that
// fails after taking a slot gives it back without moving the ring.
void zr_mtl_slot_state(zr_mtl_surface *surface, uint32_t *next_slot, uint32_t *last_slot);

// Counters of layer frames (offscreen frames are not counted). Presented comes from the drawable's presented handler
// (a Metal thread): the time the frame reached the display, or the handler's own time when Metal reports none.
typedef struct {
    uint32_t committed, completed, presented;
    uint32_t gpu_errors;        // command buffers completed with an error since the surface was made (not reset by zr_mtl_reset_stats)
    uint64_t first_present_ns;  // since epoch_ns (zr_mtl_reset_stats); 0 until the first presented frame
    uint64_t last_gpu_ns;
    uint64_t last_present_ns;   // absolute, now_ns() base: when the last presented frame reached the display; 0 until one did
} zr_mtl_stats;
void zr_mtl_get_stats(zr_mtl_surface *surface, zr_mtl_stats *out);
// Owner thread. The device memory the surface holds: the bound layer's drawables (maximumDrawableCount x drawableSize x bytes per pixel), the
// offscreen target (allocatedSize) and the instance buffers (allocatedSize). Layout of gpu/types.zig `TargetBytes`.
typedef struct { uint64_t drawables, targets, instances; } zr_mtl_target_bytes;
void zr_mtl_surface_target_bytes(zr_mtl_surface *surface, zr_mtl_target_bytes *out);
// Presented time (absolute ns, now_ns() base) of the index-th presented frame since the last reset, 0 if none/out of the first ZR_PRESENT_RING.
enum { ZR_PRESENT_RING = 16384 };
uint64_t zr_mtl_presented_at(zr_mtl_surface *surface, uint32_t index);
// Always-on metrics (core/metrics.zig): the presentation with index `pidx` (presentation order since the last reset) as the commit sequence of its
// frame, its presented time (now_ns base) and that report's timing (ZR_MTL_TIMING_*). Returns 1 when that presentation is known, 0 when it is not
// yet, or has been overwritten (the ring holds the last ZR_METRIC_RING presentations). Any thread; the reader stops at the first presentation that
// is not known yet.
enum { ZR_METRIC_RING = 1024 };
int zr_mtl_presented_entry(zr_mtl_surface *surface, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing);
// Ns spent in the last `nextDrawable` on this surface.
uint64_t zr_mtl_last_drawable_ns(zr_mtl_surface *surface);
// Ns the last layer render of a CAPTURE frame spent waiting for the GPU and copying the drawable out; 0 when the last render was not a capture (or failed before the wait).
uint64_t zr_mtl_last_readback_ns(zr_mtl_surface *surface);
// GPU-complete time of the gidx-th completed layer frame, same commit sequence as its presentation. 1 when that completion is known.
int zr_mtl_gpu_entry(zr_mtl_surface *surface, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns);
uint32_t zr_mtl_gpu_count(zr_mtl_surface *surface);
// Zeroes the counters and sets the clock origin (now_ns() base: mach_absolute_time in ns = zrowui_clock_ns()).
void zr_mtl_reset_stats(zr_mtl_surface *surface, uint64_t epoch_ns);

// Copies the target as w*h*4 BGRA bytes (premultiplied) into out.
int zr_mtl_readback(zr_mtl_surface *surface, uint8_t *out, size_t out_len);
// Blits target into the cached linear shared buffer via a 1-shot command buffer and converts
// directly into `out` as opaque RGBA8 (`straight == 0`) or straight-alpha RGBA8 (`straight != 0`).
// Returns ZR_MTL_OK, ZR_MTL_ERR_NOT_OPAQUE, ZR_MTL_INVALID, ZR_MTL_RESOURCE, or ZR_MTL_FRAME.
int zr_mtl_readback_rgba(zr_mtl_surface *surface, uint8_t *out, size_t out_len, int straight);
// Single-command-buffer offscreen render + GPU blit into cached linear shared buffer +
// single-pass ARM64 NEON BGRA->RGBA conversion directly into `out_rgba`.
int zr_mtl_render_readback_rgba(zr_mtl_surface *surface, const void *instances, uint32_t count,
                                const zr_mtl_batch *batches, uint32_t nbatches,
                                const zr_mtl_image *images, uint32_t nimages,
                                const float clear_rgba[4], int straight,
                                uint8_t *out_rgba, size_t out_len,
                                uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap);

// Synchronous effect source compile (no shared slot contention).
int zr_mtl_effect_compile_sync(zr_mtl *ctx, const char *msl, size_t len, void **pipeline, char *err, size_t err_cap);
// Per-context async effect slots (owned by ZrMtl, released on zr_mtl_destroy).
int zr_mtl_effect_compile_slot(zr_mtl *ctx, uint32_t slot, const char *msl, size_t len);
int zr_mtl_effect_prebuilt_slot(zr_mtl *ctx, uint32_t slot, const uint8_t *lib, size_t len);
int zr_mtl_effect_take_slot(zr_mtl *ctx, uint32_t slot, int *out_status, void **out_pipeline,
                            zr_mtl_effect_binding *out_bindings, uint32_t cap, uint32_t *out_count,
                            uint64_t *out_lib_ns, uint64_t *out_pipe_ns, char *err, size_t err_cap);

// Plays `frames` through the choice between two planes and three, without a window. Returns how often the third was taken.
int zr_mtl_plane_pace(uint64_t period, uint64_t work, uint64_t give_back, uint32_t frames, uint32_t *out_late);
int64_t zr_mtl_damage_wrong_px(zr_mtl_surface *surface,
                               const void *prev_insts, uint32_t prev_count, const zr_mtl_batch *prev_batches, uint32_t prev_nbatches,
                               const void *curr_insts, uint32_t curr_count, const zr_mtl_batch *curr_batches, uint32_t curr_nbatches,
                               uint32_t w, uint32_t h);
int zr_mtl_damage_probe(zr_mtl_surface *surface,
                        const void *prev_insts, uint32_t prev_count, const zr_mtl_batch *prev_batches, uint32_t prev_nbatches,
                        const void *curr_insts, uint32_t curr_count, const zr_mtl_batch *curr_batches, uint32_t curr_nbatches,
                        uint32_t w, uint32_t h, int32_t *out_has_scroll, int32_t *out_dx, int32_t *out_dy, uint64_t *out_dirty_px);
int zr_mtl_damage_seq_step(zr_mtl_surface *surface,
                           const void *insts, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                           uint32_t w, uint32_t h, const float clear[4], int mode,
                           uint32_t *out_consec_full, uint32_t *out_full_probe_skip, int32_t *out_has_snapshot);
int zr_mtl_clear_rect_probe(zr_mtl_surface *surface, uint32_t w, uint32_t h,
                            const float clear[4], uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh,
                            uint8_t *out_rgba, size_t out_len);

// Waits (bounded, ~2 s) for the main surface's frames in flight, then releases the context; created surfaces keep it alive until
// they are destroyed. NULL is ignored; destroy each context once.
void zr_mtl_destroy(zr_mtl *ctx);
#endif
