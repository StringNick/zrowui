// D3D12 + DXGI + DirectComposition backend C ABI bridge for Blood (prefix zr_d3d12_*).
// Mirrors pkg/gpu_metal/c/metal_bridge.h and metal_offscreen.h status codes and struct layouts.
#ifndef ZROW_D3D12_BRIDGE_H
#define ZROW_D3D12_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

enum {
    ZR_D3D12_OK = 0,
    ZR_D3D12_NO_DEVICE = 1,
    ZR_D3D12_COMPILE = 2,
    ZR_D3D12_RESOURCE = 3,
    ZR_D3D12_INVALID = 4,
    ZR_D3D12_FRAME = 5,
    ZR_D3D12_BUSY = 6,
    ZR_D3D12_LIMIT = 7,
    ZR_D3D12_NO_MEMORY = 8,
    ZR_D3D12_UNAVAILABLE = 9,
    ZR_D3D12_ERR_NOT_OPAQUE = 10,
};

enum { ZR_D3D12_FRAMES = 3 };
enum { ZR_D3D12_MAX_EFFECTS = 64, ZR_D3D12_MAX_SHADES = 64, ZR_D3D12_INDICES = 4 * ZR_D3D12_MAX_EFFECTS + 1 };
enum { ZR_D3D12_PRESENT_ASYNC = 0, ZR_D3D12_PRESENT_TRANSACTION = 1, ZR_D3D12_PRESENT_CAPTURE = 2 };
enum { ZR_D3D12_PREP_PENDING = 0, ZR_D3D12_PREP_READY = 1, ZR_D3D12_PREP_FAILED = 2 };
enum { ZR_D3D12_ARCHIVE_NONE = 0, ZR_D3D12_ARCHIVE_HIT = 1, ZR_D3D12_ARCHIVE_MISS = 2, ZR_D3D12_ARCHIVE_CORRUPT = 3 };
enum {
    ZR_D3D12_LIBRARY_SOURCE = 0,
    ZR_D3D12_LIBRARY_PREBUILT = 1,
    ZR_D3D12_LIBRARY_CORRUPT = 2,
    ZR_D3D12_LIBRARY_STALE = 3,
    ZR_D3D12_LIBRARY_LOAD_FAILED = 4,
};
enum { ZR_D3D12_IMAGE_RGBA8 = 0, ZR_D3D12_IMAGE_R8 = 1 };
enum { ZR_D3D12_IMAGE_IDLE_FRAMES = 120, ZR_D3D12_IMAGE_MAX_SIDE = 8192 };
#define ZR_D3D12_IMAGE_BUDGET (96ull << 20)
#define ZR_D3D12_IMAGE_FRAME_BUDGET (16ull << 20)
#define ZR_D3D12_FX6A_CONTEXT_BYTES (64ull << 20)

enum { ZR_D3D12_STEP_NEED = 1, ZR_D3D12_STEP_DRAW = 2, ZR_D3D12_STEP_KERNEL = 3, ZR_D3D12_STEP_PUBLISH = 4, ZR_D3D12_STEP_PRESENT = 5, ZR_D3D12_STEP_SHADE = 6 };
enum { ZR_D3D12_PASS_DOWN = 1, ZR_D3D12_PASS_GAUSSIAN = 2 };
#define ZR_D3D12_SHADE_CONTENT_BLUR (1u << 3)
#define ZR_D3D12_CLASS_REPLACE 256u
#define ZR_D3D12_CLASS_OPAQUE 64u
#define ZR_D3D12_CLASS_PLAIN 512u
#define ZR_D3D12_SPEC_FLAG 0x80000000u

enum { ZR_D3D12_PLAN_NONE = 0, ZR_D3D12_PLAN_MALFORMED = 1, ZR_D3D12_PLAN_KERNEL = 2, ZR_D3D12_PLAN_SCRATCH = 3, ZR_D3D12_PLAN_SAMPLES = 4 };
enum { ZR_D3D12_COMMIT_BEFORE = 0, ZR_D3D12_COMMIT_COMMITTED = 1, ZR_D3D12_COMMIT_ABORTED = 2 };
enum { ZR_D3D12_TIMING_EXACT = 0, ZR_D3D12_TIMING_ESTIMATED = 1 };
enum { ZR_D3D12_BINDING_BUFFER = 0, ZR_D3D12_BINDING_TEXTURE = 1, ZR_D3D12_BINDING_SAMPLER = 2, ZR_D3D12_BINDING_OTHER = 3 };
enum { ZR_D3D12_EFFECT_MAX_BINDINGS = 8 };
enum { ZR_D3D12_PRESENT_RING = 16384, ZR_D3D12_METRIC_RING = 1024 };

