// Thin self-contained C trampoline for Vulkan 1.1+ dlopen & indirect proc-addr dispatch.
// Keeps Blood completely free of @indirect inside @export and std.Unsafe.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Bridge status codes (positive = refusal before Vulkan device creation).
#define ZR_VK_BRIDGE_OK 0
#define ZR_VK_BRIDGE_UNAVAILABLE 1
#define ZR_VK_BRIDGE_MISSING_SYMBOL 2
#define ZR_VK_BRIDGE_MISSING_GLOBAL 3
#define ZR_VK_BRIDGE_INVALID_ARG 4
#define ZR_VK_BRIDGE_OOM 5
#define ZR_VK_BRIDGE_VK_ERROR 6

// Layout check exported for Blood unit tests (mirrors VkAndroidSurfaceCreateInfoKHR).
uint32_t zr_vk_android_create_info_size(void);
uint32_t zr_vk_android_create_info_align(void);
uint32_t zr_vk_android_create_info_window_offset(void);

// Default loader soname on this platform ("libvulkan.so.1" Linux, "libvulkan.so" Android, "vulkan-1.dll" Windows, "" macOS).
uint64_t zr_vk_default_soname_copy(uint8_t *out, uint64_t out_cap);

// Loader lifecycle (dlopen + vkGetInstanceProcAddr + global command table).
int32_t zr_vk_loader_open(const uint8_t *soname, uint64_t soname_len, uint64_t *out_loader,
                          uint8_t *detail_buf, uint64_t detail_cap, uint64_t *out_detail_len);
void zr_vk_loader_close(uint64_t loader);
int32_t zr_vk_loader_instance_version(uint64_t loader, uint32_t *out_api);
int32_t zr_vk_loader_has_layer(uint64_t loader, const uint8_t *name, uint64_t name_len, int32_t *out_has);
int32_t zr_vk_loader_has_ext(uint64_t loader, const uint8_t *layer, uint64_t layer_len,
                             const uint8_t *name, uint64_t name_len, int32_t *out_has);

// Global validation counter (fed by C debug-utils messenger without entering Blood runtime).
void zr_vk_validation_note(const uint8_t *msg, uint64_t msg_len);
uint32_t zr_vk_validation_take(uint8_t *out_first, uint64_t out_cap, uint64_t *out_len);

// Instance lifecycle & capabilities.
int32_t zr_vk_inst_create(uint64_t loader, uint32_t api_version, int32_t want_validation,
                          int32_t allow_headless, uint64_t *out_inst,
                          uint32_t *out_caps_mask, int32_t *out_vk_result,
                          uint8_t *detail_buf, uint64_t detail_cap, uint64_t *out_detail_len);
void zr_vk_inst_destroy(uint64_t inst);
uint32_t zr_vk_inst_caps(uint64_t inst);
int32_t zr_vk_inst_enum_phys(uint64_t inst, uint64_t *out_phys, uint64_t out_cap, uint32_t *out_count);
int32_t zr_vk_inst_inspect_phys(uint64_t inst, uint64_t phys,
                                uint32_t *out_u32_16, size_t out_u32_len,
                                uint8_t *out_uuid_16, size_t out_uuid_len,
                                uint8_t *out_name_256, size_t out_name_len,
                                uint8_t *out_driver_name_256, size_t out_driver_name_len,
                                uint8_t *out_driver_info_256, size_t out_driver_info_len,
                                uint32_t *out_limits_u32_4, size_t out_limits_len,
                                float *out_timestamp_period, uint64_t *out_non_coherent_atom,
                                uint64_t *out_max_storage_range, uint32_t *out_queue_count);
int32_t zr_vk_inst_phys_queue_families(uint64_t inst, uint64_t phys,
                                       uint32_t *out_flags_count_ts, size_t out_buf_len,
                                       uint32_t max_families, uint32_t *out_count);
int32_t zr_vk_inst_phys_memory_props(uint64_t inst, uint64_t phys,
                                     uint32_t *out_type_count,
                                     uint32_t *out_type_flags_32, size_t out_type_flags_len);

