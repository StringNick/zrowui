// Thin C bridge adapting Blood opaque u64 handles, (ptr, len) slices, and callback trampolines
// to the macOS Objective-C/C shims inside pkg/platform_macos/c/.
// Zero std.Unsafe required in Blood; zero @indirect extern services.
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---- Clock / Prewarm / VM tags / Locale / Appearance / Screens ----
uint64_t zmb_clock_uptime_raw_ns(void);
int32_t zmb_prewarm_step(uint32_t *remaining);
int32_t zmb_vm_tags_walk(void *out_256_tags, size_t out_len);

uint64_t zmb_locale_preferred(uint8_t *out, size_t out_len);
uint64_t zmb_locale_first(uint8_t *out, size_t out_len);
int32_t zmb_locale_observe(uint64_t cb_fn, uint64_t user);
void zmb_locale_unobserve(uint64_t user);

int32_t zmb_appearance_read(void *out_raw);
int32_t zmb_appearance_observe(uint64_t cb_fn, uint64_t user);
void zmb_appearance_unobserve(uint64_t user);
int32_t zmb_appearance_observed(void);

uint32_t zmb_screens_list(void *out_raw, size_t out_len, uint32_t cap);
int32_t zmb_screens_observe(uint64_t cb_fn, uint64_t user);
void zmb_screens_unobserve(void);

// ---- CFRunLoopTimer / Main queue ----
uint64_t zmb_timer_start(uint64_t cb_fn, uint64_t user, uint32_t interval_ms);
void zmb_timer_stop(uint64_t timer);
int32_t zmb_run_on_main(uint64_t cb_fn, uint64_t user);
void zmb_main_wait_ms(uint32_t ms);
int32_t zmb_dispatch_async_main(uint64_t cb_fn, uint64_t user);

// ---- Loop & Stall & Thread watch ----
int32_t zmb_loop_run(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake,
                     uint64_t on_trigger, uint32_t handle_signals, uint32_t deadline_ms,
                     uint32_t *out_wake_signals, uint32_t *out_wake_runs,
                     uint32_t *out_off_main, uint32_t *out_teardown_failed);
int32_t zmb_loop_pump_begin(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake,
                            uint64_t on_trigger, uint32_t handle_signals, uint32_t deadline_ms);
int32_t zmb_loop_pump_begin_deferred(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake,
                                     uint64_t on_trigger, uint32_t handle_signals, uint32_t deadline_ms);
void zmb_loop_ensure_launched(void);
void zmb_register_launch_defaults(void);
int32_t zmb_loop_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke);
int32_t zmb_loop_pump_end(uint32_t *out_wake_signals, uint32_t *out_wake_runs,
                          uint32_t *out_off_main, uint32_t *out_teardown_failed);
int32_t zmb_loop_wake(void);
void zmb_promote_foreground(void);
uint32_t zmb_thread_qos(void);  // the QoS class of the calling thread
int32_t zmb_loop_trigger(uint64_t user, uint32_t reason, uint32_t arg);
int32_t zmb_loop_trigger_any(uint32_t reason);
void zmb_loop_arm_grace(uint32_t ms);
int32_t zmb_loop_after(uint32_t ms);
void zmb_loop_after_cancel(void);
void zmb_loop_inspect_activity(int32_t active);
int32_t zmb_loop_inspect_activity_active(void);
int32_t zmb_loop_watch_fd(uint32_t slot, int32_t fd, uint32_t want_write);
int32_t zmb_loop_watch_proc(uint32_t slot, int32_t pid);
int32_t zmb_loop_watch_arm(uint32_t slot);
int32_t zmb_loop_watch_cancel_begin(uint32_t slot);
uint64_t zmb_loop_watch_cancel_wait(uint64_t slots);
uint64_t zmb_loop_watch_ready_mask(void);
int32_t zmb_loop_watch_take(uint32_t slot);
int32_t zmb_thread_watch(uint64_t token, uint64_t cb_fn);
int32_t zmb_thread_watch_matches(uint64_t token);
int32_t zmb_thread_unwatch(void);
void zmb_loop_trace(uint32_t kind);

