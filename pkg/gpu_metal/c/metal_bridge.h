// Thin C bridge adapting Blood opaque u64 handles and slice (ptr, len) pairs to metal_offscreen.h.
// Zero std.Unsafe required in Blood; zero foreign GCD threads entering the Blood runtime.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Prep
int32_t zr_mtl_b_prepare(const uint8_t *msl, uint64_t msl_len, const uint8_t *lib, uint64_t lib_len,
                         uint32_t lib_state, const uint8_t *cache_dir, uint64_t cache_dir_len,
                         int32_t held, uint64_t *out_prep);
int32_t zr_mtl_b_prepare_embedded(const uint8_t *cache_dir, uint64_t cache_dir_len,
                                  int32_t held, int32_t defer_archive, uint64_t *out_prep);
void zr_mtl_b_prewarm_embedded(const uint8_t *cache_dir, uint64_t cache_dir_len, int32_t defer_archive);
void zr_mtl_b_prep_unhold(uint64_t prep);
int32_t zr_mtl_b_prep_wait(uint64_t prep, uint32_t timeout_ms);
uint64_t zr_mtl_b_prep_device(uint64_t prep);
void zr_mtl_b_prep_info(uint64_t prep, uint32_t *out_state, int32_t *out_status, uint32_t *out_archive,
                        uint32_t *out_library, uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                        uint64_t *out_ready_ns, uint64_t *out_archive_bytes,
                        uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
uint64_t zr_mtl_b_prep_function_names(uint64_t prep, uint8_t *out, uint64_t cap);
void zr_mtl_b_prep_flush(uint64_t prep);
void zr_mtl_b_prep_release(uint64_t prep);

// Device / Context
int32_t zr_mtl_b_create(const uint8_t *msl, uint64_t msl_len, uint64_t prep,
                        uint32_t w, uint32_t h, uint32_t stride, uint32_t max_instances,
                        uint64_t *out_ctx, uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_mtl_b_destroy(uint64_t ctx);
uint64_t zr_mtl_b_device(uint64_t ctx);
int32_t zr_mtl_b_device_lost(uint64_t ctx);
uint64_t zr_mtl_b_main_surface(uint64_t ctx);
void zr_mtl_b_pipelines_configure(uint64_t ctx, int32_t sync, uint64_t fail_mask);
void zr_mtl_b_pipelines_wait(uint64_t ctx);
void zr_mtl_b_pipeline_stats(uint64_t ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks);

// Atlas & images
int32_t zr_mtl_b_set_atlas(uint64_t ctx, uint32_t which, uint32_t w, uint32_t h,
                           const uint8_t *pixels, uint64_t pixels_len,
                           uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_mtl_b_update_atlas(uint64_t ctx, uint32_t which, uint32_t full_w, uint32_t full_h,
                              uint32_t x, uint32_t y, uint32_t w, uint32_t h, int32_t replace,
                              const uint8_t *pixels, uint64_t pixels_len,
                              uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_mtl_b_atlas_set_create(uint64_t ctx, uint64_t *out_set,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_mtl_b_atlas_set_swap(uint64_t ctx, uint64_t set);
void zr_mtl_b_atlas_set_destroy(uint64_t ctx, uint64_t set);
void zr_mtl_b_image_stats(uint64_t ctx, void *out_120);
void zr_mtl_b_fx6a_stats(uint64_t ctx, void *out_104);
void zr_mtl_b_image_limits(uint64_t ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes);
void zr_mtl_b_image_forget(uint64_t ctx, const uint64_t *keys, uint64_t n);
void zr_mtl_b_image_retain_only(uint64_t ctx, const uint64_t *keys, uint64_t n);
uint32_t zr_mtl_b_image_take_uploaded(uint64_t ctx, uint64_t *out, uint64_t cap);
int32_t zr_mtl_b_image_update(uint64_t ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format,
                              const uint8_t *pixels, uint64_t pixels_len);

// Surface lifecycle, rendering & readback
int32_t zr_mtl_b_surface_create(uint64_t ctx, uint32_t w, uint32_t h, uint64_t *out_surface,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_mtl_b_surface_destroy(uint64_t surface);
int32_t zr_mtl_b_resize_target(uint64_t surface, uint32_t w, uint32_t h,
                               uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_mtl_b_surface_gate(uint64_t surface, int32_t armed);
int32_t zr_mtl_b_surface_wait_idle(uint64_t surface, uint32_t timeout_ms);
int32_t zr_mtl_b_surface_fx6a_idle(uint64_t surface);
void zr_mtl_b_surface_fx6a_stats(uint64_t surface, void *out_48);
void zr_mtl_b_surface_target_bytes(uint64_t surface, void *out_24);
void zr_mtl_b_get_stats(uint64_t surface, void *out_40);
void zr_mtl_b_slot_state(uint64_t surface, uint32_t *next_slot, uint32_t *last_slot);
void zr_mtl_b_reset_stats(uint64_t surface, uint64_t epoch_ns);
uint64_t zr_mtl_b_presented_at(uint64_t surface, uint32_t index);
int32_t zr_mtl_b_presented_entry(uint64_t surface, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing);
uint64_t zr_mtl_b_last_drawable_ns(uint64_t surface);
uint64_t zr_mtl_b_last_readback_ns(uint64_t surface);
uint32_t zr_mtl_b_gpu_count(uint64_t surface);
int32_t zr_mtl_b_gpu_entry(uint64_t surface, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns);
void zr_mtl_b_surface_note_presented(uint64_t surface, uint32_t seq, uint64_t ts, uint32_t timing);
uint32_t zr_mtl_b_surface_present_timing(uint64_t surface);
int32_t zr_mtl_b_surface_wide(uint64_t surface, int32_t on);
void zr_mtl_b_surface_set_transparent(uint64_t surface, int32_t transparent);
uint64_t zr_mtl_b_surface_shown_state(uint64_t surface);
void zr_mtl_b_surface_reset(uint64_t surface);
int32_t zr_mtl_b_surface_bind(uint64_t surface, uint64_t layer, uint64_t pre_commit_fn, uint64_t user);
int32_t zr_mtl_b_surface_unbind(uint64_t surface);
uint64_t zr_mtl_b_layer_create(uint64_t ctx, uint32_t w, uint32_t h);
void zr_mtl_b_layer_destroy(uint64_t layer);

void zr_mtl_b_surface_effects(uint64_t surface, const void *effects, uint64_t neffects, uint32_t pad,
                              const void *steps, uint64_t nsteps, uint32_t refusal,
                              const void *shades, uint64_t nshades);
int32_t zr_mtl_b_render(uint64_t surface, const void *instances, uint64_t count,
                        const void *batches, uint64_t nbatches,
                        const void *images, uint64_t nimages,
                        float cr, float cg, float cb, float ca,
                        uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                        uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_mtl_b_render_async(uint64_t surface, const void *instances, uint64_t count,
                              const void *batches, uint64_t nbatches,
                              const void *images, uint64_t nimages,
                              float cr, float cg, float cb, float ca,
                              uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_mtl_b_present(uint64_t surface, const void *instances, uint64_t count,
                         const void *batches, uint64_t nbatches,
                         const void *images, uint64_t nimages,
                         float cr, float cg, float cb, float ca,
                         uint32_t want_w, uint32_t want_h, uint32_t mode,
                         uint8_t *capture, uint64_t capture_cap,
                         uint32_t *out_cw, uint32_t *out_ch, uint64_t *out_encode_ns,
                         uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
int32_t zr_mtl_b_readback(uint64_t surface, uint8_t *out, uint64_t out_len);
// Reads offscreen BGRA8 pixels directly into caller's `out` buffer and converts in place to
// opaque RGBA8 (straight == 0) or straight-alpha RGBA8 (straight != 0).
// Returns 0 = OK, 1 = Invalid, 2 = NotOpaque.
int32_t zr_mtl_b_readback_ptr(uint64_t surface, uint8_t *out, uint64_t out_len, int32_t straight);
// Single-CB render + GPU blit + single-pass ARM64 NEON BGRA->RGBA directly into `out`.
// Returns ZR_MTL_OK (0), ZR_MTL_ERR_NOT_OPAQUE (10), or ZR_MTL_* (1..9).
int32_t zr_mtl_b_render_readback_ptr(uint64_t surface, const void *instances, uint64_t count,
                                     const void *batches, uint64_t nbatches,
                                     const void *images, uint64_t nimages,
                                     float cr, float cg, float cb, float ca,
                                     int32_t straight, uint8_t *out, uint64_t out_len,
                                     uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                     uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
// Slice-accepting variant of zr_mtl_b_render_readback_ptr for Blood callers.
int32_t zr_mtl_b_render_readback(uint64_t surface, const void *instances, uint64_t count,
                                 const void *batches, uint64_t nbatches,
                                 const void *images, uint64_t nimages,
                                 float cr, float cg, float cb, float ca,
                                 int32_t straight, uint8_t *out, uint64_t out_len,
                                 uint64_t *out_encode_ns, uint64_t *out_gpu_ns,
                                 uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
// Resolves ZROWUI_PIPELINE_CACHE_DIR or $HOME/Library/Caches/zrowui/pipelines into `out`.
uint64_t zr_mtl_b_default_cache_dir(uint8_t *out, uint64_t cap);

// Effect programs (reflection + prebuilt + async slot polling without foreign runtime entry)
int32_t zr_mtl_b_effect_reflect(uint64_t ctx, const uint8_t *msl, uint64_t msl_len,
                                uint32_t *out_types, uint64_t out_types_len,
                                uint32_t *out_indices, uint64_t out_indices_len,
                                uint32_t *out_sizes, uint64_t out_sizes_len,
                                uint32_t cap, uint32_t *out_count,
                                uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
// The system a .metallib has to be made for: 0 macOS, 1 iOS, 2 the simulator of iOS.
int32_t zr_mtl_b_library_system(void);
int32_t zr_mtl_b_effect_build_prebuilt(uint64_t ctx, const uint8_t *lib, uint64_t lib_len,
                                       uint32_t *out_types, uint64_t out_types_len,
                                       uint32_t *out_indices, uint64_t out_indices_len,
                                       uint32_t *out_sizes, uint64_t out_sizes_len,
                                       uint32_t cap, uint32_t *out_count,
                                       uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                       uint64_t *out_pipeline,
                                       uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
void zr_mtl_b_effect_pipeline_release(uint64_t pipeline);
void zr_mtl_b_effect_pipeline_retain(uint64_t pipeline);
void zr_mtl_b_effect_drain(uint64_t ctx);
void zr_mtl_b_effect_archive_stats(uint64_t ctx, uint32_t *hits, uint32_t *misses, uint32_t *inserts);

// Synchronous effect compile (does not contend with async slots).
int32_t zr_mtl_b_effect_compile_sync(uint64_t ctx, const uint8_t *msl, uint64_t msl_len,
                                     uint64_t *out_pipeline,
                                     uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);

// Per-context async effect helper: slot in [0, 64), caller owns pipeline once retrieved via zr_mtl_b_effect_take_slot.
int32_t zr_mtl_b_effect_compile_slot(uint64_t ctx, uint32_t slot, const uint8_t *msl, uint64_t msl_len);
int32_t zr_mtl_b_effect_prebuilt_slot(uint64_t ctx, uint32_t slot, const uint8_t *lib, uint64_t lib_len);
int32_t zr_mtl_b_plane_pace(uint64_t period, uint64_t work, uint64_t give_back, uint32_t frames, uint32_t *out_late);
int64_t zr_mtl_b_damage_wrong_px(uint64_t surface,
                                 const void *prev_insts, uint64_t prev_count,
                                 const void *prev_batches, uint64_t prev_nbatches,
                                 const void *curr_insts, uint64_t curr_count,
                                 const void *curr_batches, uint64_t curr_nbatches,
                                 uint32_t w, uint32_t h);
int32_t zr_mtl_b_damage_probe(uint64_t surface,
                              const void *prev_insts, uint64_t prev_count,
                              const void *prev_batches, uint64_t prev_nbatches,
                              const void *curr_insts, uint64_t curr_count,
                              const void *curr_batches, uint64_t curr_nbatches,
                              uint32_t w, uint32_t h,
                              int32_t *out_has_scroll, int32_t *out_dx, int32_t *out_dy, uint64_t *out_dirty_px);
int32_t zr_mtl_b_damage_seq_step(uint64_t surface,
                                 const void *insts, uint64_t count,
                                 const void *batches, uint64_t nbatches,
                                 uint32_t w, uint32_t h,
                                 float cr, float cg, float cb, float ca, int32_t mode,
                                 uint32_t *out_consec_full, uint32_t *out_full_probe_skip, int32_t *out_has_snapshot);
int32_t zr_mtl_b_clear_rect_probe(uint64_t surface, uint32_t w, uint32_t h,
                                  float cr, float cg, float cb, float ca,
                                  uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh,
                                  uint8_t *out, uint64_t out_len);

// Returns 0 = pending, 1 = completed (fills outputs and resets slot to idle).
int32_t zr_mtl_b_effect_take_slot(uint64_t ctx, uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                  uint32_t *out_types, uint64_t out_types_len,
                                  uint32_t *out_indices, uint64_t out_indices_len,
                                  uint32_t *out_sizes, uint64_t out_sizes_len,
                                  uint32_t cap, uint32_t *out_count,
                                  uint64_t *out_lib_ns, uint64_t *out_pipe_ns,
                                  uint8_t *err_buf, uint64_t err_cap, uint64_t *out_err_len);
// Helper to obtain a non-null pointer to a Blood byte buffer (for ImageRef.pixels in tests/renderers).
uint64_t zr_mtl_b_bytes_ptr(const uint8_t *buf, uint64_t len);
uint64_t zr_mtl_b_u32_ptr(const uint32_t *buf, uint64_t len);