// Background device preparation thread (loader + instance + physical selection + logical device).
uint64_t zr_vk_bg_prep_start(uint32_t api_version, int32_t want_validation, int32_t allow_headless, uint64_t wake_fn_ptr);
int32_t zr_vk_bg_prep_poll(uint64_t job);
int32_t zr_vk_bg_prep_take(uint64_t job,
                           uint64_t *out_inst, uint64_t *out_phys, uint64_t *out_dev,
                           uint32_t *out_qfam, uint32_t *out_inst_api, uint32_t *out_inst_caps,
                           int32_t *out_sc_ok,
                           uint32_t *out_u32_16, size_t out_u32_len,
                           uint8_t *out_uuid_16, size_t out_uuid_len,
                           uint8_t *out_name_256, size_t out_name_len,
                           uint8_t *out_dname_256, size_t out_dname_len,
                           uint8_t *out_dinfo_256, size_t out_dinfo_len,
                           uint32_t *out_limits_4, size_t out_limits_len,
                           float *out_ts_period, uint64_t *out_atom, uint64_t *out_max_ssbo,
                           uint32_t *out_ts_bits, uint32_t *out_mem_count,
                           uint32_t *out_mem_flags_32, size_t out_mem_flags_len);
void zr_vk_bg_prep_cancel(uint64_t job);

// Logical device creation & teardown.
int32_t zr_vk_dev_create(uint64_t inst, uint64_t phys, uint32_t queue_family,
                         int32_t cache_control, int32_t cache_control_ext,
                         int32_t dual_src_blend, int32_t swapchain,
                         uint64_t *out_dev, int32_t *out_swapchain_ok,
                         int32_t *out_vk_result, uint8_t *detail_buf, uint64_t detail_cap,
                         uint64_t *out_detail_len);
void zr_vk_dev_destroy(uint64_t dev);
int32_t zr_vk_dev_wait_idle(uint64_t dev);

// Memory, buffers, images, views, framebuffers, samplers.
int32_t zr_vk_mem_alloc_image(uint64_t dev, uint32_t type_index, uint64_t size, uint64_t image, uint64_t *out_mem);
void zr_vk_mem_free(uint64_t dev, uint64_t mem);
int32_t zr_vk_import_live(uint64_t dev, uint64_t buffer, uint32_t w, uint32_t h, uint64_t *out_image, uint64_t *out_mem, uint64_t *out_size);
int32_t zr_vk_import_live_fmt(uint64_t dev, uint64_t buffer, uint32_t w, uint32_t h, uint64_t *out_image, uint64_t *out_mem, uint64_t *out_size, int32_t *out_format);
void zr_vk_cmd_acquire_live(uint64_t dev, uint64_t cb, uint64_t image, uint32_t queue_family);
void zr_vk_cmd_release_live(uint64_t dev, uint64_t cb, uint64_t image, uint32_t queue_family);
int32_t zr_vk_make_image(uint64_t dev, uint32_t w, uint32_t h, int32_t format, uint32_t usage,
                         uint64_t *out_image, uint64_t *out_size, uint64_t *out_align,
                         uint32_t *out_type_bits, int32_t *out_dedicated);
int32_t zr_vk_bind_image_memory(uint64_t dev, uint64_t image, uint64_t mem, uint64_t offset);
int32_t zr_vk_make_image_view(uint64_t dev, uint64_t image, int32_t format, uint64_t *out_view);
void zr_vk_destroy_image_view(uint64_t dev, uint64_t view);
void zr_vk_destroy_image(uint64_t dev, uint64_t image);
int32_t zr_vk_make_host_buffer(uint64_t dev, uint64_t size, uint32_t usage,
                               const uint32_t *type_flags_32, size_t type_count,
                               uint32_t prefer_flags, uint64_t *out_buf, uint64_t *out_mem,
                               uint64_t *out_mapped, int32_t *out_coherent);
void zr_vk_free_host_buffer(uint64_t dev, uint64_t buf, uint64_t mem, uint64_t mapped);
int32_t zr_vk_flush_memory(uint64_t dev, uint64_t mem);
int32_t zr_vk_invalidate_memory(uint64_t dev, uint64_t mem);
int32_t zr_vk_mapped_write(uint64_t mapped, uint64_t offset, const uint8_t *src, uint64_t src_len);
int32_t zr_vk_mapped_write_instances(uint64_t mapped, const void *instances, uint64_t count);  // rows of 64 bytes, from the start
uint64_t zr_vk_instances_ptr(const void *instances, uint64_t count);
int32_t zr_vk_mapped_write_from_ptr(uint64_t mapped, uint64_t offset, uint64_t src_ptr, uint64_t src_len);
uint64_t zr_vk_bytes_ptr(const uint8_t *buf, uint64_t len);  // the address for `ImageRef.pixels`
int32_t zr_vk_mapped_zero(uint64_t mapped, uint64_t offset, uint64_t len);
int32_t zr_vk_mapped_read(uint64_t mapped, uint64_t offset, uint8_t *dst, uint64_t dst_len);