int32_t zmb_stall_start(uint64_t user, uint64_t on_busy, uint64_t on_idle,
                        uint64_t on_tick, uint64_t on_stale, uint32_t period_ms);
int32_t zmb_stall_stop(void);
void zmb_stall_signal_stale(void);

// ---- Modals & Pasteboard ----
uint64_t zmb_modals_json(uint8_t *out, size_t out_len, int32_t *out_status);
int32_t zmb_modal_answer(uint64_t token, uint32_t action, uint32_t value,
                         const uint8_t *paths_packed, size_t paths_len, uint32_t path_count,
                         uint8_t *why, size_t why_len);
uint64_t zmb_modal_only_token(void);

int32_t zmb_pb_open(uint32_t kind, const uint8_t *name, size_t name_len, uint64_t *out_pb);
void zmb_pb_close(uint64_t pb);
int32_t zmb_pb_change_count(uint64_t pb, int64_t *out_change);
int32_t zmb_pb_types(uint64_t pb, uint32_t *out_mask, int64_t *out_change);
int32_t zmb_pb_clear(uint64_t pb, int64_t expect_change, int64_t *out_change);
uint64_t zmb_pb_name(uint64_t pb, uint8_t *out, size_t out_len, int32_t *out_status);
int32_t zmb_pb_write_text(uint64_t pb, const uint8_t *text, size_t text_len,
                          int64_t expect_change, int64_t *out_change);
uint64_t zmb_pb_read_text(uint64_t pb, uint8_t *out, size_t out_len,
                          int64_t *out_change, int32_t *out_status);
int32_t zmb_pb_write_rep(uint64_t pb, uint32_t kind, const uint8_t *uti, size_t uti_len,
                         const uint8_t *data, size_t data_len, int64_t expect_change, int64_t *out_change);
int32_t zmb_pb_drain(uint32_t timeout_ms);
uint32_t zmb_pb_outstanding(void);
void zmb_image_png_drain(void);

// ---- Window backend (zw_*) ----
uint32_t zmb_win_displays(void *out_displays, size_t out_len, uint32_t cap);
int32_t zmb_win_slot_acquire(uint64_t *out_id);
void zmb_win_slot_release(uint64_t id);
int32_t zmb_win_slot_live(uint64_t id);
int32_t zmb_win_open(const void *params_raw, const uint8_t *title, size_t title_len,
                     uint64_t host_ptr, uint64_t mtl_device,
                     uint64_t *out_id, uint64_t *out_layer);
