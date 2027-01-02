#include "metal_bridge.h"
#include "metal_offscreen.h"

#include <TargetConditionals.h>
#include <os/lock.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(zr_mtl_batch) == 36, "zr_mtl_batch size mismatch");
_Static_assert(sizeof(zr_mtl_image) == 32, "zr_mtl_image size mismatch");
_Static_assert(sizeof(zr_mtl_effect) == 52, "zr_mtl_effect size mismatch");
_Static_assert(sizeof(zr_mtl_step) == 80, "zr_mtl_step size mismatch");
_Static_assert(sizeof(zr_mtl_shade) == 56, "zr_mtl_shade size mismatch");
_Static_assert(sizeof(zr_mtl_image_stats) == 120, "zr_mtl_image_stats size mismatch");
_Static_assert(sizeof(zr_mtl_fx6a_stats) == 104, "zr_mtl_fx6a_stats size mismatch");
_Static_assert(sizeof(zr_mtl_surface_fx6a_stats) == 48, "zr_mtl_surface_fx6a_stats size mismatch");
_Static_assert(sizeof(zr_mtl_target_bytes) == 24, "zr_mtl_target_bytes size mismatch");
_Static_assert(sizeof(zr_mtl_stats) == 40, "zr_mtl_stats size mismatch");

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

static void unpack_bindings(const zr_mtl_effect_binding *src, uint32_t count,
                            uint32_t *out_types, uint32_t *out_indices, uint32_t *out_sizes,
                            uint32_t cap) {
    uint32_t n = (count < cap) ? count : cap;
    for (uint32_t i = 0; i < n; i++) {
        if (out_types) out_types[i] = src[i].type;
        if (out_indices) out_indices[i] = src[i].index;
        if (out_sizes) out_sizes[i] = src[i].size;
    }
}

int32_t zr_mtl_b_prepare(const uint8_t *msl, uint64_t msl_len, const uint8_t *lib, uint64_t lib_len,
                         uint32_t lib_state, const uint8_t *cache_dir, uint64_t cache_dir_len,
                         int32_t held, uint64_t *out_prep) {
    if (!out_prep) return ZR_MTL_INVALID;
    *out_prep = 0;
    char dir_stack[1024];
    const char *dir_c = NULL;
    char *dir_heap = NULL;
    if (cache_dir && cache_dir_len > 0) {
        if (cache_dir_len < sizeof(dir_stack)) {
            memcpy(dir_stack, cache_dir, (size_t)cache_dir_len);
            dir_stack[cache_dir_len] = '\0';
            dir_c = dir_stack;
        } else {
            dir_heap = (char *)malloc((size_t)cache_dir_len + 1);
            if (!dir_heap) return ZR_MTL_NO_MEMORY;
            memcpy(dir_heap, cache_dir, (size_t)cache_dir_len);
            dir_heap[cache_dir_len] = '\0';
            dir_c = dir_heap;
        }
    }
    zr_mtl_prep *prep = NULL;
    const uint8_t *lib_p = (lib && lib_len > 0) ? lib : NULL;
    size_t lib_n = lib_p ? (size_t)lib_len : 0;
    int rc = held
        ? zr_mtl_prepare_held((const char *)msl, (size_t)msl_len, lib_p, lib_n, lib_state, dir_c, NULL, NULL, &prep)
        : zr_mtl_prepare((const char *)msl, (size_t)msl_len, lib_p, lib_n, lib_state, dir_c, NULL, NULL, &prep);
    if (dir_heap) free(dir_heap);
    if (rc == ZR_MTL_OK) *out_prep = (uint64_t)(uintptr_t)prep;
    return (int32_t)rc;
}

static os_unfair_lock g_prewarm_lock = OS_UNFAIR_LOCK_INIT;
static uint64_t g_prewarm_prep = 0;
static char *g_prewarm_dir = NULL;
static bool g_prewarm_defer = false;

static char *dup_cache_dir(const uint8_t *cache_dir, uint64_t cache_dir_len, char *stack, size_t stack_cap, bool *out_heap) {
    *out_heap = false;
    if (!cache_dir || cache_dir_len == 0) return NULL;
    if (cache_dir_len < stack_cap) {
        memcpy(stack, cache_dir, (size_t)cache_dir_len);
        stack[cache_dir_len] = '\0';
        return stack;
    }
    char *h = (char *)malloc((size_t)cache_dir_len + 1);
    if (!h) return NULL;
    memcpy(h, cache_dir, (size_t)cache_dir_len);
    h[cache_dir_len] = '\0';
    *out_heap = true;
    return h;
}

void zr_mtl_b_prewarm_embedded(const uint8_t *cache_dir, uint64_t cache_dir_len, int32_t defer_archive) {
    char dir_stack[1024];
    bool heap = false;
    char *dir_c = dup_cache_dir(cache_dir, cache_dir_len, dir_stack, sizeof(dir_stack), &heap);
    if (cache_dir && cache_dir_len > 0 && !dir_c) return;
    os_unfair_lock_lock(&g_prewarm_lock);
    if (g_prewarm_prep != 0) {
        os_unfair_lock_unlock(&g_prewarm_lock);
        if (heap) free(dir_c);
        return;
    }
    char *saved_dir = dir_c ? strdup(dir_c) : NULL;
    if (dir_c && !saved_dir) {
        os_unfair_lock_unlock(&g_prewarm_lock);
        if (heap) free(dir_c);
        return;
    }
    zr_mtl_prep *prep = NULL;
    int rc = zr_mtl_prepare_embedded(dir_c, 0, defer_archive ? 1 : 0, &prep);
    if (rc == ZR_MTL_OK && prep != NULL) {
        g_prewarm_prep = (uint64_t)(uintptr_t)prep;
        g_prewarm_dir = saved_dir;
        g_prewarm_defer = (defer_archive != 0);
    } else {
        free(saved_dir);
    }
    os_unfair_lock_unlock(&g_prewarm_lock);
    if (heap) free(dir_c);
}