// Descriptors, samplers, layouts, render passes, framebuffers.
int32_t zr_vk_make_sampler(uint64_t dev, int32_t clamp_to_border, uint64_t *out_sampler);
void zr_vk_destroy_sampler(uint64_t dev, uint64_t sampler);
int32_t zr_vk_make_layouts(uint64_t dev, uint64_t *out_handles_13, size_t out_handles_len);
void zr_vk_destroy_layouts(uint64_t dev, const uint64_t *handles_13, size_t handles_len);
int32_t zr_vk_make_render_pass(uint64_t dev, int32_t format, int32_t load, int32_t scratch, uint64_t *out_rp);
void zr_vk_destroy_render_pass(uint64_t dev, uint64_t rp);
int32_t zr_vk_make_framebuffer(uint64_t dev, uint64_t rp, uint64_t view, uint32_t w, uint32_t h, uint64_t *out_fb);
void zr_vk_destroy_framebuffer(uint64_t dev, uint64_t fb);
int32_t zr_vk_make_desc_pool(uint64_t dev, uint32_t max_sets,
                             const uint32_t *types, size_t types_len,
                             const uint32_t *counts, size_t counts_len,
                             uint32_t n_sizes, uint64_t *out_pool);
int32_t zr_vk_reset_desc_pool(uint64_t dev, uint64_t pool);
void zr_vk_destroy_desc_pool(uint64_t dev, uint64_t pool);
int32_t zr_vk_alloc_desc_sets(uint64_t dev, uint64_t pool,
                              const uint64_t *layouts, size_t layouts_len,
                              uint32_t count,
                              uint64_t *out_sets, size_t out_sets_len);
void zr_vk_update_desc_set0(uint64_t dev, uint64_t set0, uint64_t buf, uint64_t mask_view, uint64_t color_view);
void zr_vk_update_desc_set1_levels(uint64_t dev, uint64_t set1, const uint64_t *views, size_t count, int32_t layout);
void zr_vk_update_desc_image_pair(uint64_t dev, uint64_t set, uint64_t src_view, int32_t src_layout, uint64_t dst_view, int32_t dst_layout);
void zr_vk_update_desc_combined_sampler(uint64_t dev, uint64_t set, uint32_t binding, uint64_t view, int32_t layout);
void zr_vk_update_desc_shade(uint64_t dev, uint64_t set0, uint64_t set1, uint64_t ubo,
                             uint64_t builtins_off, uint64_t builtins_size,
                             uint64_t block_off, uint64_t block_size,
                             uint32_t input_mask,
                             const uint64_t *views_6, size_t views_len,
                             const int32_t *layouts_6, size_t layouts_len);

// Shader modules, pipeline cache & pipelines.
uint64_t zr_vk_embedded_cache_name(uint32_t vendor_id, uint32_t device_id, uint32_t driver_version,
                                   const uint8_t *uuid_16, size_t uuid_len,
                                   uint8_t *out_buf, size_t out_cap);
int32_t zr_vk_make_shader_module(uint64_t dev, const uint8_t *code, uint64_t code_len, uint64_t *out_mod);
int32_t zr_vk_make_shader_module_ptr(uint64_t dev, uint64_t code_ptr, uint64_t code_len, uint64_t *out_mod);
void zr_vk_destroy_shader_module(uint64_t dev, uint64_t mod);
int32_t zr_vk_make_pipeline_cache(uint64_t dev, const uint8_t *initial, uint64_t initial_len, uint64_t *out_cache);
void zr_vk_destroy_pipeline_cache(uint64_t dev, uint64_t cache);
int32_t zr_vk_get_pipeline_cache_data(uint64_t dev, uint64_t cache, uint8_t *out, uint64_t out_cap, uint64_t *out_size);
int32_t zr_vk_make_graphics_pipeline(uint64_t dev, uint64_t cache, uint64_t layout, uint64_t rp,
                                     uint64_t vert_mod, uint64_t frag_mod,
                                     int32_t use_spec, const uint32_t *spec_7, size_t spec_len,
                                     uint32_t blend_mode, uint64_t *out_pipe);
