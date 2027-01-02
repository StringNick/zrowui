// Thin C bridge adapting Blood opaque u64 handles and slice (ptr, len) pairs to d3d12_internal.h.
// Mirrors pkg/gpu_metal/c/metal_bridge.c with zero foreign threads calling into Blood.
#include "d3d12_internal.h"

static void copy_err_out(const char *msg, uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_err_len) return;
    if (!msg || !err_buf || err_cap == 0) {
        *out_err_len = 0;
        return;
    }
    size_t n = strlen(msg);
    if ((uint64_t)n > err_cap) n = (size_t)err_cap;
    memcpy(err_buf, msg, n);
    *out_err_len = (uint64_t)n;
}

static void unpack_bindings(const zr_d3d12_effect_binding *src, uint32_t count,
                            uint32_t *out_types, uint32_t *out_indices, uint32_t *out_sizes,
                            uint32_t cap) {
    uint32_t n = (count < cap) ? count : cap;
    for (uint32_t i = 0; i < n; i++) {
        if (out_types) out_types[i] = src[i].type;
        if (out_indices) out_indices[i] = src[i].index;
        if (out_sizes) out_sizes[i] = src[i].size;
    }
}

static const char *copy_cstr(const uint8_t *src, uint64_t len, char *stack, size_t stack_cap, char **heap_out) {
    *heap_out = NULL;
    if (!src || len == 0) return NULL;
    if (len < stack_cap) {
        memcpy(stack, src, (size_t)len);
        stack[len] = '\0';
        return stack;
    }
    char *hp = (char *)malloc((size_t)len + 1);
    if (!hp) return NULL;
    memcpy(hp, src, (size_t)len);
    hp[len] = '\0';
    *heap_out = hp;
    return hp;
}

// ---- Prep ----

int32_t zr_d3d12_b_prepare(const uint8_t *cache_dir, uint64_t cache_dir_len, int32_t held, uint64_t *out_prep) {
    if (!out_prep) return ZR_D3D12_INVALID;
    *out_prep = 0;
    char dir_stack[1024];
    char *dir_heap = NULL;
    const char *dir_c = (cache_dir_len == 0) ? "" : copy_cstr(cache_dir, cache_dir_len, dir_stack, sizeof(dir_stack), &dir_heap);
    if (cache_dir_len > 0 && !dir_c) return cache_dir ? ZR_D3D12_NO_MEMORY : ZR_D3D12_INVALID;
    zr_d3d12_prep *prep = NULL;
    int32_t rc = zr_d3d12_prepare(dir_c, held, &prep);
    free(dir_heap);
    if (rc == ZR_D3D12_OK) *out_prep = (uint64_t)(uintptr_t)prep;
    return rc;
}

void zr_d3d12_b_prep_unhold(uint64_t prep) {
    if (prep) zr_d3d12_prep_unhold((zr_d3d12_prep *)(uintptr_t)prep);
}

int32_t zr_d3d12_b_prep_wait(uint64_t prep, uint32_t timeout_ms) {
    return prep ? zr_d3d12_prep_wait((zr_d3d12_prep *)(uintptr_t)prep, timeout_ms) : ZR_D3D12_PREP_FAILED;
}

void zr_d3d12_b_prep_info(uint64_t prep, uint32_t *out_state, int32_t *out_status, uint32_t *out_archive,
                          uint32_t *out_library, uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                          uint64_t *out_ready_ns, uint64_t *out_archive_bytes,
                          uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    zr_d3d12_prep_info info;
    memset(&info, 0, sizeof(info));
    char err[512] = {0};
    if (prep) zr_d3d12_prep_info_get((zr_d3d12_prep *)(uintptr_t)prep, &info, err, sizeof(err));
    if (out_state) *out_state = info.state;
    if (out_status) *out_status = info.status;
    if (out_archive) *out_archive = info.archive;
    if (out_library) *out_library = info.library;
    if (out_lib_ns) *out_lib_ns = info.library_ns;
    if (out_pipe_ns) *out_pipe_ns = info.pipeline_ns;
    if (out_ready_ns) *out_ready_ns = info.ready_ns;
    if (out_archive_bytes) *out_archive_bytes = info.archive_bytes;
    copy_err_out(err, err_buf, err_cap, out_err_len);
}