void zmb_win_set_title(uint64_t id, const char *title);
void zmb_win_set_place(uint64_t id, const float place[4]);
uint32_t zmb_win_stand(uint64_t id, float place[4]);
uint32_t zmb_displays_room(float *rows, uint32_t cap);
void zmb_win_show(uint64_t id);
void zmb_win_hide(uint64_t id);
int32_t zmb_win_can_compose(uint64_t id);
uint64_t zmb_win_null_host(void);
int32_t zmb_win_focus(uint64_t id);
int32_t zmb_win_focus_in_app(uint64_t id);
int32_t zmb_win_command(uint64_t id, uint32_t cmd, uint32_t arg, float rx, float ry, float rw, float rh);
void zmb_win_apply(uint64_t id, const void *params_raw, const uint8_t *title, size_t title_len, uint32_t mask);
void zmb_win_frame_state(uint64_t id, void *out_state);
int32_t zmb_win_is_key(uint64_t id);
void zmb_win_chrome_state(uint64_t id, void *out_chrome);
float zmb_win_corner_radius(uint64_t id, uint32_t as_os);
int32_t zmb_win_request_state(uint64_t id);
void zmb_win_destroy(uint64_t id);
void zmb_win_size(uint64_t id, uint32_t *w_px, uint32_t *h_px, float *scale);
int32_t zmb_win_wide_capable(uint64_t id);
void zmb_win_state(uint64_t id, int32_t *visible, int32_t *active_space);
void zmb_win_order_front(uint64_t id);
void zmb_win_links_changed(uint64_t id);
void zmb_win_ax_changed(uint64_t id, int32_t layout, uint32_t focus_index, uint32_t focus_gen);
int32_t zmb_win_ax_announce(uint64_t id, const uint8_t *text, size_t text_len, int32_t assertive);
void zmb_win_set_paused(uint64_t id, int32_t paused);
void zmb_win_note_gpu_ns(uint64_t id, uint64_t gpu_ns);
void zmb_win_set_keep_drawing(uint64_t id, int32_t on);
int32_t zmb_win_request_resize(uint64_t id, float w, float h);
int32_t zmb_win_request_close(uint64_t id);
int32_t zmb_win_request_close_now(uint64_t id);
uint64_t zmb_win_test_hear(uint64_t id);
uint32_t zmb_win_inspect_key_flags(uint64_t id);
int32_t zmb_win_inspect_app_key(uint64_t *out_id, int32_t *out_active);
void zmb_win_tick_times(uint64_t id, double *ts, double *target, double *dur);
uint64_t zmb_win_tick_target_ns(uint64_t id);
uint64_t zmb_win_tick_enter_ns(uint64_t id);
uint64_t zmb_win_tick_period_ns(uint64_t id);
int32_t zmb_win_tick_is_timer(uint64_t id);
int32_t zmb_win_visible(uint64_t id);
int32_t zmb_win_reduced_motion(void);
int32_t zmb_win_scrollbars_always(void);
void zmb_win_set_automation(uint64_t id, int32_t on);
void zmb_win_set_cursor(uint64_t id, int32_t kind);
int32_t zmb_win_text_secure(uint64_t id, int32_t on);
void zmb_win_text_discard_marked(uint64_t id);
int32_t zmb_win_input_responder(uint64_t id, int32_t focused);
void zmb_win_input_ax_changed(uint64_t id, int32_t focus_changed);
int32_t zmb_win_any_shown(void);
void zmb_win_pointer_cancel(uint64_t id);
int32_t zmb_win_drop_available(void);
uint64_t zmb_win_native_window(uint64_t id);
uint64_t zmb_win_content_view(uint64_t id);
uint64_t zmb_win_drag_event(uint64_t id);
uint32_t zmb_win_drag_start(uint64_t id);
int32_t zmb_win_pointer_now(float *x, float *y, uint32_t *buttons, uint32_t *modifiers);
uint64_t zmb_win_under(float x, float y, uint64_t below);
int32_t zmb_win_set_alpha(uint64_t id, float alpha, uint32_t ms);
int32_t zmb_win_request_synth(uint64_t id, const void *synth_raw);
int32_t zmb_win_synth_now(uint64_t id, const void *synth_raw);
int32_t zmb_win_text_synth(uint64_t id, uint32_t kind, const uint8_t *utf8, size_t len,
                           uint32_t a, uint32_t b, uint32_t c, uint32_t d);
int32_t zmb_win_text_query(uint64_t id, uint32_t kind, uint32_t a, uint32_t b,
                           uint32_t *out8, size_t out8_len, uint8_t *text, size_t text_cap, uint32_t *out_len);
void zmb_win_handle_wake(void);
int32_t zmb_win_wake_observers_active(void);

// ---- CoreText & scalar metric ----
int32_t zmb_ct_create(uint64_t *out_ctx);
void zmb_ct_destroy(uint64_t ctx);
int32_t zmb_ct_family_installed(const uint8_t *name, size_t name_len);
uint32_t zmb_ct_font_epoch(void);
void zmb_ct_font_watch_start(void);
uint32_t zmb_ct_families_builds(void);
int32_t zmb_ct_font_listen(uint64_t cb_fn, uint64_t user);
void zmb_ct_font_unlisten(int32_t slot);
int32_t zmb_ct_list_families(uint32_t max_bytes, uint8_t *out, size_t out_cap, uint64_t *out_len);
int32_t zmb_ct_face_make(const uint8_t *bytes, size_t len, uint32_t wmin, uint32_t wmax,
                         int32_t italic, uint64_t *out_face);