int32_t zr_vk_make_compute_pipeline(uint64_t dev, uint64_t cache, uint64_t layout, uint64_t shader_mod,
                                    uint64_t *out_pipe);
void zr_vk_destroy_pipeline(uint64_t dev, uint64_t pipe);
uint32_t zr_vk_pipelines_asked(uint64_t dev);

// Pipelines made on threads, vk_builder.c.
uint64_t zr_vk_builder_new(uint64_t dev, uint64_t cache, const uint8_t *path, size_t path_len);
uint32_t zr_vk_builder_add(uint64_t builder, uint32_t lane, uint64_t layout, uint64_t rp, uint64_t vert, uint64_t frag, int32_t owns,
                           const uint32_t *spec, size_t spec_len, uint32_t blend);
int32_t zr_vk_builder_look(uint64_t builder, uint32_t ticket, uint64_t *out_pipe);
uint32_t zr_vk_builder_over(uint64_t builder);
uint64_t zr_vk_builder_wait(uint64_t builder, uint32_t seen, uint64_t patience_ns);
void zr_vk_builder_wake(uint64_t builder, uint32_t seen, uint64_t wake_fn);
void zr_vk_builder_stop(uint64_t builder);
void zr_vk_builder_end(uint64_t builder);
int32_t zr_vk_write_cache_file(const uint8_t *path, size_t path_len, const uint8_t *data, size_t len);
int64_t zr_vk_read_cache_file(const uint8_t *path, size_t path_len, uint8_t *out, size_t cap);
void zr_vk_remove_cache_file(const uint8_t *path, size_t path_len);
// `now_s`: seconds since 1970.
void zr_vk_drop_old_cache_files(const uint8_t *path, size_t path_len, int64_t now_s);
size_t zr_vk_default_cache_dir(uint8_t *out, size_t cap);

// Command pools, buffers, sync, queries, queue submit.
int32_t zr_vk_make_cmd_pool(uint64_t dev, uint32_t queue_family, uint64_t *out_pool);
int32_t zr_vk_reset_cmd_pool(uint64_t dev, uint64_t pool);
void zr_vk_destroy_cmd_pool(uint64_t dev, uint64_t pool);
int32_t zr_vk_alloc_cmd_buf(uint64_t dev, uint64_t pool, uint64_t *out_cb);
int32_t zr_vk_begin_cmd_buf(uint64_t dev, uint64_t cb);
int32_t zr_vk_end_cmd_buf(uint64_t dev, uint64_t cb);
int32_t zr_vk_make_fence(uint64_t dev, uint64_t *out_fence);
int32_t zr_vk_reset_fence(uint64_t dev, uint64_t fence);
int32_t zr_vk_wait_fence(uint64_t dev, uint64_t fence, uint64_t timeout_ns);
void zr_vk_destroy_fence(uint64_t dev, uint64_t fence);
int32_t zr_vk_make_semaphore(uint64_t dev, uint64_t *out_sem);
void zr_vk_destroy_semaphore(uint64_t dev, uint64_t sem);
int32_t zr_vk_make_query_pool(uint64_t dev, uint32_t count, uint64_t *out_qp);
void zr_vk_destroy_query_pool(uint64_t dev, uint64_t qp);
int32_t zr_vk_get_query_timestamps(uint64_t dev, uint64_t qp, uint64_t *out_t0, uint64_t *out_t1);
int32_t zr_vk_queue_submit(uint64_t dev, uint64_t upload_cb, uint64_t cb,
                           uint64_t wait_sem, uint64_t signal_sem, uint64_t fence);

// Command recording.
void zr_vk_cmd_reset_queries(uint64_t dev, uint64_t cb, uint64_t qp, uint32_t first, uint32_t count);
void zr_vk_cmd_write_timestamp(uint64_t dev, uint64_t cb, uint32_t stage, uint64_t qp, uint32_t query);
void zr_vk_cmd_image_barrier(uint64_t dev, uint64_t cb, uint32_t src_stage, uint32_t dst_stage,
                             uint32_t src_access, uint32_t dst_access,
                             int32_t old_layout, int32_t new_layout, uint64_t image);
void zr_vk_cmd_buffer_barrier(uint64_t dev, uint64_t cb, uint32_t src_stage, uint32_t dst_stage,
                              uint32_t src_access, uint32_t dst_access, uint64_t buf);
void zr_vk_cmd_copy_buf_to_image(uint64_t dev, uint64_t cb, uint64_t buf, uint64_t image,
                                 int32_t x, int32_t y, uint32_t w, uint32_t h);