uint64_t zr_d3d12_b_prep_function_names(uint64_t prep, uint8_t *out, uint64_t cap) {
    if (!prep || !out || cap == 0) return 0;
    return (uint64_t)zr_d3d12_prep_function_names((zr_d3d12_prep *)(uintptr_t)prep, (char *)out, (size_t)cap);
}

void zr_d3d12_b_prep_flush(uint64_t prep) {
    if (prep) zr_d3d12_prep_flush((zr_d3d12_prep *)(uintptr_t)prep);
}

void zr_d3d12_b_prep_release(uint64_t prep) {
    if (prep) zr_d3d12_prep_release((zr_d3d12_prep *)(uintptr_t)prep);
}

// ---- Background device prep ----

uint64_t zr_d3d12_b_bg_prep_start(const uint8_t *cache_dir, uint64_t cache_dir_len,
                                  uint32_t w, uint32_t h, uint32_t stride,
                                  uint32_t max_instances, uint64_t wake_fn) {
    char dir_stack[1024];
    char *dir_heap = NULL;
    const char *dir_c = (cache_dir_len == 0) ? "" : copy_cstr(cache_dir, cache_dir_len, dir_stack, sizeof(dir_stack), &dir_heap);
    if (cache_dir_len > 0 && !dir_c) return 0u;
    uint64_t job = zr_d3d12_bg_prep_start(dir_c, w, h, stride, max_instances, wake_fn);
    free(dir_heap);
    return job;
}

int32_t zr_d3d12_b_bg_prep_poll(uint64_t job) {
    return zr_d3d12_bg_prep_poll(job);
}

int32_t zr_d3d12_b_bg_prep_take(uint64_t job, uint64_t *out_ctx,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_ctx) return ZR_D3D12_INVALID;
    *out_ctx = 0;
    zr_d3d12 *ctx = NULL;
    char err[512] = {0};
    int32_t rc = zr_d3d12_bg_prep_take(job, &ctx, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    if (rc == ZR_D3D12_OK) *out_ctx = (uint64_t)(uintptr_t)ctx;
    return rc;
}

void zr_d3d12_b_bg_prep_cancel(uint64_t job) {
    zr_d3d12_bg_prep_cancel(job);
}

int32_t zr_d3d12_b_pipes_ready_for(uint64_t ctx, const void *batches, uint64_t nbatches,
                                   uint32_t has_effects, uint64_t wake_fn) {
    if (!ctx) return 0;
    return zr_d3d12_pipes_ready_for((zr_d3d12 *)(uintptr_t)ctx, (const zr_d3d12_batch *)batches, nbatches, has_effects, wake_fn);
}

// ---- Device ----

int32_t zr_d3d12_b_create(uint64_t prep, uint32_t w, uint32_t h, uint32_t stride, uint32_t max_instances,
                          uint64_t *out_ctx, uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_ctx) return ZR_D3D12_INVALID;
    *out_ctx = 0;
    zr_d3d12 *ctx = NULL;
    char err[512] = {0};
    int32_t rc = zr_d3d12_create(prep ? (zr_d3d12_prep *)(uintptr_t)prep : NULL,
                                 w, h, stride, max_instances, &ctx, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    if (rc == ZR_D3D12_OK) *out_ctx = (uint64_t)(uintptr_t)ctx;
    return rc;
}

void zr_d3d12_b_destroy(uint64_t ctx) {
    if (ctx) zr_d3d12_destroy((zr_d3d12 *)(uintptr_t)ctx);
}

uint64_t zr_d3d12_b_device(uint64_t ctx) {
    if (!ctx) return 0;
    return (uint64_t)(uintptr_t)((zr_d3d12 *)(uintptr_t)ctx)->device;
}

int32_t zr_d3d12_b_device_lost(uint64_t ctx) {
    if (!ctx) return 0;
    return (int32_t)InterlockedCompareExchange(&((zr_d3d12 *)(uintptr_t)ctx)->device_lost, 0, 0);
}

uint64_t zr_d3d12_b_main_surface(uint64_t ctx) {
    if (!ctx) return 0;
    return (uint64_t)(uintptr_t)((zr_d3d12 *)(uintptr_t)ctx)->main;
}

void zr_d3d12_b_pipelines_configure(uint64_t ctx, int32_t sync, uint64_t fail_mask) {
    if (ctx) zr_d3d12_pipelines_configure((zr_d3d12 *)(uintptr_t)ctx, sync, fail_mask);
}