int32_t zr_mtl_b_prepare_embedded(const uint8_t *cache_dir, uint64_t cache_dir_len,
                                  int32_t held, int32_t defer_archive, uint64_t *out_prep) {
    if (!out_prep) return ZR_MTL_INVALID;
    *out_prep = 0;
    char dir_stack[1024];
    bool heap = false;
    char *dir_c = dup_cache_dir(cache_dir, cache_dir_len, dir_stack, sizeof(dir_stack), &heap);
    if (cache_dir && cache_dir_len > 0 && !dir_c) return ZR_MTL_NO_MEMORY;
    bool want_defer = (defer_archive != 0);
    if (!held) {
        os_unfair_lock_lock(&g_prewarm_lock);
        if (g_prewarm_prep != 0 && g_prewarm_defer == want_defer) {
            bool match = (!dir_c && !g_prewarm_dir) || (dir_c && g_prewarm_dir && strcmp(dir_c, g_prewarm_dir) == 0);
            if (match) {
                uint64_t taken = g_prewarm_prep;
                char *old_dir = g_prewarm_dir;
                g_prewarm_prep = 0;
                g_prewarm_dir = NULL;
                g_prewarm_defer = false;
                os_unfair_lock_unlock(&g_prewarm_lock);
                free(old_dir);
                if (heap) free(dir_c);
                *out_prep = taken;
                return ZR_MTL_OK;
            }
        }
        os_unfair_lock_unlock(&g_prewarm_lock);
    }
    zr_mtl_prep *prep = NULL;
    int rc = zr_mtl_prepare_embedded(dir_c, held ? 1 : 0, want_defer ? 1 : 0, &prep);
    if (heap) free(dir_c);
    if (rc == ZR_MTL_OK && prep != NULL) *out_prep = (uint64_t)(uintptr_t)prep;
    return (int32_t)rc;
}

void zr_mtl_b_prep_unhold(uint64_t prep) {
    if (prep) zr_mtl_prep_unhold((zr_mtl_prep *)(uintptr_t)prep);
}

int32_t zr_mtl_b_prep_wait(uint64_t prep, uint32_t timeout_ms) {
    if (!prep) return ZR_MTL_PREP_FAILED;
    return (int32_t)zr_mtl_prep_wait((zr_mtl_prep *)(uintptr_t)prep, timeout_ms);
}

uint64_t zr_mtl_b_prep_device(uint64_t prep) {
    if (!prep) return 0;
    return (uint64_t)(uintptr_t)zr_mtl_prep_device((zr_mtl_prep *)(uintptr_t)prep);
}