void zr_vk_cmd_image_to_image(uint64_t dev, uint64_t cb, uint64_t src, uint64_t dst, uint32_t w, uint32_t h, int32_t convert);
void zr_vk_cmd_clear_bottom_corners(uint64_t dev, uint64_t cb, uint64_t zero_buf, uint32_t zero_bytes,
                                    uint64_t dst, uint32_t w, uint32_t h, float radius_px);
void zr_vk_cmd_copy_image_to_buf(uint64_t dev, uint64_t cb, uint64_t image, uint64_t buf,
                                 uint32_t w, uint32_t h);
void zr_vk_cmd_begin_render_pass(uint64_t dev, uint64_t cb, uint64_t rp, uint64_t fb,
                                 uint32_t w, uint32_t h, float cr, float cg, float cb_c, float ca);
void zr_vk_cmd_end_render_pass(uint64_t dev, uint64_t cb);
void zr_vk_cmd_bind_pipeline(uint64_t dev, uint64_t cb, int32_t bind_point, uint64_t pipe);
void zr_vk_cmd_bind_desc_sets(uint64_t dev, uint64_t cb, int32_t bind_point, uint64_t layout,
                              uint32_t first_set, const uint64_t *sets, size_t sets_len, uint32_t count);
void zr_vk_cmd_push_constants(uint64_t dev, uint64_t cb, uint64_t layout, uint32_t stage_flags,
                              uint32_t offset, const uint8_t *data, uint64_t len);
void zr_vk_cmd_set_viewport(uint64_t dev, uint64_t cb, float x, float y, float w, float h);
void zr_vk_cmd_set_scissor(uint64_t dev, uint64_t cb, int32_t x, int32_t y, uint32_t w, uint32_t h);
void zr_vk_cmd_draw(uint64_t dev, uint64_t cb, uint32_t vertex_count, uint32_t instance_count,
                    uint32_t first_vertex, uint32_t first_instance);
void zr_vk_cmd_dispatch(uint64_t dev, uint64_t cb, uint32_t gx, uint32_t gy, uint32_t gz);

// Surface & swapchain presentation.
int32_t zr_vk_surface_create_wayland(uint64_t inst, uint64_t wl_display, uint64_t wl_surface, uint64_t *out_surface);
int32_t zr_vk_surface_create_headless(uint64_t inst, uint64_t *out_surface);
int32_t zr_vk_surface_create_android(uint64_t inst, uint64_t native_window, uint64_t *out_surface);
int32_t zr_vk_surface_create_win32(uint64_t inst, uint64_t hinstance, uint64_t hwnd, uint64_t *out_surface);
void zr_vk_surface_destroy(uint64_t inst, uint64_t surface);
int32_t zr_vk_surface_support(uint64_t inst, uint64_t phys, uint32_t queue_family, uint64_t surface, int32_t *out_supported);
int32_t zr_vk_surface_formats(uint64_t inst, uint64_t phys, uint64_t surface,
                              int32_t *out_fmt_space_pairs, size_t out_pairs_len,
                              uint32_t max_pairs, uint32_t *out_count);
int32_t zr_vk_surface_present_modes(uint64_t inst, uint64_t phys, uint64_t surface,
                                    int32_t *out_modes, size_t out_modes_len,
                                    uint32_t max_modes, uint32_t *out_count);
int32_t zr_vk_surface_caps(uint64_t inst, uint64_t phys, uint64_t surface,
                           uint32_t *out_13, size_t out_len);
int32_t zr_vk_swapchain_create(uint64_t dev, uint64_t surface, uint32_t min_images,
                               int32_t format, int32_t color_space, uint32_t width, uint32_t height,
                               uint32_t usage, uint32_t pre_transform, uint32_t composite_alpha,
                               int32_t present_mode, uint64_t old_swapchain, uint64_t *out_sc);
void zr_vk_swapchain_destroy(uint64_t dev, uint64_t sc);
int32_t zr_vk_swapchain_images(uint64_t dev, uint64_t sc,
                               uint64_t *out_images, size_t out_images_len,
                               uint32_t max_images, uint32_t *out_count);
int32_t zr_vk_acquire_next_image(uint64_t dev, uint64_t sc, uint64_t timeout_ns, uint64_t sem, uint32_t *out_index);
int32_t zr_vk_queue_present(uint64_t dev, uint64_t wait_sem, uint64_t sc, uint32_t image_index);
