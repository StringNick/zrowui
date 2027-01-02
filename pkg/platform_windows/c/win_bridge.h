// Public C declarations for all zwb_* symbols exposed to Blood (Win32C, LoopWakeWinC, TrashWinC).
#ifndef ZROWUI_WIN_BRIDGE_H
#define ZROWUI_WIN_BRIDGE_H

#include <stdint.h>
#include <stddef.h>
#include "window_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- Clock / Loop / MainGuard / App lifecycle (win_loop.c) ----
uint64_t zwb_clock_uptime_raw_ns(void);
int32_t zwb_loop_run(
    uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake, uint64_t on_trigger,
    uint32_t handle_signals, uint32_t deadline_ms,
    uint32_t *out_wake_signals, uint32_t *out_wake_runs, uint32_t *out_off_main, uint32_t *out_teardown_failed);
int32_t zwb_loop_pump_begin(
    uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake, uint64_t on_trigger,
    uint32_t handle_signals, uint32_t deadline_ms);
int32_t zwb_loop_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke);
int32_t zwb_loop_pump_end(
    uint32_t *out_wake_signals, uint32_t *out_wake_runs, uint32_t *out_off_main, uint32_t *out_teardown_failed);
int32_t zwb_loop_wake(void);
void zwb_loop_stop(void);
int32_t zwb_loop_trigger(uint64_t user, uint32_t reason, uint32_t arg);
int32_t zwb_loop_trigger_any(uint32_t reason);
void zwb_loop_arm_grace(uint32_t ms);
int32_t zwb_loop_after(uint32_t ms);
void zwb_loop_after_cancel(void);
// The session may end (the answer: 1 yes, 0 no), ends when this returns, or goes on after all.
enum { ZWB_SESSION_ASKS = 1, ZWB_SESSION_ENDS = 2, ZWB_SESSION_STAYS = 3 };
void zwb_loop_on_session(int32_t (*on_session)(void *hwnd, uint32_t what));
void zwb_loop_inspect_activity(int32_t active);
int32_t zwb_loop_inspect_activity_active(void);
int32_t zwb_loop_watch_handle(uint32_t slot, uint64_t handle_val);
int32_t zwb_loop_watch_proc(uint32_t slot, uint32_t pid);
int32_t zwb_loop_watch_arm(uint32_t slot);
int32_t zwb_loop_watch_cancel_begin(uint32_t slot);
uint64_t zwb_loop_watch_cancel_wait(uint64_t slots);
uint64_t zwb_loop_watch_ready_mask(void);
int32_t zwb_loop_watch_take(uint32_t slot);
int32_t zwb_run_on_main(uint64_t cb_fn, uint64_t user);
int32_t zwb_dispatch_async_main(uint64_t cb_fn, uint64_t user);
void zwb_main_wait_ms(uint32_t ms);
int32_t zwb_guard_start(uint32_t threshold_ms, uint32_t say);
// Closes any running turn before waiting up to 2 s for the watcher.
// Returns ZW_TIMEOUT (-5) if the watcher is stuck writing to stderr, while leaving the guard restartable.
int32_t zwb_guard_stop(void);
void zwb_guard_beat(void);
void zwb_guard_rest(void);  // it sleeps from now on, or the system has it: no stall until the next beat
void zwb_guard_seen(uint32_t *stalls, uint32_t *longest_ms);
uint32_t zwb_guard_last_ms(void);
uint64_t zwb_guard_last(uint8_t *out, size_t cap);
int32_t zwb_guard_take_last(uint32_t after_seq, uint32_t *out_seq, uint32_t *out_ms, uint8_t *out, size_t cap, uint64_t *out_len);
int32_t zwb_app_delegate_install(void);
void zwb_app_delegate_uninstall(void);
int32_t zwb_app_lifecycle_poll(uint32_t *out_words, size_t words_len, uint8_t *out_bytes, size_t bytes_cap, uint32_t *out_bytes_len);
int32_t zwb_app_event_poll(uint32_t *out_words, size_t words_len);
void zwb_app_activate_front(void);
int32_t zwb_app_termination_pending(void);
int32_t zwb_app_reply_terminate(int32_t accept);
int32_t zwb_app_finalize_termination(void);
int32_t zwb_app_quit_is_repeat(void);
int32_t zwb_single_instance_claim(const uint8_t *name, size_t len);
int32_t zwb_single_instance_send(const uint8_t *name, size_t name_len, const uint8_t *payload, size_t payload_len);

// ---- Window backend (win_window.c) ----
uint32_t zwb_win_displays(zw_display *out, size_t out_len, uint32_t cap);
int32_t zwb_win_slot_acquire(uint64_t *out_id);
void zwb_win_slot_release(uint64_t id);
int32_t zwb_win_slot_live(uint64_t id);
int32_t zwb_win_open(
    zw_params params, const uint8_t *title, size_t title_len,
    uint64_t host_ptr, uint64_t gpu_device,
    uint64_t *out_id, uint64_t *out_hwnd);