void zr_d3d12_b_pipelines_wait(uint64_t ctx) {
    if (ctx) zr_d3d12_pipelines_wait((zr_d3d12 *)(uintptr_t)ctx);
}

void zr_d3d12_b_pipeline_stats(uint64_t ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks) {
    if (ctx) zr_d3d12_pipeline_stats((zr_d3d12 *)(uintptr_t)ctx, built, failed, fallbacks);
}

void zr_d3d12_b_pso_cache_stats(uint64_t ctx, uint32_t *out_enabled, uint32_t *out_archive,
                                uint32_t *out_hits, uint32_t *out_misses, uint32_t *out_stores,
                                uint32_t *out_errors, uint64_t *out_bytes, uint64_t *out_init_ns,
                                uint64_t *out_load_ns, uint64_t *out_create_ns, uint64_t *out_save_ns) {
    zr_d3d12_pso_cache_stats st;
    memset(&st, 0, sizeof(st));
    if (ctx) zr_d3d12_pso_cache_stats_get((zr_d3d12 *)(uintptr_t)ctx, &st);
    if (out_enabled) *out_enabled = st.enabled;
    if (out_archive) *out_archive = st.archive;
    if (out_hits) *out_hits = st.hits;
    if (out_misses) *out_misses = st.misses;
    if (out_stores) *out_stores = st.stores;
    if (out_errors) *out_errors = st.errors;
    if (out_bytes) *out_bytes = st.bytes;
    if (out_init_ns) *out_init_ns = st.init_ns;
    if (out_load_ns) *out_load_ns = st.load_ns;
    if (out_create_ns) *out_create_ns = st.create_ns;
    if (out_save_ns) *out_save_ns = st.save_ns;
}

// ---- Atlas & images ----