void zmb_ct_face_free(uint64_t face);
uint32_t zmb_ct_font_count(uint64_t ctx);
void zmb_ct_reset_fonts(uint64_t ctx);
uint32_t zmb_ct_font_cache_count(uint64_t ctx);
void zmb_ct_invalidate_fonts(uint64_t ctx);
int32_t zmb_ct_cell_metrics(uint64_t ctx, float size, float scale, uint32_t weight, uint32_t family,
                            uint32_t italic, uint32_t thicken, const uint8_t *primary_name, size_t primary_len,
                            void *out_cell);
int32_t zmb_ct_shape_plain(uint64_t ctx, const uint8_t *utf8, size_t len,
                           float size, float scale, uint32_t weight, uint32_t family, uint32_t italic,
                           float max_width, float line_height, uint32_t max_lines, uint32_t glyph_limit,
                           int32_t ellipsis, const uint8_t *primary_name, size_t primary_len,
                           void *out_glyphs, size_t glyphs_cap, uint64_t *out_nglyphs,
                           void *out_lines, size_t lines_cap, uint64_t *out_nlines,
                           float *out_w, float *out_h, uint32_t *out_fallback);
int32_t zmb_ct_shape_begin(uint64_t ctx, const uint8_t *utf8, size_t len,
                           float size, float scale, uint32_t weight, uint32_t family, uint32_t italic,
                           float max_width, float line_height, uint32_t max_lines, uint32_t glyph_limit,
                           int32_t ellipsis, const uint8_t *primary_name, size_t primary_len,
                           uint64_t *out_nglyphs, uint64_t *out_nlines,
                           float *out_w, float *out_h, uint32_t *out_fallback);
void zmb_ct_shape_copy(uint64_t ctx, void *out_glyphs, size_t glyphs_cap,
                       void *out_lines, size_t lines_cap);
int32_t zmb_ct_measure_plain(uint64_t ctx, const uint8_t *utf8, size_t len,
                             float size, float scale, uint32_t weight, uint32_t family, uint32_t italic,
                             float max_width, float line_height, uint32_t max_lines,
                             const uint8_t *primary_name, size_t primary_len,
                             int32_t base_rtl, float *out_w, float *out_h, float *out_first, float *out_last);
int32_t zmb_ct_word_breaks(uint64_t ctx, const uint8_t *utf8, size_t len,
                           uint32_t *out_offsets, size_t out_cap, uint64_t *out_n);
int32_t zmb_ct_font_info(uint64_t ctx, uint32_t font_id, uint32_t *out_traits,
                         uint8_t *name, size_t cap, uint64_t *out_len);
int32_t zmb_ct_plain_mask(uint64_t ctx, uint32_t font_id);
int32_t zmb_ct_raster(uint64_t ctx, uint32_t font_id, uint32_t glyph, float dx, uint32_t shade,
                      uint32_t mode, uint8_t *buf, size_t cap, void *out_bitmap);
int32_t zmb_scalar_metric(const uint8_t *bytes, size_t len, float *out_w, float *out_h);
int32_t zmb_scalar_metric_one_line(const uint8_t *bytes, size_t len, float wrap_w, int32_t *out_one_line);

// ---- ImageIO ----
uint32_t zmb_img_formats(void);
int32_t zmb_img_source_open(const uint8_t *bytes, size_t len, uint32_t format, uint64_t *out_src);
int32_t zmb_img_source_header(uint64_t src, uint64_t *out_w, uint64_t *out_h,
                              uint32_t *out_orient, uint32_t *out_index,
                              uint32_t *out_frames, uint32_t *out_loops);
int32_t zmb_img_source_decode(uint64_t src, uint32_t index, uint32_t side,
                              uint64_t *out_img, uint32_t *out_w, uint32_t *out_h);
double zmb_img_source_delay(uint64_t src, uint32_t index);
void zmb_img_source_close(uint64_t src);
int32_t zmb_img_read(uint64_t img, uint8_t *pixels, size_t len);
void zmb_img_close(uint64_t img);
int32_t zmb_img_encode_png(const uint8_t *rgba, size_t rgba_len, uint32_t w, uint32_t h,
                           uint64_t *out_buf, uint64_t *out_len);
uint64_t zmb_img_copy_and_free(uint64_t buf, uint64_t src_len, uint8_t *out, size_t out_cap);
void zmb_img_free(uint64_t buf);
uint64_t zmb_img_group_create(void);
void zmb_img_group_destroy(uint64_t group);
int32_t zmb_img_group_wait(uint64_t group, uint32_t timeout_ms);