typedef struct {
    uint32_t first, count, x, y, w, h;
    uint32_t pclass;
    uint32_t image, levels;
} zr_d3d12_batch;

typedef struct {
    uint64_t key;
    uint32_t w, h;
    uint64_t pixels;
    uint32_t format, reserved;
} zr_d3d12_image;

typedef struct {
    uint32_t first, end, image, kind;
    int32_t x, y;
    uint32_t w, h, downsample, radius;
    float sigma;
    uint32_t tint;
    uint32_t shade;
} zr_d3d12_effect;

typedef struct {
    uint32_t d, radius;
    float sigma;
    uint32_t vertical;
    int32_t x, y;
    uint32_t tint, rgba;
    int32_t dx, dy;
} zr_d3d12_args;

typedef struct {
    uint32_t kind, op, target, source, first, end, image, w, h, flag;
    zr_d3d12_args args;
} zr_d3d12_step;

typedef struct {
    uint64_t pipeline;
    uint64_t block;
    uint32_t words;
    float scale;
    float time;
    float local[2];
    float box[2];
    uint32_t images[2];
} zr_d3d12_shade;

typedef struct {
    uint64_t textures, bytes, uploads, upload_bytes, evictions, failed, hits, frames;
    uint64_t levels, deferred, last_deferred, forgotten, rolled_back, dropped, frame_failures;
} zr_d3d12_image_stats;

typedef struct {
    uint64_t bytes, cap, peak, allocated, evictions, busy_frames, device_allocated;
    uint64_t allocations, canvas, taken, released, released_idle, kept;
} zr_d3d12_fx6a_stats;

typedef struct {
    uint64_t bytes, canvas, textures, allocations, released, released_idle;
} zr_d3d12_surface_fx6a_stats;

typedef struct {
    uint64_t drawables, targets, instances;
} zr_d3d12_target_bytes;

typedef struct {
    uint32_t committed, completed, presented, gpu_errors;
    uint64_t first_present_ns, last_gpu_ns, last_present_ns;
} zr_d3d12_stats;

typedef struct {
    uint32_t type;
    uint32_t index;
    uint32_t size;
    char name[64];
} zr_d3d12_effect_binding;

typedef struct {
    uint32_t state;
    int32_t status;
    uint32_t archive;
    uint32_t library;
    uint64_t library_ns;
    uint64_t pipeline_ns;
    uint64_t ready_ns;
    uint64_t archive_bytes;
} zr_d3d12_prep_info;

typedef struct {
    uint32_t enabled;
    uint32_t archive;
    uint32_t hits;
    uint32_t misses;
    uint32_t stores;
    uint32_t errors;
    uint64_t bytes;
    uint64_t init_ns;
    uint64_t load_ns;
    uint64_t create_ns;
    uint64_t save_ns;
} zr_d3d12_pso_cache_stats;

typedef void (*zr_d3d12_commit_hook)(void *user, uint32_t cseq, uint32_t phase, uint32_t w, uint32_t h);