int32_t zwb_win_open_plain(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t capture, uint32_t titlebar_flags, const void *host, uint64_t *out_id, void **out_hwnd);
// Places in points, [x, y, w, h] of the content. `stand`: 1 it is to be seen, 2 it is minimized or fills the screen.
uint32_t zwb_win_rooms(float *rows, uint32_t cap);
uint32_t zwb_win_stand(uint64_t id, float place[4]);
void zwb_win_set_place(uint64_t id, const float place[4]);
void zwb_win_show(uint64_t id);
void zwb_win_set_boot_dib(uint64_t id, const uint8_t *bgra, uint32_t w_px, uint32_t h_px);
void zwb_win_hide(uint64_t id);
int32_t zwb_win_focus(uint64_t id);
int32_t zwb_win_focus_in_app(uint64_t id);
void zwb_win_order_front(uint64_t id);
int32_t zwb_win_command(uint64_t id, uint32_t cmd, uint32_t arg, float rx, float ry, float rw, float rh);
void zwb_win_apply(uint64_t id, zw_params params, const uint8_t *title, size_t title_len, uint32_t mask);
void zwb_win_frame_state(uint64_t id, zw_state *out);
int32_t zwb_win_is_key(uint64_t id);
void zwb_win_chrome_state(uint64_t id, zw_chrome *out);
float zwb_win_corner_radius(uint64_t id, uint32_t as_os);
int32_t zwb_win_request_state(uint64_t id);
void zwb_win_destroy(uint64_t id);
void zwb_win_size(uint64_t id, uint32_t *w_px, uint32_t *h_px, float *scale);
int32_t zwb_win_wide_capable(uint64_t id);
void zwb_win_state(uint64_t id, int32_t *visible, int32_t *active_space);
void zwb_win_set_paused(uint64_t id, int32_t paused);
void zwb_win_note_gpu_ns(uint64_t id, uint64_t gpu_ns);
void zwb_win_set_keep_drawing(uint64_t id, int32_t on);
int32_t zwb_win_request_resize(uint64_t id, float w, float h);
int32_t zwb_win_request_close(uint64_t id);
int32_t zwb_win_request_close_now(uint64_t id);
uint32_t zwb_win_inspect_key_flags(uint64_t id);
int32_t zwb_win_inspect_app_key(uint64_t *out_id, int32_t *out_active);
void zwb_win_tick_times(uint64_t id, double *ts, double *target, double *dur);
uint64_t zwb_win_tick_target_ns(uint64_t id);
uint64_t zwb_win_tick_enter_ns(uint64_t id);
uint64_t zwb_win_tick_period_ns(uint64_t id);
int32_t zwb_win_tick_is_timer(uint64_t id);
int32_t zwb_win_visible(uint64_t id);
int32_t zwb_win_reduced_motion(void);
int32_t zwb_win_scrollbars_always(void);
int32_t zwb_win_any_shown(void);
int32_t zwb_win_drop_available(void);
void zwb_win_pointer_cancel(uint64_t id);
uint64_t zwb_win_native_window(uint64_t id);
uint64_t zwb_win_content_view(uint64_t id);
uint64_t zwb_win_drag_event(uint64_t id);
void zwb_win_set_automation(uint64_t id, int32_t on);
void zwb_win_set_title(uint64_t id, const uint8_t *title, size_t title_len);
void zwb_win_set_cursor(uint64_t id, int32_t kind);
int32_t zwb_win_text_secure(uint64_t id, int32_t on);
void zwb_win_text_discard_marked(uint64_t id);
void zwb_win_set_caret(uint64_t id, float x, float y, float w, float h);
int32_t zwb_win_input_responder(uint64_t id, int32_t focused);
void zwb_win_input_ax_changed(uint64_t id, int32_t focus_changed);
void zwb_win_links_changed(uint64_t id);
int32_t zwb_win_request_synth(uint64_t id, zw_synth synth);
int32_t zwb_win_synth_now(uint64_t id, zw_synth synth);
void zwb_win_ax_changed(uint64_t id, int32_t layout, uint32_t focus_index, uint32_t focus_gen);
int32_t zwb_win_ax_announce(uint64_t id, const uint8_t *text, size_t len, int32_t assertive);

// ---- Clipboard (win_clipboard_dnd.c) ----
int32_t zwb_pb_open(uint32_t kind, const uint8_t *name, size_t name_len, uint64_t *out_pb);
void zwb_pb_close(uint64_t pb);
int32_t zwb_pb_change_count(uint64_t pb, int64_t *out_change);
int32_t zwb_pb_types(uint64_t pb, uint32_t *out_mask, int64_t *out_change);
int32_t zwb_pb_clear(uint64_t pb, int64_t expect_change, int64_t *out_change);
uint64_t zwb_pb_name(uint64_t pb, uint8_t *out, size_t cap, int32_t *out_status);
int32_t zwb_pb_write_text(uint64_t pb, const uint8_t *text, size_t len, int64_t expect_change, int64_t *out_change);
uint64_t zwb_pb_read_text(uint64_t pb, uint8_t *out, size_t cap, int64_t *out_change, int32_t *out_status);
int32_t zwb_pb_hold(uint64_t pb, uint32_t kind, uint64_t *need);
int32_t zwb_held_take(uint8_t *out, size_t cap);