// ---- PDFIO ----
int32_t zmb_pdf_open(const uint8_t *bytes, size_t len, uint32_t max_pages,
                     uint64_t *out_doc, uint32_t *out_pages, double *out_sizes, size_t sizes_cap);
int32_t zmb_pdf_render(uint64_t doc, uint32_t index, uint32_t w, uint32_t h, uint8_t *pixels, size_t len);
void zmb_pdf_close(uint64_t doc);

// ---- Services: Audio, Media, WebView, Desktop, OS/Keychain, Shell, Menu, App ----
int32_t zmb_audio_new(const uint8_t *bytes, size_t len, uint64_t *out_player);
int32_t zmb_audio_play(uint64_t player, uint64_t handle, uint64_t gen, uint64_t sink_fn, uint64_t user);
void zmb_audio_pause(uint64_t player);
void zmb_audio_stop(uint64_t player);
void zmb_audio_set(uint64_t player, uint32_t op, float value);
void zmb_audio_free(uint64_t player);

int32_t zmb_media_player_open(const uint8_t *uri, size_t uri_len, const uint8_t *headers, size_t headers_len,
                              uint32_t header_count, int32_t video, uint64_t *out_player);
void zmb_media_player_release(uint64_t p);
void zmb_media_player_play(uint64_t p, float rate);
void zmb_media_player_pause(uint64_t p);
void zmb_media_player_seek(uint64_t p, double seconds, int32_t exact);
void zmb_media_player_set_volume(uint64_t p, float v);
void zmb_media_player_set_muted(uint64_t p, int32_t m);
void zmb_media_player_set_rate(uint64_t p, float r);
void zmb_media_player_set_preserves_pitch(uint64_t p, int32_t on);
void zmb_media_player_poll(uint64_t p, void *out_poll);
int32_t zmb_media_player_frame(uint64_t p, uint8_t *out, size_t cap, uint32_t *w, uint32_t *h);
int32_t zmb_media_stream_open(uint32_t rate, uint32_t channels, uint64_t *out_stream);
void zmb_media_stream_release(uint64_t s);
int32_t zmb_media_stream_write(uint64_t s, const float *interleaved, size_t float_len, uint32_t frames);
uint64_t zmb_media_stream_played_frames(uint64_t s);
void zmb_media_stream_set_volume(uint64_t s, float v);
int32_t zmb_media_now_playing_set(const uint8_t *title, size_t tlen, const uint8_t *artist, size_t alen,
                                  const uint8_t *album, size_t blen, double dur, double pos, float rate, uint32_t cmds);
int32_t zmb_media_now_playing_clear(void);
int32_t zmb_media_now_playing_take(uint32_t *out_cmd, double *out_pos);
uint32_t zmb_media_loaded_images(void);

uint32_t zmb_webview_loaded_images(void);
void zmb_webview_open_external_url(const uint8_t *url, size_t len);
void zmb_webview_window_layer_count(uint64_t window_id, uint32_t count);
void zmb_webview_destroy(uint64_t handle, uint64_t window_id);
void zmb_webview_test_terminate(uint64_t handle);
int32_t zmb_webview_command(uint64_t handle, uint32_t cmd, uint64_t req_id, double fval,
                            const uint8_t *bytes, size_t len, const uint8_t *origin, size_t origin_len);
void zmb_webview_sync_window(uint64_t window_id, const void *items, size_t items_len, uint32_t count);

int32_t zmb_dock_set_badge(const uint8_t *label, size_t len);
int32_t zmb_dock_bounce(uint32_t kind, uint32_t *out_token);
int32_t zmb_dock_cancel_bounce(uint32_t token);

int32_t zmb_login_item_status(void);
int32_t zmb_login_item_set(int32_t on);

int32_t zmb_hotkeys_install(uint64_t fire_fn, uint64_t user);
void zmb_hotkeys_uninstall(void);
int32_t zmb_hotkey_register(uint32_t slot, uint32_t keycode, uint32_t mods);
void zmb_hotkey_unregister(uint32_t slot);
int32_t zmb_hotkey_layout_code(uint32_t ch);
uint32_t zmb_hotkey_count(void);