// Prep
int32_t zr_d3d12_b_prepare(const uint8_t *cache_dir, uint64_t cache_dir_len, int32_t held, uint64_t *out_prep);
void zr_d3d12_b_prep_unhold(uint64_t prep);
int32_t zr_d3d12_b_prep_wait(uint64_t prep, uint32_t timeout_ms);
void zr_d3d12_b_prep_info(uint64_t prep, uint32_t *out_state, int32_t *out_status, uint32_t *out_archive,
                          uint32_t *out_library, uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                          uint64_t *out_ready_ns, uint64_t *out_archive_bytes,
                          uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
uint64_t zr_d3d12_b_prep_function_names(uint64_t prep, uint8_t *out, uint64_t cap);
void zr_d3d12_b_prep_flush(uint64_t prep);
void zr_d3d12_b_prep_release(uint64_t prep);

// Background device prep (for CPU-first boot)
uint64_t zr_d3d12_b_bg_prep_start(const uint8_t *cache_dir, uint64_t cache_dir_len,
                                  uint32_t w, uint32_t h, uint32_t stride,
                                  uint32_t max_instances, uint64_t wake_fn);
int32_t zr_d3d12_b_bg_prep_poll(uint64_t job);
int32_t zr_d3d12_b_bg_prep_take(uint64_t job, uint64_t *out_ctx,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_d3d12_b_bg_prep_cancel(uint64_t job);
int32_t zr_d3d12_b_pipes_ready_for(uint64_t ctx, const void *batches, uint64_t nbatches,
                                   uint32_t has_effects, uint64_t wake_fn);

// Device / Context
int32_t zr_d3d12_b_create(uint64_t prep, uint32_t w, uint32_t h, uint32_t stride, uint32_t max_instances,
                          uint64_t *out_ctx, uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_d3d12_b_destroy(uint64_t ctx);
uint64_t zr_d3d12_b_device(uint64_t ctx);
int32_t zr_d3d12_b_device_lost(uint64_t ctx);
uint64_t zr_d3d12_b_main_surface(uint64_t ctx);
void zr_d3d12_b_pipelines_configure(uint64_t ctx, int32_t sync, uint64_t fail_mask);
void zr_d3d12_b_pipelines_wait(uint64_t ctx);
void zr_d3d12_b_pipeline_stats(uint64_t ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks);
void zr_d3d12_b_pso_cache_stats(uint64_t ctx, uint32_t *out_enabled, uint32_t *out_archive,
                                uint32_t *out_hits, uint32_t *out_misses, uint32_t *out_stores,
                                uint32_t *out_errors, uint64_t *out_bytes, uint64_t *out_init_ns,
                                uint64_t *out_load_ns, uint64_t *out_create_ns, uint64_t *out_save_ns);

// Atlas & images
int32_t zr_d3d12_b_set_atlas(uint64_t ctx, uint32_t which, uint32_t w, uint32_t h,
                             const uint8_t *pixels, uint64_t pixels_len,
                             uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_update_atlas(uint64_t ctx, uint32_t which, uint32_t full_w, uint32_t full_h,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h, int32_t replace,
                                const uint8_t *pixels, uint64_t pixels_len,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_atlas_set_create(uint64_t ctx, uint64_t *out_set,
                                    uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_d3d12_b_atlas_set_swap(uint64_t ctx, uint64_t set);
void zr_d3d12_b_atlas_set_destroy(uint64_t ctx, uint64_t set);
void zr_d3d12_b_image_stats(uint64_t ctx, void *out_120);
void zr_d3d12_b_fx6a_stats(uint64_t ctx, void *out_104);
void zr_d3d12_b_image_limits(uint64_t ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes);
void zr_d3d12_b_image_forget(uint64_t ctx, const uint64_t *keys, uint64_t n);
void zr_d3d12_b_image_retain_only(uint64_t ctx, const uint64_t *keys, uint64_t n);
int32_t zr_d3d12_b_image_update(uint64_t ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format,
                                const uint8_t *pixels, uint64_t pixels_len);

// Surface lifecycle, rendering & readback
int32_t zr_d3d12_b_surface_create(uint64_t ctx, uint32_t w, uint32_t h, uint64_t *out_surface,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_d3d12_b_surface_destroy(uint64_t surface);
int32_t zr_d3d12_b_resize_target(uint64_t surface, uint32_t w, uint32_t h,
                                 uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_surface_gate(uint64_t surface, int32_t armed);
int32_t zr_d3d12_b_surface_wait_idle(uint64_t surface, uint32_t timeout_ms);
int32_t zr_d3d12_b_surface_fx6a_idle(uint64_t surface);
void zr_d3d12_b_surface_fx6a_stats(uint64_t surface, void *out_48);
void zr_d3d12_b_surface_target_bytes(uint64_t surface, void *out_24);
void zr_d3d12_b_get_stats(uint64_t surface, void *out_40);
void zr_d3d12_b_slot_state(uint64_t surface, uint32_t *next_slot, uint32_t *last_slot);
void zr_d3d12_b_reset_stats(uint64_t surface, uint64_t epoch_ns);
uint64_t zr_d3d12_b_presented_at(uint64_t surface, uint32_t index);
int32_t zr_d3d12_b_presented_entry(uint64_t surface, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing);
uint64_t zr_d3d12_b_last_drawable_ns(uint64_t surface);
uint64_t zr_d3d12_b_last_readback_ns(uint64_t surface);
uint32_t zr_d3d12_b_gpu_count(uint64_t surface);
int32_t zr_d3d12_b_gpu_entry(uint64_t surface, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns);
void zr_d3d12_b_surface_note_presented(uint64_t surface, uint32_t seq, uint64_t ts, uint32_t timing);
uint32_t zr_d3d12_b_surface_present_timing(uint64_t surface);
int32_t zr_d3d12_b_surface_wide(uint64_t surface, int32_t on);
void zr_d3d12_b_surface_transparent(uint64_t surface, int32_t on);
uint64_t zr_d3d12_b_surface_shown_state(uint64_t surface);
void zr_d3d12_b_surface_reset(uint64_t surface);
int32_t zr_d3d12_b_surface_bind(uint64_t surface, uint64_t hwnd, int32_t transparent,
                                uint64_t pre_commit_fn, uint64_t user);
int32_t zr_d3d12_b_surface_unbind(uint64_t surface);

void zr_d3d12_b_surface_effects(uint64_t surface, const void *effects, uint64_t neffects, uint32_t pad,
                                const void *steps, uint64_t nsteps, uint32_t refusal,
                                const void *shades, uint64_t nshades);
int32_t zr_d3d12_b_render(uint64_t surface, const void *instances, uint64_t count,
                          const void *batches, uint64_t nbatches,
                          const void *images, uint64_t nimages,
                          float cr, float cg, float cb, float ca,
                          uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                          uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_render_async(uint64_t surface, const void *instances, uint64_t count,
                                const void *batches, uint64_t nbatches,
                                const void *images, uint64_t nimages,
                                float cr, float cg, float cb, float ca,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_present(uint64_t surface, const void *instances, uint64_t count,
                           const void *batches, uint64_t nbatches,
                           const void *images, uint64_t nimages,
                           float cr, float cg, float cb, float ca,
                           uint32_t want_w, uint32_t want_h, uint32_t mode,
                           uint8_t *capture, uint64_t capture_cap,
                           uint32_t *out_cw, uint32_t *out_ch, uint64_t *out_encode_ns,
                           uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_readback(uint64_t surface, uint8_t *out, uint64_t out_len);
int32_t zr_d3d12_b_readback_ptr(uint64_t surface, uint8_t *out, uint64_t out_len, int32_t straight);
int32_t zr_d3d12_b_render_readback_ptr(uint64_t surface, const void *instances, uint64_t count,
                                       const void *batches, uint64_t nbatches,
                                       const void *images, uint64_t nimages,
                                       float cr, float cg, float cb, float ca,
                                       int32_t straight, uint8_t *out, uint64_t out_len,
                                       uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                       uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_render_readback(uint64_t surface, const void *instances, uint64_t count,
                                   const void *batches, uint64_t nbatches,
                                   const void *images, uint64_t nimages,
                                   float cr, float cg, float cb, float ca,
                                   int32_t straight, uint8_t *out, uint64_t out_len,
                                   uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                   uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
uint64_t zr_d3d12_b_default_cache_dir(uint8_t *out, uint64_t cap);

// Effect programs
int32_t zr_d3d12_b_effect_reflect(uint64_t ctx, const uint8_t *hlsl, uint64_t hlsl_len,
                                  const uint8_t *entry, uint64_t entry_len,
                                  uint32_t *out_types, uint64_t out_types_len,
                                  uint32_t *out_indices, uint64_t out_indices_len,
                                  uint32_t *out_sizes, uint64_t out_sizes_len,
                                  uint32_t cap, uint32_t *out_count,
                                  uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_effect_compile_slot(uint64_t ctx, uint32_t slot,
                                       const uint8_t *hlsl, uint64_t hlsl_len,
                                       const uint8_t *entry, uint64_t entry_len);
int32_t zr_d3d12_b_effect_take_slot(uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                    uint32_t *out_types, uint64_t out_types_len,
                                    uint32_t *out_indices, uint64_t out_indices_len,
                                    uint32_t *out_sizes, uint64_t out_sizes_len,
                                    uint32_t cap, uint32_t *out_count,
                                    uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                    uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_d3d12_b_effect_take_slot_ctx(uint64_t ctx, uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                        uint32_t *out_types, uint64_t out_types_len,
                                        uint32_t *out_indices, uint64_t out_indices_len,
                                        uint32_t *out_sizes, uint64_t out_sizes_len,
                                        uint32_t cap, uint32_t *out_count,
                                        uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                        uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_d3d12_b_effect_pipeline_release(uint64_t pipeline);
void zr_d3d12_b_effect_pipeline_retain(uint64_t pipeline);
void zr_d3d12_b_effect_drain(uint64_t ctx);

uint64_t zr_d3d12_b_bytes_ptr(const uint8_t *buf, uint64_t len);
uint64_t zr_d3d12_b_u32_ptr(const uint32_t *buf, uint64_t len);

#endif