int32_t zr_d3d12_b_set_atlas(uint64_t ctx, uint32_t which, uint32_t w, uint32_t h,
                             const uint8_t *pixels, uint64_t pixels_len,
                             uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    int32_t rc = zr_d3d12_set_atlas((zr_d3d12 *)(uintptr_t)ctx, which, w, h, pixels, (size_t)pixels_len, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_update_atlas(uint64_t ctx, uint32_t which, uint32_t full_w, uint32_t full_h,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h, int32_t replace,
                                const uint8_t *pixels, uint64_t pixels_len,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    int32_t rc = zr_d3d12_update_atlas((zr_d3d12 *)(uintptr_t)ctx, which, full_w, full_h, x, y, w, h, replace,
                                       pixels, (size_t)pixels_len, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_atlas_set_create(uint64_t ctx, uint64_t *out_set,
                                    uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_set) return ZR_D3D12_INVALID;
    *out_set = 0;
    zr_d3d12_atlas_set *set = NULL;
    char err[512] = {0};
    int32_t rc = zr_d3d12_atlas_set_create((zr_d3d12 *)(uintptr_t)ctx, &set, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    if (rc == ZR_D3D12_OK) *out_set = (uint64_t)(uintptr_t)set;
    return rc;
}

void zr_d3d12_b_atlas_set_swap(uint64_t ctx, uint64_t set) {
    if (ctx && set) zr_d3d12_atlas_set_swap((zr_d3d12 *)(uintptr_t)ctx, (zr_d3d12_atlas_set *)(uintptr_t)set);
}

void zr_d3d12_b_atlas_set_destroy(uint64_t ctx, uint64_t set) {
    if (ctx && set) zr_d3d12_atlas_set_destroy((zr_d3d12 *)(uintptr_t)ctx, (zr_d3d12_atlas_set *)(uintptr_t)set);
}

void zr_d3d12_b_image_stats(uint64_t ctx, void *out_120) {
    if (ctx && out_120) zr_d3d12_image_stats_get((zr_d3d12 *)(uintptr_t)ctx, (zr_d3d12_image_stats *)out_120);
}

void zr_d3d12_b_fx6a_stats(uint64_t ctx, void *out_104) {
    if (ctx && out_104) zr_d3d12_fx6a_stats_get((zr_d3d12 *)(uintptr_t)ctx, (zr_d3d12_fx6a_stats *)out_104);
}

void zr_d3d12_b_image_limits(uint64_t ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes) {
    if (ctx) zr_d3d12_image_limits((zr_d3d12 *)(uintptr_t)ctx, budget_bytes, idle_frames, frame_budget_bytes);
}

void zr_d3d12_b_image_forget(uint64_t ctx, const uint64_t *keys, uint64_t n) {
    if (ctx && n > 0) zr_d3d12_image_forget((zr_d3d12 *)(uintptr_t)ctx, keys, (uint32_t)n);
}

void zr_d3d12_b_image_retain_only(uint64_t ctx, const uint64_t *keys, uint64_t n) {
    if (ctx) zr_d3d12_image_retain_only((zr_d3d12 *)(uintptr_t)ctx, n > 0 ? keys : NULL, (uint32_t)n);
}

int32_t zr_d3d12_b_image_update(uint64_t ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format,
                                const uint8_t *pixels, uint64_t pixels_len) {
    if (!ctx || !pixels) return 0;
    return zr_d3d12_image_update((zr_d3d12 *)(uintptr_t)ctx, key, w, h, format, pixels, (size_t)pixels_len);
}

// ---- Surface ----

int32_t zr_d3d12_b_surface_create(uint64_t ctx, uint32_t w, uint32_t h, uint64_t *out_surface,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_surface) return ZR_D3D12_INVALID;
    *out_surface = 0;
    zr_d3d12_surface *s = NULL;
    char err[512] = {0};
    int32_t rc = zr_d3d12_surface_create_internal((zr_d3d12 *)(uintptr_t)ctx, w, h, false, &s, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    if (rc == ZR_D3D12_OK) *out_surface = (uint64_t)(uintptr_t)s;
    return rc;
}

void zr_d3d12_b_surface_destroy(uint64_t surface) {
    if (surface) zr_d3d12_surface_destroy_internal((zr_d3d12_surface *)(uintptr_t)surface, false);
}

int32_t zr_d3d12_b_resize_target(uint64_t surface, uint32_t w, uint32_t h,
                                 uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    int32_t rc = zr_d3d12_resize_target((zr_d3d12_surface *)(uintptr_t)surface, w, h, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_surface_gate(uint64_t surface, int32_t armed) {
    return zr_d3d12_surface_gate((zr_d3d12_surface *)(uintptr_t)surface, armed);
}

int32_t zr_d3d12_b_surface_wait_idle(uint64_t surface, uint32_t timeout_ms) {
    return zr_d3d12_surface_wait_idle((zr_d3d12_surface *)(uintptr_t)surface, timeout_ms);
}

int32_t zr_d3d12_b_surface_fx6a_idle(uint64_t surface) {
    return zr_d3d12_surface_fx6a_idle((zr_d3d12_surface *)(uintptr_t)surface);
}

void zr_d3d12_b_surface_fx6a_stats(uint64_t surface, void *out_48) {
    if (surface && out_48) zr_d3d12_surface_fx6a_stats_get((zr_d3d12_surface *)(uintptr_t)surface, (zr_d3d12_surface_fx6a_stats *)out_48);
}

void zr_d3d12_b_surface_target_bytes(uint64_t surface, void *out_24) {
    if (surface && out_24) zr_d3d12_surface_target_bytes((zr_d3d12_surface *)(uintptr_t)surface, (zr_d3d12_target_bytes *)out_24);
}

void zr_d3d12_b_get_stats(uint64_t surface, void *out_40) {
    if (surface && out_40) zr_d3d12_get_stats((zr_d3d12_surface *)(uintptr_t)surface, (zr_d3d12_stats *)out_40);
}

void zr_d3d12_b_slot_state(uint64_t surface, uint32_t *next_slot, uint32_t *last_slot) {
    if (surface) zr_d3d12_slot_state((zr_d3d12_surface *)(uintptr_t)surface, next_slot, last_slot);
}

void zr_d3d12_b_reset_stats(uint64_t surface, uint64_t epoch_ns) {
    if (surface) zr_d3d12_reset_stats((zr_d3d12_surface *)(uintptr_t)surface, epoch_ns);
}

uint64_t zr_d3d12_b_presented_at(uint64_t surface, uint32_t index) {
    return surface ? zr_d3d12_presented_at((zr_d3d12_surface *)(uintptr_t)surface, index) : 0;
}

int32_t zr_d3d12_b_presented_entry(uint64_t surface, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing) {
    return surface ? zr_d3d12_presented_entry((zr_d3d12_surface *)(uintptr_t)surface, pidx, out_seq, out_ts, out_timing) : 0;
}

uint64_t zr_d3d12_b_last_drawable_ns(uint64_t surface) {
    return surface ? ((zr_d3d12_surface *)(uintptr_t)surface)->last_drawable_ns : 0;
}

uint64_t zr_d3d12_b_last_readback_ns(uint64_t surface) {
    return surface ? ((zr_d3d12_surface *)(uintptr_t)surface)->last_readback_ns : 0;
}

uint32_t zr_d3d12_b_gpu_count(uint64_t surface) {
    return surface ? zr_d3d12_gpu_count((zr_d3d12_surface *)(uintptr_t)surface) : 0;
}

int32_t zr_d3d12_b_gpu_entry(uint64_t surface, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns) {
    return surface ? zr_d3d12_gpu_entry((zr_d3d12_surface *)(uintptr_t)surface, gidx, out_seq, out_ts, out_gpu_ns) : 0;
}

void zr_d3d12_b_surface_note_presented(uint64_t surface, uint32_t seq, uint64_t ts, uint32_t timing) {
    if (surface) zr_d3d12_surface_note_presented((zr_d3d12_surface *)(uintptr_t)surface, seq, ts, timing);
}

uint32_t zr_d3d12_b_surface_present_timing(uint64_t surface) {
    return surface ? zr_d3d12_surface_present_timing((zr_d3d12_surface *)(uintptr_t)surface) : 0;
}

int32_t zr_d3d12_b_surface_wide(uint64_t surface, int32_t on) {
    return surface ? zr_d3d12_surface_wide((zr_d3d12_surface *)(uintptr_t)surface, on) : 0;
}

void zr_d3d12_b_surface_transparent(uint64_t surface, int32_t on) {
    if (surface) zr_d3d12_surface_transparent((zr_d3d12_surface *)(uintptr_t)surface, on);
}

uint64_t zr_d3d12_b_surface_shown_state(uint64_t surface) {
    return surface ? ((zr_d3d12_surface *)(uintptr_t)surface)->shown_state : 0;
}

void zr_d3d12_b_surface_reset(uint64_t surface) {
    if (surface) zr_d3d12_surface_reset((zr_d3d12_surface *)(uintptr_t)surface);
}

int32_t zr_d3d12_b_surface_bind(uint64_t surface, uint64_t hwnd, int32_t transparent,
                                uint64_t pre_commit_fn, uint64_t user) {
    if (!surface) return ZR_D3D12_INVALID;
    return zr_d3d12_surface_bind((zr_d3d12_surface *)(uintptr_t)surface, hwnd, transparent,
                                 (zr_d3d12_commit_hook)(uintptr_t)pre_commit_fn, (void *)(uintptr_t)user);
}

int32_t zr_d3d12_b_surface_unbind(uint64_t surface) {
    return surface ? zr_d3d12_surface_unbind((zr_d3d12_surface *)(uintptr_t)surface) : 0;
}

void zr_d3d12_b_surface_effects(uint64_t surface, const void *effects, uint64_t neffects, uint32_t pad,
                                const void *steps, uint64_t nsteps, uint32_t refusal,
                                const void *shades, uint64_t nshades) {
    if (!surface) return;
    zr_d3d12_surface_effects((zr_d3d12_surface *)(uintptr_t)surface,
                             (const zr_d3d12_effect *)effects, (uint32_t)neffects, pad,
                             (const zr_d3d12_step *)steps, (uint32_t)nsteps, refusal,
                             (const zr_d3d12_shade *)shades, (uint32_t)nshades);
}

int32_t zr_d3d12_b_render(uint64_t surface, const void *instances, uint64_t count,
                          const void *batches, uint64_t nbatches,
                          const void *images, uint64_t nimages,
                          float cr, float cg, float cb, float ca,
                          uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                          uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    float clear[4] = { cr, cg, cb, ca };
    char err[512] = {0};
    int32_t rc = zr_d3d12_render((zr_d3d12_surface *)(uintptr_t)surface, instances, (uint32_t)count,
                                 (const zr_d3d12_batch *)batches, (uint32_t)nbatches,
                                 (const zr_d3d12_image *)images, (uint32_t)nimages,
                                 clear, true, out_encode_ns, out_gpu_ns, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_render_async(uint64_t surface, const void *instances, uint64_t count,
                                const void *batches, uint64_t nbatches,
                                const void *images, uint64_t nimages,
                                float cr, float cg, float cb, float ca,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    float clear[4] = { cr, cg, cb, ca };
    char err[512] = {0};
    int32_t rc = zr_d3d12_render((zr_d3d12_surface *)(uintptr_t)surface, instances, (uint32_t)count,
                                 (const zr_d3d12_batch *)batches, (uint32_t)nbatches,
                                 (const zr_d3d12_image *)images, (uint32_t)nimages,
                                 clear, false, NULL, NULL, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_present(uint64_t surface, const void *instances, uint64_t count,
                           const void *batches, uint64_t nbatches,
                           const void *images, uint64_t nimages,
                           float cr, float cg, float cb, float ca,
                           uint32_t want_w, uint32_t want_h, uint32_t mode,
                           uint8_t *capture, uint64_t capture_cap,
                           uint32_t *out_cw, uint32_t *out_ch, uint64_t *out_encode_ns,
                           uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    float clear[4] = { cr, cg, cb, ca };
    char err[512] = {0};
    int32_t rc = zr_d3d12_present((zr_d3d12_surface *)(uintptr_t)surface, instances, (uint32_t)count,
                                  (const zr_d3d12_batch *)batches, (uint32_t)nbatches,
                                  (const zr_d3d12_image *)images, (uint32_t)nimages,
                                  clear, want_w, want_h, mode, capture, (size_t)capture_cap,
                                  out_cw, out_ch, out_encode_ns, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_readback(uint64_t surface, uint8_t *out, uint64_t out_len) {
    return zr_d3d12_readback((zr_d3d12_surface *)(uintptr_t)surface, out, (size_t)out_len);
}

int32_t zr_d3d12_b_readback_ptr(uint64_t surface, uint8_t *out, uint64_t out_len, int32_t straight) {
    int32_t rc = zr_d3d12_readback_rgba((zr_d3d12_surface *)(uintptr_t)surface, out, (size_t)out_len, straight);
    if (rc == ZR_D3D12_OK) return 0;
    if (rc == ZR_D3D12_ERR_NOT_OPAQUE) return 2;
    return 1;
}

int32_t zr_d3d12_b_render_readback_ptr(uint64_t surface, const void *instances, uint64_t count,
                                       const void *batches, uint64_t nbatches,
                                       const void *images, uint64_t nimages,
                                       float cr, float cg, float cb, float ca,
                                       int32_t straight, uint8_t *out, uint64_t out_len,
                                       uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                       uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    float clear[4] = { cr, cg, cb, ca };
    char err[512] = {0};
    int32_t rc = zr_d3d12_render_readback_rgba((zr_d3d12_surface *)(uintptr_t)surface, instances, (uint32_t)count,
                                               (const zr_d3d12_batch *)batches, (uint32_t)nbatches,
                                               (const zr_d3d12_image *)images, (uint32_t)nimages,
                                               clear, straight, out, (size_t)out_len,
                                               out_encode_ns, out_gpu_ns, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_render_readback(uint64_t surface, const void *instances, uint64_t count,
                                   const void *batches, uint64_t nbatches,
                                   const void *images, uint64_t nimages,
                                   float cr, float cg, float cb, float ca,
                                   int32_t straight, uint8_t *out, uint64_t out_len,
                                   uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                   uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    return zr_d3d12_b_render_readback_ptr(surface, instances, count, batches, nbatches, images, nimages,
                                          cr, cg, cb, ca, straight, out, out_len,
                                          out_encode_ns, out_gpu_ns, err_buf, err_cap, out_err_len);
}

uint64_t zr_d3d12_b_default_cache_dir(uint8_t *out, uint64_t cap) {
    if (!out || cap == 0) return 0;
    char buf[1024];
    zr_d3d12_resolve_default_cache_dir(buf, sizeof(buf));
    size_t n = strlen(buf);
    if (n == 0 || (uint64_t)n > cap) return 0;
    memcpy(out, buf, n);
    return (uint64_t)n;
}

// ---- Effects ----

int32_t zr_d3d12_b_effect_reflect(uint64_t ctx, const uint8_t *hlsl, uint64_t hlsl_len,
                                  const uint8_t *entry, uint64_t entry_len,
                                  uint32_t *out_types, uint64_t out_types_len,
                                  uint32_t *out_indices, uint64_t out_indices_len,
                                  uint32_t *out_sizes, uint64_t out_sizes_len,
                                  uint32_t cap, uint32_t *out_count,
                                  uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    (void)out_types_len; (void)out_indices_len; (void)out_sizes_len;
    char ep_stack[128];
    char *ep_heap = NULL;
    const char *ep = copy_cstr(entry, entry_len, ep_stack, sizeof(ep_stack), &ep_heap);
    zr_d3d12_effect_binding binds[ZR_D3D12_EFFECT_MAX_BINDINGS];
    memset(binds, 0, sizeof(binds));
    uint32_t count = 0;
    char err[512] = {0};
    int32_t rc = zr_d3d12_effect_reflect((zr_d3d12 *)(uintptr_t)ctx, (const char *)hlsl, (size_t)hlsl_len, ep,
                                         binds, ZR_D3D12_EFFECT_MAX_BINDINGS, &count, out_lib_ns, out_pipe_ns,
                                         err, sizeof(err));
    free(ep_heap);
    if (out_count) *out_count = count;
    unpack_bindings(binds, count, out_types, out_indices, out_sizes, cap);
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return rc;
}

int32_t zr_d3d12_b_effect_compile_slot(uint64_t ctx, uint32_t slot,
                                       const uint8_t *hlsl, uint64_t hlsl_len,
                                       const uint8_t *entry, uint64_t entry_len) {
    char ep_stack[128];
    char *ep_heap = NULL;
    const char *ep = copy_cstr(entry, entry_len, ep_stack, sizeof(ep_stack), &ep_heap);
    int32_t rc = zr_d3d12_effect_compile_slot((zr_d3d12 *)(uintptr_t)ctx, slot, (const char *)hlsl, (size_t)hlsl_len, ep);
    free(ep_heap);
    return rc;
}

int32_t zr_d3d12_b_effect_take_slot_ctx(uint64_t ctx, uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                        uint32_t *out_types, uint64_t out_types_len,
                                        uint32_t *out_indices, uint64_t out_indices_len,
                                        uint32_t *out_sizes, uint64_t out_sizes_len,
                                        uint32_t cap, uint32_t *out_count,
                                        uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                        uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    (void)out_types_len; (void)out_indices_len; (void)out_sizes_len;
    zr_d3d12_effect_binding binds[ZR_D3D12_EFFECT_MAX_BINDINGS];
    memset(binds, 0, sizeof(binds));
    uint32_t count = 0;
    char err[512] = {0};
    int32_t done = zr_d3d12_effect_take_slot((zr_d3d12 *)(uintptr_t)ctx, slot, out_status, out_pipeline, binds,
                                             ZR_D3D12_EFFECT_MAX_BINDINGS,
                                             &count, out_lib_ns, out_pipe_ns, err, sizeof(err));
    if (!done) return 0;
    if (out_count) *out_count = count;
    unpack_bindings(binds, count, out_types, out_indices, out_sizes, cap);
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return 1;
}

int32_t zr_d3d12_b_effect_take_slot(uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                    uint32_t *out_types, uint64_t out_types_len,
                                    uint32_t *out_indices, uint64_t out_indices_len,
                                    uint32_t *out_sizes, uint64_t out_sizes_len,
                                    uint32_t cap, uint32_t *out_count,
                                    uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                    uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    (void)slot; (void)out_status; (void)out_pipeline;
    (void)out_types; (void)out_types_len; (void)out_indices; (void)out_indices_len;
    (void)out_sizes; (void)out_sizes_len; (void)cap; (void)out_count;
    (void)out_lib_ns; (void)out_pipe_ns; (void)err_buf; (void)err_cap; (void)out_err_len;
    return 0;
}

void zr_d3d12_b_effect_pipeline_release(uint64_t pipeline) {
    zr_d3d12_effect_pipeline_release(pipeline);
}

void zr_d3d12_b_effect_pipeline_retain(uint64_t pipeline) {
    zr_d3d12_effect_pipeline_retain(pipeline);
}

void zr_d3d12_b_effect_drain(uint64_t ctx) {
    zr_d3d12_effect_drain((zr_d3d12 *)(uintptr_t)ctx);
}

uint64_t zr_d3d12_b_bytes_ptr(const uint8_t *buf, uint64_t len) {
    return (len > 0 && buf) ? (uint64_t)(uintptr_t)buf : 0;
}

uint64_t zr_d3d12_b_u32_ptr(const uint32_t *buf, uint64_t len) {
    return (len > 0 && buf) ? (uint64_t)(uintptr_t)buf : 0;
}