int32_t zmb_color_sampler_start(uint64_t token, uint64_t done_fn, uint64_t user);
void zmb_color_sampler_cancel(uint64_t token);
void zmb_color_sampler_stop(void);

int32_t zmb_notify(uint32_t op, const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len, uint32_t token);
int32_t zmb_notify_listen(void);
int32_t zmb_notify_post_to(const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len,
                           const uint8_t *destination, size_t destination_len, uint32_t token);
int32_t zmb_app_event_poll(uint32_t *out, size_t words);
int32_t zmb_app_event_destination(uint8_t *out, size_t cap);
int32_t zmb_notifications_attach(void);
int32_t zmb_notifications_available(void);
void zmb_notifications_cancel(uint64_t token);
void zmb_notifications_stop(void);
int32_t zmb_notifications_begin(uint32_t op, const uint8_t *title, size_t tlen,
                                const uint8_t *body, size_t blen, uint64_t token,
                                uint64_t done_fn, uint64_t user);

int32_t zmb_url_check(const uint8_t *url, size_t len);
int32_t zmb_url_open(const uint8_t *url, size_t len, uint64_t token);
int32_t zmb_url_reveal(const uint8_t *path, size_t len);
void zmb_url_test_record_enable(int32_t on);
uint32_t zmb_url_test_record_count(void);

int32_t zmb_os_keychain_get(const uint8_t *svc, size_t slen, const uint8_t *acct, size_t alen,
                            uint8_t *out, size_t out_cap, uint64_t *out_len);
int32_t zmb_os_keychain_set(const uint8_t *svc, size_t slen, const uint8_t *acct, size_t alen,
                            const uint8_t *label, size_t llen, const uint8_t *secret, size_t seclen,
                            uint32_t accessible);
int32_t zmb_os_keychain_delete(const uint8_t *svc, size_t slen, const uint8_t *acct, size_t alen);
int32_t zmb_os_trash_move(const uint8_t *path, size_t plen, uint8_t *out, size_t out_cap, uint64_t *out_len);
int32_t zmb_os_file_rename_exclusive(const uint8_t *from, size_t flen, const uint8_t *to, size_t tlen);
int32_t zmb_os_file_open(const uint8_t *target, size_t tlen, int32_t is_path, const uint8_t *app, size_t alen);
int32_t zmb_os_file_reveal(const uint8_t *path, size_t plen);

int32_t zmb_menu_new(uint64_t *out_menu);
int32_t zmb_menu_install_bar(uint64_t menu);
void zmb_menu_free(uint64_t menu);
void zmb_menu_set_handler(uint64_t cb_fn, uint64_t user);
void zmb_menu_set_ime_block(int32_t on);
void zmb_menu_cancel_tracking(void);
int32_t zmb_menu_popup(uint64_t menu, uint64_t view, float x, float y, uint32_t flags, uint64_t token);
int32_t zmb_popup_cancel(uint64_t token);
void zmb_tray_free(uint64_t tray);
int32_t zmb_tray_text(uint64_t tray, const uint8_t *text, size_t len, uint32_t tooltip);
int32_t zmb_tray_popup(uint64_t tray, uint64_t token);
int32_t zmb_tray_create(const uint8_t *id, size_t id_len,
                        const uint8_t *title, size_t title_len,
                        const uint8_t *tip, size_t tip_len,
                        uint64_t *out_raw, uint64_t *out_tray_id);