void zr_mtl_b_prep_info(uint64_t prep, uint32_t *out_state, int32_t *out_status, uint32_t *out_archive,
                        uint32_t *out_library, uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                        uint64_t *out_ready_ns, uint64_t *out_archive_bytes,
                        uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    zr_mtl_prep_info info;
    memset(&info, 0, sizeof(info));
    char err[512] = {0};
    if (prep) {
        zr_mtl_prep_info_get((zr_mtl_prep *)(uintptr_t)prep, &info, err, sizeof(err));
    }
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

uint64_t zr_mtl_b_prep_function_names(uint64_t prep, uint8_t *out, uint64_t cap) {
    if (!prep || !out || cap == 0) return 0;
    return (uint64_t)zr_mtl_prep_function_names((zr_mtl_prep *)(uintptr_t)prep, (char *)out, (size_t)cap);
}

void zr_mtl_b_prep_flush(uint64_t prep) {
    if (prep) zr_mtl_prep_flush((zr_mtl_prep *)(uintptr_t)prep);
}

void zr_mtl_b_prep_release(uint64_t prep) {
    if (prep) zr_mtl_prep_release((zr_mtl_prep *)(uintptr_t)prep);
}

int32_t zr_mtl_b_create(const uint8_t *msl, uint64_t msl_len, uint64_t prep,
                        uint32_t w, uint32_t h, uint32_t stride, uint32_t max_instances,
                        uint64_t *out_ctx, uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_ctx) return ZR_MTL_INVALID;
    *out_ctx = 0;
    zr_mtl *ctx = NULL;
    char err[512] = {0};
    int rc = zr_mtl_create((const char *)msl, (size_t)msl_len,
                           prep ? (zr_mtl_prep *)(uintptr_t)prep : NULL,
                           w, h, stride, max_instances, &ctx, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    if (rc == ZR_MTL_OK) *out_ctx = (uint64_t)(uintptr_t)ctx;
    return (int32_t)rc;
}

void zr_mtl_b_destroy(uint64_t ctx) {
    if (ctx) zr_mtl_destroy((zr_mtl *)(uintptr_t)ctx);
}

uint64_t zr_mtl_b_device(uint64_t ctx) {
    if (!ctx) return 0;
    return (uint64_t)(uintptr_t)zr_mtl_device((zr_mtl *)(uintptr_t)ctx);
}

int32_t zr_mtl_b_device_lost(uint64_t ctx) {
    return ctx ? (int32_t)zr_mtl_device_lost((zr_mtl *)(uintptr_t)ctx) : 0;
}

uint64_t zr_mtl_b_main_surface(uint64_t ctx) {
    if (!ctx) return 0;
    return (uint64_t)(uintptr_t)zr_mtl_main_surface((zr_mtl *)(uintptr_t)ctx);
}

void zr_mtl_b_pipelines_configure(uint64_t ctx, int32_t sync, uint64_t fail_mask) {
    if (ctx) zr_mtl_pipelines_configure((zr_mtl *)(uintptr_t)ctx, sync, fail_mask);
}

void zr_mtl_b_pipelines_wait(uint64_t ctx) {
    if (ctx) zr_mtl_pipelines_wait((zr_mtl *)(uintptr_t)ctx);
}

void zr_mtl_b_pipeline_stats(uint64_t ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks) {
    if (ctx) zr_mtl_pipeline_stats((zr_mtl *)(uintptr_t)ctx, built, failed, fallbacks);
}

int32_t zr_mtl_b_set_atlas(uint64_t ctx, uint32_t which, uint32_t w, uint32_t h,
                           const uint8_t *pixels, uint64_t pixels_len,
                           uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    int rc = zr_mtl_set_atlas((zr_mtl *)(uintptr_t)ctx, which, w, h, pixels, (size_t)pixels_len, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

int32_t zr_mtl_b_update_atlas(uint64_t ctx, uint32_t which, uint32_t full_w, uint32_t full_h,
                              uint32_t x, uint32_t y, uint32_t w, uint32_t h, int32_t replace,
                              const uint8_t *pixels, uint64_t pixels_len,
                              uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    int rc = zr_mtl_update_atlas((zr_mtl *)(uintptr_t)ctx, which, full_w, full_h, x, y, w, h, replace,
                                 pixels, (size_t)pixels_len, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

int32_t zr_mtl_b_atlas_set_create(uint64_t ctx, uint64_t *out_set,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_set) return ZR_MTL_INVALID;
    *out_set = 0;
    zr_mtl_atlas_set *set = NULL;
    char err[512] = {0};
    int rc = zr_mtl_atlas_set_create((zr_mtl *)(uintptr_t)ctx, &set, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    if (rc == ZR_MTL_OK) *out_set = (uint64_t)(uintptr_t)set;
    return (int32_t)rc;
}

void zr_mtl_b_atlas_set_swap(uint64_t ctx, uint64_t set) {
    if (ctx && set) zr_mtl_atlas_set_swap((zr_mtl *)(uintptr_t)ctx, (zr_mtl_atlas_set *)(uintptr_t)set);
}

void zr_mtl_b_atlas_set_destroy(uint64_t ctx, uint64_t set) {
    if (ctx && set) zr_mtl_atlas_set_destroy((zr_mtl *)(uintptr_t)ctx, (zr_mtl_atlas_set *)(uintptr_t)set);
}

void zr_mtl_b_image_stats(uint64_t ctx, void *out_120) {
    if (ctx && out_120) zr_mtl_image_stats_get((zr_mtl *)(uintptr_t)ctx, (zr_mtl_image_stats *)out_120);
}

void zr_mtl_b_fx6a_stats(uint64_t ctx, void *out_104) {
    if (ctx && out_104) zr_mtl_fx6a_stats_get((zr_mtl *)(uintptr_t)ctx, (zr_mtl_fx6a_stats *)out_104);
}

void zr_mtl_b_image_limits(uint64_t ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes) {
    if (ctx) zr_mtl_image_limits((zr_mtl *)(uintptr_t)ctx, budget_bytes, idle_frames, frame_budget_bytes);
}

void zr_mtl_b_image_forget(uint64_t ctx, const uint64_t *keys, uint64_t n) {
    if (ctx && n > 0) zr_mtl_image_forget((zr_mtl *)(uintptr_t)ctx, keys, (uint32_t)n);
}

void zr_mtl_b_image_retain_only(uint64_t ctx, const uint64_t *keys, uint64_t n) {
    if (ctx) zr_mtl_image_retain_only((zr_mtl *)(uintptr_t)ctx, n > 0 ? keys : NULL, (uint32_t)n);
}

uint32_t zr_mtl_b_image_take_uploaded(uint64_t ctx, uint64_t *out, uint64_t cap) {
    if (!ctx || !out || cap == 0) return 0;
    return zr_mtl_image_take_uploaded((zr_mtl *)(uintptr_t)ctx, out, cap > UINT32_MAX ? UINT32_MAX : (uint32_t)cap);
}

int32_t zr_mtl_b_image_update(uint64_t ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format,
                              const uint8_t *pixels, uint64_t pixels_len) {
    if (!ctx || !pixels) return 0;
    return (int32_t)zr_mtl_image_update((zr_mtl *)(uintptr_t)ctx, key, w, h, format, pixels, (size_t)pixels_len);
}

int32_t zr_mtl_b_surface_create(uint64_t ctx, uint32_t w, uint32_t h, uint64_t *out_surface,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!out_surface) return ZR_MTL_INVALID;
    *out_surface = 0;
    zr_mtl_surface *s = NULL;
    char err[512] = {0};
    int rc = zr_mtl_surface_create((zr_mtl *)(uintptr_t)ctx, w, h, &s, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    if (rc == ZR_MTL_OK) *out_surface = (uint64_t)(uintptr_t)s;
    return (int32_t)rc;
}

void zr_mtl_b_surface_destroy(uint64_t surface) {
    if (surface) zr_mtl_surface_destroy((zr_mtl_surface *)(uintptr_t)surface);
}

int32_t zr_mtl_b_resize_target(uint64_t surface, uint32_t w, uint32_t h,
                               uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    int rc = zr_mtl_resize_target((zr_mtl_surface *)(uintptr_t)surface, w, h, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

int32_t zr_mtl_b_surface_gate(uint64_t surface, int32_t armed) {
    return (int32_t)zr_mtl_surface_gate((zr_mtl_surface *)(uintptr_t)surface, armed);
}

int32_t zr_mtl_b_surface_wait_idle(uint64_t surface, uint32_t timeout_ms) {
    return (int32_t)zr_mtl_surface_wait_idle((zr_mtl_surface *)(uintptr_t)surface, timeout_ms);
}

int32_t zr_mtl_b_surface_fx6a_idle(uint64_t surface) {
    return (int32_t)zr_mtl_surface_fx6a_idle((zr_mtl_surface *)(uintptr_t)surface, NULL, NULL);
}

void zr_mtl_b_surface_fx6a_stats(uint64_t surface, void *out_48) {
    if (surface && out_48) zr_mtl_surface_fx6a_stats_get((zr_mtl_surface *)(uintptr_t)surface, (zr_mtl_surface_fx6a_stats *)out_48);
}

void zr_mtl_b_surface_target_bytes(uint64_t surface, void *out_24) {
    if (surface && out_24) zr_mtl_surface_target_bytes((zr_mtl_surface *)(uintptr_t)surface, (zr_mtl_target_bytes *)out_24);
}

void zr_mtl_b_get_stats(uint64_t surface, void *out_40) {
    if (surface && out_40) zr_mtl_get_stats((zr_mtl_surface *)(uintptr_t)surface, (zr_mtl_stats *)out_40);
}

void zr_mtl_b_slot_state(uint64_t surface, uint32_t *next_slot, uint32_t *last_slot) {
    if (surface) zr_mtl_slot_state((zr_mtl_surface *)(uintptr_t)surface, next_slot, last_slot);
}

void zr_mtl_b_reset_stats(uint64_t surface, uint64_t epoch_ns) {
    if (surface) zr_mtl_reset_stats((zr_mtl_surface *)(uintptr_t)surface, epoch_ns);
}

uint64_t zr_mtl_b_presented_at(uint64_t surface, uint32_t index) {
    return surface ? zr_mtl_presented_at((zr_mtl_surface *)(uintptr_t)surface, index) : 0;
}

int32_t zr_mtl_b_presented_entry(uint64_t surface, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing) {
    return surface ? (int32_t)zr_mtl_presented_entry((zr_mtl_surface *)(uintptr_t)surface, pidx, out_seq, out_ts, out_timing) : 0;
}

uint64_t zr_mtl_b_last_drawable_ns(uint64_t surface) {
    return surface ? zr_mtl_last_drawable_ns((zr_mtl_surface *)(uintptr_t)surface) : 0;
}

uint64_t zr_mtl_b_last_readback_ns(uint64_t surface) {
    return surface ? zr_mtl_last_readback_ns((zr_mtl_surface *)(uintptr_t)surface) : 0;
}

uint32_t zr_mtl_b_gpu_count(uint64_t surface) {
    return surface ? zr_mtl_gpu_count((zr_mtl_surface *)(uintptr_t)surface) : 0;
}

int32_t zr_mtl_b_gpu_entry(uint64_t surface, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns) {
    return surface ? (int32_t)zr_mtl_gpu_entry((zr_mtl_surface *)(uintptr_t)surface, gidx, out_seq, out_ts, out_gpu_ns) : 0;
}

void zr_mtl_b_surface_note_presented(uint64_t surface, uint32_t seq, uint64_t ts, uint32_t timing) {
    if (surface) zr_mtl_surface_note_presented((zr_mtl_surface *)(uintptr_t)surface, seq, ts, timing);
}

uint32_t zr_mtl_b_surface_present_timing(uint64_t surface) {
    return surface ? zr_mtl_surface_present_timing((zr_mtl_surface *)(uintptr_t)surface) : 0;
}

int32_t zr_mtl_b_surface_wide(uint64_t surface, int32_t on) {
    return surface ? (int32_t)zr_mtl_surface_wide((zr_mtl_surface *)(uintptr_t)surface, on) : 0;
}

void zr_mtl_b_surface_set_transparent(uint64_t surface, int32_t transparent) {
    if (surface) zr_mtl_surface_set_transparent((zr_mtl_surface *)(uintptr_t)surface, transparent);
}

int32_t zr_mtl_b_surface_bind(uint64_t surface, uint64_t layer, uint64_t pre_commit_fn, uint64_t user) {
    return (int32_t)zr_mtl_surface_bind((zr_mtl_surface *)(uintptr_t)surface,
                                        (void *)(uintptr_t)layer,
                                        (zr_mtl_commit_hook)(uintptr_t)pre_commit_fn,
                                        (void *)(uintptr_t)user);
}

uint64_t zr_mtl_b_surface_shown_state(uint64_t surface) {
    return surface ? zr_mtl_surface_shown_state((zr_mtl_surface *)(uintptr_t)surface) : 0;
}

void zr_mtl_b_surface_reset(uint64_t surface) {
    if (surface) zr_mtl_surface_reset((zr_mtl_surface *)(uintptr_t)surface);
}

int32_t zr_mtl_b_surface_unbind(uint64_t surface) {
    return surface ? (int32_t)zr_mtl_surface_unbind((zr_mtl_surface *)(uintptr_t)surface) : 0;
}

uint64_t zr_mtl_b_layer_create(uint64_t ctx, uint32_t w, uint32_t h) {
    return ctx ? (uint64_t)(uintptr_t)zr_mtl_layer_create((zr_mtl *)(uintptr_t)ctx, w, h) : 0;
}

void zr_mtl_b_layer_destroy(uint64_t layer) {
    if (layer) zr_mtl_layer_destroy((void *)(uintptr_t)layer);
}

void zr_mtl_b_surface_effects(uint64_t surface, const void *effects, uint64_t neffects, uint32_t pad,
                              const void *steps, uint64_t nsteps, uint32_t refusal,
                              const void *shades, uint64_t nshades) {
    if (!surface) return;
    zr_mtl_surface_effects((zr_mtl_surface *)(uintptr_t)surface,
                           (neffects > 0) ? (const zr_mtl_effect *)effects : NULL,
                           (uint32_t)neffects,
                           pad,
                           (nsteps > 0) ? (const zr_mtl_step *)steps : NULL,
                           (uint32_t)nsteps,
                           refusal,
                           (nshades > 0) ? (const zr_mtl_shade *)shades : NULL,
                           (uint32_t)nshades);
}

int32_t zr_mtl_b_render(uint64_t surface, const void *instances, uint64_t count,
                        const void *batches, uint64_t nbatches,
                        const void *images, uint64_t nimages,
                        float cr, float cg, float cb, float ca,
                        uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                        uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err_stack[512];
    char *err_p = (err_buf && err_cap > 0) ? err_stack : NULL;
    size_t err_sz = err_p ? sizeof(err_stack) : 0;
    if (err_p) err_p[0] = '\0';
    uint64_t enc = 0, gpu = 0;
    float clear4[4] = { cr, cg, cb, ca };
    int rc = zr_mtl_render((zr_mtl_surface *)(uintptr_t)surface,
                           count > 0 ? instances : NULL, (uint32_t)count,
                           nbatches > 0 ? (const zr_mtl_batch *)batches : NULL, (uint32_t)nbatches,
                           nimages > 0 ? (const zr_mtl_image *)images : NULL, (uint32_t)nimages,
                           clear4, &enc, &gpu, err_p, err_sz);
    if (out_encode_ns) *out_encode_ns = enc;
    if (out_gpu_ns) *out_gpu_ns = gpu;
    if (rc != ZR_MTL_OK && err_p) {
        copy_err_out(err_p, err_buf, err_cap, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    return (int32_t)rc;
}

int32_t zr_mtl_b_render_readback_ptr(uint64_t surface, const void *instances, uint64_t count,
                                     const void *batches, uint64_t nbatches,
                                     const void *images, uint64_t nimages,
                                     float cr, float cg, float cb, float ca,
                                     int32_t straight, uint8_t *out, uint64_t out_len,
                                     uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                     uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err_stack[512];
    char *err_p = (err_buf && err_cap > 0) ? err_stack : NULL;
    size_t err_sz = err_p ? sizeof(err_stack) : 0;
    if (err_p) err_p[0] = '\0';
    uint64_t enc = 0, gpu = 0;
    float clear4[4] = { cr, cg, cb, ca };
    int rc = zr_mtl_render_readback_rgba((zr_mtl_surface *)(uintptr_t)surface,
                                         count > 0 ? instances : NULL, (uint32_t)count,
                                         nbatches > 0 ? (const zr_mtl_batch *)batches : NULL, (uint32_t)nbatches,
                                         nimages > 0 ? (const zr_mtl_image *)images : NULL, (uint32_t)nimages,
                                         clear4, straight, out, (size_t)out_len,
                                         &enc, &gpu, err_p, err_sz);
    if (out_encode_ns) *out_encode_ns = enc;
    if (out_gpu_ns) *out_gpu_ns = gpu;
    if (rc != ZR_MTL_OK && rc != ZR_MTL_ERR_NOT_OPAQUE && err_p) {
        copy_err_out(err_p, err_buf, err_cap, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    return (int32_t)rc;
}

int32_t zr_mtl_b_render_readback(uint64_t surface, const void *instances, uint64_t count,
                                 const void *batches, uint64_t nbatches,
                                 const void *images, uint64_t nimages,
                                 float cr, float cg, float cb, float ca,
                                 int32_t straight, uint8_t *out, uint64_t out_len,
                                 uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                 uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    return zr_mtl_b_render_readback_ptr(surface, instances, count, batches, nbatches, images, nimages,
                                        cr, cg, cb, ca, straight, out, out_len,
                                        out_encode_ns, out_gpu_ns, err_buf, err_cap, out_err_len);
}

uint64_t zr_mtl_b_default_cache_dir(uint8_t *out, uint64_t cap) {
    if (!out || cap == 0) return 0;
    const char *ovr = getenv("ZROWUI_PIPELINE_CACHE_DIR");
    if (ovr != NULL) {
        size_t n = strlen(ovr);
        if (n == 0 || (uint64_t)n > cap) return 0;
        memcpy(out, ovr, n);
        return (uint64_t)n;
    }
    const char *home = getenv("HOME");
    if (!home || home[0] == '\0') return 0;
    int n = snprintf((char *)out, (size_t)cap, "%s/Library/Caches/zrowui/pipelines", home);
    if (n <= 0 || (uint64_t)n >= cap) return 0;
    return (uint64_t)n;
}

int32_t zr_mtl_b_render_async(uint64_t surface, const void *instances, uint64_t count,
                              const void *batches, uint64_t nbatches,
                              const void *images, uint64_t nimages,
                              float cr, float cg, float cb, float ca,
                              uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    float clear4[4] = { cr, cg, cb, ca };
    int rc = zr_mtl_render_async((zr_mtl_surface *)(uintptr_t)surface,
                                 count > 0 ? instances : NULL, (uint32_t)count,
                                 nbatches > 0 ? (const zr_mtl_batch *)batches : NULL, (uint32_t)nbatches,
                                 nimages > 0 ? (const zr_mtl_image *)images : NULL, (uint32_t)nimages,
                                 clear4, err, sizeof(err));
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

int32_t zr_mtl_b_present(uint64_t surface, const void *instances, uint64_t count,
                         const void *batches, uint64_t nbatches,
                         const void *images, uint64_t nimages,
                         float cr, float cg, float cb, float ca,
                         uint32_t want_w, uint32_t want_h, uint32_t mode,
                         uint8_t *capture, uint64_t capture_cap,
                         uint32_t *out_cw, uint32_t *out_ch, uint64_t *out_encode_ns,
                         uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    char err[512] = {0};
    uint32_t cw = 0, ch = 0;
    uint64_t enc = 0;
    float clear4[4] = { cr, cg, cb, ca };
    int rc = zr_mtl_present((zr_mtl_surface *)(uintptr_t)surface,
                            count > 0 ? instances : NULL, (uint32_t)count,
                            nbatches > 0 ? (const zr_mtl_batch *)batches : NULL, (uint32_t)nbatches,
                            nimages > 0 ? (const zr_mtl_image *)images : NULL, (uint32_t)nimages,
                            clear4, want_w, want_h, mode,
                            (capture && capture_cap > 0) ? capture : NULL, (size_t)capture_cap,
                            &cw, &ch, &enc, err, sizeof(err));
    if (out_cw) *out_cw = cw;
    if (out_ch) *out_ch = ch;
    if (out_encode_ns) *out_encode_ns = enc;
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

int32_t zr_mtl_b_readback(uint64_t surface, uint8_t *out, uint64_t out_len) {
    if (!surface || !out || out_len == 0) return ZR_MTL_INVALID;
    return (int32_t)zr_mtl_readback((zr_mtl_surface *)(uintptr_t)surface, out, (size_t)out_len);
}

int32_t zr_mtl_b_readback_ptr(uint64_t surface, uint8_t *out, uint64_t out_len, int32_t straight) {
    if (!surface || !out || out_len == 0 || (out_len & 3u) != 0) return 1;
    int rc = zr_mtl_readback_rgba((zr_mtl_surface *)(uintptr_t)surface, out, (size_t)out_len, straight);
    if (rc == ZR_MTL_OK) return 0;
    if (rc == ZR_MTL_ERR_NOT_OPAQUE) return 2;
    return 1;
}

int32_t zr_mtl_b_effect_reflect(uint64_t ctx, const uint8_t *msl, uint64_t msl_len,
                                uint32_t *out_types, uint64_t out_types_len,
                                uint32_t *out_indices, uint64_t out_indices_len,
                                uint32_t *out_sizes, uint64_t out_sizes_len,
                                uint32_t cap, uint32_t *out_count,
                                uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    zr_mtl_effect_binding tmp[ZR_MTL_EFFECT_MAX_BINDINGS];
    uint32_t count = 0;
    uint64_t lib_ns = 0, pipe_ns = 0;
    char err[512] = {0};
    uint32_t min_len = cap;
    if (out_types_len < (uint64_t)min_len) min_len = (uint32_t)out_types_len;
    if (out_indices_len < (uint64_t)min_len) min_len = (uint32_t)out_indices_len;
    if (out_sizes_len < (uint64_t)min_len) min_len = (uint32_t)out_sizes_len;
    uint32_t eff_cap = (min_len < ZR_MTL_EFFECT_MAX_BINDINGS) ? min_len : ZR_MTL_EFFECT_MAX_BINDINGS;
    int rc = zr_mtl_effect_reflect((zr_mtl *)(uintptr_t)ctx, (const char *)msl, (size_t)msl_len,
                                   tmp, eff_cap, &count, &lib_ns, &pipe_ns, err, sizeof(err));
    if (out_count) *out_count = count;
    if (out_lib_ns) *out_lib_ns = lib_ns;
    if (out_pipe_ns) *out_pipe_ns = pipe_ns;
    if (rc == ZR_MTL_OK) unpack_bindings(tmp, count, out_types, out_indices, out_sizes, eff_cap);
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

int32_t zr_mtl_b_library_system(void) {
#if TARGET_OS_SIMULATOR
    return 2;
#elif TARGET_OS_IOS
    return 1;
#else
    return 0;
#endif
}

int32_t zr_mtl_b_effect_build_prebuilt(uint64_t ctx, const uint8_t *lib, uint64_t lib_len,
                                       uint32_t *out_types, uint64_t out_types_len,
                                       uint32_t *out_indices, uint64_t out_indices_len,
                                       uint32_t *out_sizes, uint64_t out_sizes_len,
                                       uint32_t cap, uint32_t *out_count,
                                       uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                       uint64_t *out_pipeline,
                                       uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    zr_mtl_effect_binding tmp[ZR_MTL_EFFECT_MAX_BINDINGS];
    uint32_t count = 0;
    uint64_t lib_ns = 0, pipe_ns = 0;
    void *pipe = NULL;
    char err[512] = {0};
    uint32_t min_len = cap;
    if (out_types_len < (uint64_t)min_len) min_len = (uint32_t)out_types_len;
    if (out_indices_len < (uint64_t)min_len) min_len = (uint32_t)out_indices_len;
    if (out_sizes_len < (uint64_t)min_len) min_len = (uint32_t)out_sizes_len;
    uint32_t eff_cap = (min_len < ZR_MTL_EFFECT_MAX_BINDINGS) ? min_len : ZR_MTL_EFFECT_MAX_BINDINGS;
    int rc = zr_mtl_effect_build_prebuilt((zr_mtl *)(uintptr_t)ctx, lib, (size_t)lib_len,
                                          tmp, eff_cap, &count, &lib_ns, &pipe_ns, &pipe, err, sizeof(err));
    if (out_count) *out_count = count;
    if (out_lib_ns) *out_lib_ns = lib_ns;
    if (out_pipe_ns) *out_pipe_ns = pipe_ns;
    if (out_pipeline) *out_pipeline = (uint64_t)(uintptr_t)pipe;
    if (rc == ZR_MTL_OK) unpack_bindings(tmp, count, out_types, out_indices, out_sizes, eff_cap);
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

void zr_mtl_b_effect_pipeline_release(uint64_t pipeline) {
    if (pipeline) zr_mtl_effect_pipeline_release((void *)(uintptr_t)pipeline);
}

void zr_mtl_b_effect_pipeline_retain(uint64_t pipeline) {
    if (pipeline) zr_mtl_effect_pipeline_retain((void *)(uintptr_t)pipeline);
}

void zr_mtl_b_effect_drain(uint64_t ctx) {
    if (ctx) zr_mtl_effect_drain((zr_mtl *)(uintptr_t)ctx);
}

void zr_mtl_b_effect_archive_stats(uint64_t ctx, uint32_t *hits, uint32_t *misses, uint32_t *inserts) {
    if (ctx) zr_mtl_effect_archive_stats((zr_mtl *)(uintptr_t)ctx, hits, misses, inserts);
}

int32_t zr_mtl_b_effect_compile_sync(uint64_t ctx, const uint8_t *msl, uint64_t msl_len,
                                     uint64_t *out_pipeline,
                                     uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (out_pipeline) *out_pipeline = 0;
    if (!ctx) { copy_err_out("null metal context", err_buf, err_cap, out_err_len); return ZR_MTL_INVALID; }
    void *pipe = NULL;
    char err[512] = {0};
    int rc = zr_mtl_effect_compile_sync((zr_mtl *)(uintptr_t)ctx, (const char *)msl, (size_t)msl_len, &pipe, err, sizeof(err));
    if (out_pipeline) *out_pipeline = (uint64_t)(uintptr_t)pipe;
    else if (pipe) zr_mtl_effect_pipeline_release(pipe);
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return (int32_t)rc;
}

int32_t zr_mtl_b_plane_pace(uint64_t period, uint64_t work, uint64_t give_back, uint32_t frames, uint32_t *out_late) {
    return (int32_t)zr_mtl_plane_pace(period, work, give_back, frames, out_late);
}

int64_t zr_mtl_b_damage_wrong_px(uint64_t surface,
                                 const void *prev_insts, uint64_t prev_count,
                                 const void *prev_batches, uint64_t prev_nbatches,
                                 const void *curr_insts, uint64_t curr_count,
                                 const void *curr_batches, uint64_t curr_nbatches,
                                 uint32_t w, uint32_t h) {
    if (!surface) return -1;
    return zr_mtl_damage_wrong_px((zr_mtl_surface *)(uintptr_t)surface,
                                  prev_insts, (uint32_t)prev_count, (const zr_mtl_batch *)prev_batches, (uint32_t)prev_nbatches,
                                  curr_insts, (uint32_t)curr_count, (const zr_mtl_batch *)curr_batches, (uint32_t)curr_nbatches, w, h);
}

int32_t zr_mtl_b_damage_probe(uint64_t surface,
                              const void *prev_insts, uint64_t prev_count,
                              const void *prev_batches, uint64_t prev_nbatches,
                              const void *curr_insts, uint64_t curr_count,
                              const void *curr_batches, uint64_t curr_nbatches,
                              uint32_t w, uint32_t h,
                              int32_t *out_has_scroll, int32_t *out_dx, int32_t *out_dy, uint64_t *out_dirty_px) {
    if (!surface) return 0;
    return (int32_t)zr_mtl_damage_probe((zr_mtl_surface *)(uintptr_t)surface,
                                        prev_insts, (uint32_t)prev_count, (const zr_mtl_batch *)prev_batches, (uint32_t)prev_nbatches,
                                        curr_insts, (uint32_t)curr_count, (const zr_mtl_batch *)curr_batches, (uint32_t)curr_nbatches,
                                        w, h, out_has_scroll, out_dx, out_dy, out_dirty_px);
}

int32_t zr_mtl_b_damage_seq_step(uint64_t surface,
                                 const void *insts, uint64_t count,
                                 const void *batches, uint64_t nbatches,
                                 uint32_t w, uint32_t h,
                                 float cr, float cg, float cb, float ca, int32_t mode,
                                 uint32_t *out_consec_full, uint32_t *out_full_probe_skip, int32_t *out_has_snapshot) {
    if (!surface) return 0;
    const float clear[4] = { cr, cg, cb, ca };
    return (int32_t)zr_mtl_damage_seq_step((zr_mtl_surface *)(uintptr_t)surface,
                                           insts, (uint32_t)count, (const zr_mtl_batch *)batches, (uint32_t)nbatches,
                                           w, h, clear, (int)mode,
                                           out_consec_full, out_full_probe_skip, out_has_snapshot);
}

int32_t zr_mtl_b_clear_rect_probe(uint64_t surface, uint32_t w, uint32_t h,
                                  float cr, float cg, float cb, float ca,
                                  uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh,
                                  uint8_t *out, uint64_t out_len) {
    if (!surface) return ZR_MTL_NO_DEVICE;
    const float clear[4] = { cr, cg, cb, ca };
    return (int32_t)zr_mtl_clear_rect_probe((zr_mtl_surface *)(uintptr_t)surface, w, h, clear, sx, sy, sw, sh, out, (size_t)out_len);
}

int32_t zr_mtl_b_effect_compile_slot(uint64_t ctx, uint32_t slot, const uint8_t *msl, uint64_t msl_len) {
    if (!ctx || slot >= ZR_MTL_MAX_EFFECTS) return ZR_MTL_INVALID;
    return (int32_t)zr_mtl_effect_compile_slot((zr_mtl *)(uintptr_t)ctx, slot, (const char *)msl, (size_t)msl_len);
}

int32_t zr_mtl_b_effect_prebuilt_slot(uint64_t ctx, uint32_t slot, const uint8_t *lib, uint64_t lib_len) {
    if (!ctx || slot >= ZR_MTL_MAX_EFFECTS) return ZR_MTL_INVALID;
    return (int32_t)zr_mtl_effect_prebuilt_slot((zr_mtl *)(uintptr_t)ctx, slot, lib, (size_t)lib_len);
}

int32_t zr_mtl_b_effect_take_slot(uint64_t ctx, uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                  uint32_t *out_types, uint64_t out_types_len,
                                  uint32_t *out_indices, uint64_t out_indices_len,
                                  uint32_t *out_sizes, uint64_t out_sizes_len,
                                  uint32_t cap, uint32_t *out_count,
                                  uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len) {
    if (!ctx || slot >= ZR_MTL_MAX_EFFECTS) return 0;
    int status = 0;
    void *pipe = NULL;
    uint32_t count = 0;
    uint64_t lib_ns = 0;
    uint64_t pipe_ns = 0;
    zr_mtl_effect_binding tmp[ZR_MTL_EFFECT_MAX_BINDINGS];
    char err[512] = {0};
    int done = zr_mtl_effect_take_slot((zr_mtl *)(uintptr_t)ctx, slot, &status, &pipe,
                                       tmp, ZR_MTL_EFFECT_MAX_BINDINGS, &count,
                                       &lib_ns, &pipe_ns, err, sizeof(err));
    if (!done) return 0;

    uint32_t eff_cap = cap;
    if (out_types_len < (uint64_t)eff_cap) eff_cap = (uint32_t)out_types_len;
    if (out_indices_len < (uint64_t)eff_cap) eff_cap = (uint32_t)out_indices_len;
    if (out_sizes_len < (uint64_t)eff_cap) eff_cap = (uint32_t)out_sizes_len;
    if (out_status) *out_status = (int32_t)status;
    if (out_pipeline) *out_pipeline = (uint64_t)(uintptr_t)pipe;
    else if (pipe) zr_mtl_effect_pipeline_release(pipe);
    if (out_count) *out_count = count;
    if (out_lib_ns) *out_lib_ns = lib_ns;
    if (out_pipe_ns) *out_pipe_ns = pipe_ns;
    if (status == ZR_MTL_OK) unpack_bindings(tmp, count, out_types, out_indices, out_sizes, eff_cap);
    copy_err_out(err, err_buf, err_cap, out_err_len);
    return 1;
}

uint64_t zr_mtl_b_bytes_ptr(const uint8_t *buf, uint64_t len) {
    return (len > 0 && buf) ? (uint64_t)(uintptr_t)buf : 0;
}

uint64_t zr_mtl_b_u32_ptr(const uint32_t *buf, uint64_t len) {
    return (len > 0 && buf) ? (uint64_t)(uintptr_t)buf : 0;
}