// ---- Tray, Taskbar Badge & Menus (win_tray_menu.c) ----
int32_t zwb_tray_shell_available(void);
int32_t zwb_tray_create(const uint8_t *id, size_t id_len, const uint8_t *title, size_t title_len, const uint8_t *tip, size_t tip_len, uint64_t *out_raw, uint64_t *out_tray_id);
void zwb_tray_close(uint64_t tray);
int32_t zwb_tray_icon(uint64_t tray, const uint8_t *png, size_t len, uint32_t templ);
int32_t zwb_tray_icon_rgba(uint64_t tray, const uint8_t *rgba, size_t len, uint32_t w, uint32_t h);
int32_t zwb_tray_text(uint64_t tray, const uint8_t *text, size_t len, uint32_t tooltip);
int32_t zwb_tray_set_menu(uint64_t tray, const uint8_t *packed, size_t len, uint32_t top);
int32_t zwb_tray_set_manual_click(uint64_t tray, int32_t manual);
int32_t zwb_tray_popup_owned(uint64_t tray, uint64_t token);
int32_t zwb_tray_info(uint64_t tray, float *out_bounds, size_t bounds_len, uint32_t *out_dark, uint32_t *out_visible);
int32_t zwb_tray_poll_event(uint32_t *out_u32, size_t u32_len, uint64_t *out_tray_id, float *out_bounds, size_t bounds_len);
int32_t zwb_tray_test_click(uint64_t tray, uint32_t kind);
int32_t zwb_tray_test_theme(uint64_t tray, uint32_t mode);
int32_t zwb_tray_test_menu(uint64_t tray, uint32_t command_id);
int32_t zwb_app_badge_set(uint32_t kind, uint32_t count, const uint8_t *label, size_t label_len);
int32_t zwb_menu_new(uint64_t *out_menu);
int32_t zwb_menu_install_bar(uint64_t menu);
void zwb_menu_free(uint64_t menu);
int32_t zwb_menu_update(uint64_t menu, const uint8_t *packed, size_t len, uint32_t top, uint32_t *changes);
int32_t zwb_menu_set_states(const uint32_t *pairs, size_t words);
void zwb_menu_listen(void);
void zwb_menu_cancel_tracking(void);
int32_t zwb_menu_popup(uint64_t menu, uint64_t hwnd, float x, float y, uint32_t flags, uint64_t token);
int32_t zwb_popup_cancel(uint64_t token);

// ---- Services: Panels, OS, Appearance, Screens, Notifications, Hotkeys, Power, HTTP (win_services.c) ----
int32_t zwb_panel_open(uint64_t win, uint32_t kind, uint32_t flags, const uint8_t *packed, size_t len, uint32_t type_count, uint64_t *token);
int32_t zwb_panel_poll(uint64_t token, uint8_t *out, size_t cap, int32_t *status, uint32_t *count, uint64_t *need);
int32_t zwb_panel_cancel_token(uint64_t token);
void zwb_panels_cancel_all(void);
void zwb_panel_test_hidden(int32_t on);
int32_t zwb_os_file_open(const uint8_t *target, size_t len, int32_t is_path, const uint8_t *app, size_t app_len);
int32_t zwb_os_file_reveal(const uint8_t *path, size_t len);
int32_t zwb_os_file_rename_exclusive(const uint8_t *from, size_t from_len, const uint8_t *to, size_t to_len);
int32_t zwb_os_trash_move(const uint8_t *path, size_t len, uint8_t *out, size_t out_cap, uint64_t *out_len);
int32_t zwb_alert_error(const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len);
void zwb_alert_error_test_hidden(int32_t on);
uint32_t zwb_alert_error_test_count(void);
int32_t zwb_appearance_read(void *out_raw_appearance);
uint64_t zwb_locale_preferred(uint8_t *out, size_t cap);
uint64_t zwb_locale_first(uint8_t *out, size_t cap);
uint32_t zwb_screens_list(void *out_raw_screens, size_t out_len, uint32_t cap);
int32_t zwb_notifications_available(void);
int32_t zwb_notify(uint32_t op, const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len, uint32_t token);
int32_t zwb_hotkey_register(uint32_t slot, uint32_t keycode, uint32_t mods);
void zwb_hotkey_unregister(uint32_t slot);
uint32_t zwb_hotkey_count(void);
int32_t zwb_login_item_status(void);
int32_t zwb_login_item_set(int32_t on);
int32_t zwb_power_keep_awake(int32_t on);
int32_t zwb_url_check(const uint8_t *url, size_t len);
int32_t zwb_url_open(const uint8_t *url, size_t len, uint64_t token);
int32_t zwb_url_reveal(const uint8_t *path, size_t len);

// ---- Audio SoundBank (win_audio.c) ----
uint64_t zwb_bank_new(void);
int32_t zwb_bank_load(uint64_t bank, uint32_t slot, const uint8_t *wav, size_t len);
void zwb_bank_play(uint64_t bank, uint32_t slot, float gain, float pan);
int64_t zwb_bank_plays(uint64_t bank);
void zwb_bank_free(uint64_t bank);

#ifdef __cplusplus
}
#endif

#endif