void zmb_tray_close(uint64_t tray);
int32_t zmb_tray_icon(uint64_t tray, const uint8_t *png, size_t png_len, uint32_t templ);
int32_t zmb_tray_set_menu(uint64_t tray, const uint8_t *packed, size_t len, uint32_t top);
int32_t zmb_tray_set_manual_click(uint64_t tray, int32_t manual);
int32_t zmb_tray_popup_owned(uint64_t tray, uint64_t token);
int32_t zmb_tray_info(uint64_t tray, float *out_bounds, size_t bounds_len, uint32_t *out_dark, uint32_t *out_visible);
int32_t zmb_tray_poll_event(uint32_t *out_u32_4, size_t u32_len, uint64_t *out_tray_id, float *out_bounds_4, size_t bounds_len);
int32_t zmb_tray_set_automation(uint64_t tray, int32_t on);
int32_t zmb_tray_test_click(uint64_t tray, uint32_t kind);
int32_t zmb_tray_test_theme(uint64_t tray, uint32_t mode);
int32_t zmb_tray_test_menu(uint64_t tray, uint32_t command_id);
int32_t zmb_tray_test_hide(int32_t on);

int32_t zmb_app_deeplink_available(void);
int32_t zmb_app_reply_terminate(int32_t accept);
int32_t zmb_app_finalize_termination(void);
int32_t zmb_app_termination_pending(void);
int32_t zmb_app_quit_is_repeat(void);
void zmb_app_activate_front(void);
void zmb_app_detach(void);
void zmb_app_uninstall(void);
int32_t zmb_app_set_activation(uint32_t policy);
int32_t zmb_app_install(uint64_t user, uint64_t on_quit, uint64_t on_active,
                        uint64_t on_reopen, uint64_t on_open_urls);
int32_t zmb_app_delegate_install(void);
void zmb_app_delegate_uninstall(void);
int32_t zmb_app_lifecycle_poll(uint32_t *out_words, size_t words, uint8_t *out_bytes, size_t bytes_cap, uint32_t *out_bytes_len);
int32_t zmb_app_test_drive(uint32_t op, uint32_t arg, const uint8_t *bytes, size_t len);
int32_t zmb_alert_error(const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len);
void zmb_alert_error_test_hidden(int32_t on);
uint32_t zmb_alert_error_test_count(void);
int32_t zmb_services_start(uint64_t user, uint64_t on_panel, uint64_t on_url,
                           uint64_t on_popup, uint64_t on_notif);
void zmb_services_stop(void);
void zmb_drag_out_stop(void);
void zmb_drag_out_settle_promise(uint64_t ticket, int32_t ok);
void zmb_alerts_cancel_all(void);
int32_t zmb_alert_cancel_token(uint64_t token);
void zmb_panels_cancel_all(void);
int32_t zmb_panel_cancel_token(uint64_t token);

// ---- Update / Signature / Install / ExtLoad ----
int32_t zmb_http_start(const uint8_t *url, size_t url_len, uint64_t expected_size,
                       uint32_t deadline_seconds, uint64_t *out_src);
int32_t zmb_http_start_range(const uint8_t *url, size_t url_len, uint64_t expected_size,
                             uint32_t deadline_seconds, uint64_t offset,
                             const uint8_t *val, size_t val_len, uint64_t *out_src);
int32_t zmb_http_read(uint64_t src, uint8_t *out, size_t cap, uint64_t *out_count);
int32_t zmb_http_validator(uint64_t src, uint8_t *out, size_t cap, uint64_t *out_len);
int32_t zmb_http_failure(uint64_t src, uint32_t *out_reason, uint32_t *out_status);
int32_t zmb_http_wake_fd(uint64_t src);
void zmb_http_cancel(uint64_t src);
int32_t zmb_http_destroy(uint64_t src);
int32_t zmb_update_package_pin(void);
int32_t zmb_update_space_available(int32_t fd, uint64_t *out_bytes);
int32_t zmb_signature_stage_status(int32_t stage_fd, uint64_t expected_build);
int32_t zmb_assembler_metadata_check(int32_t root_fd, int32_t do_sync,
                                     uint32_t *out_status, uint32_t *out_op,
                                     int32_t *out_errno, uint64_t *out_entries);

int32_t zmb_ext_path_kind(const uint8_t *path, size_t len);
uint64_t zmb_ext_canonical(const uint8_t *path, size_t len, uint8_t *out, size_t out_cap);
uint64_t zmb_ext_executable_path(uint8_t *out, size_t out_cap);
uint64_t zmb_ext_frameworks_dir(uint8_t *out, size_t out_cap);
int32_t zmb_ext_app_parent_allowed(uint32_t mode, uint32_t uid, uint32_t gid);
