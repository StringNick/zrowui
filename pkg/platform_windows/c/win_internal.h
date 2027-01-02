// Internal declarations shared across pkg/platform_windows/c/win_*.c.
#ifndef ZROWUI_WIN_INTERNAL_H
#define ZROWUI_WIN_INTERNAL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "window_abi.h"

// Private window messages on the hidden loop message window and app windows.
#define ZWB_WM_WAKE          (WM_APP + 1)
#define ZWB_WM_TRIGGER       (WM_APP + 2)
#define ZWB_WM_VSYNC         (WM_APP + 3)
#define ZWB_WM_ASYNC_MAIN    (WM_APP + 4)
#define ZWB_WM_TRAY_CALLBACK (WM_APP + 20)
#define ZWB_WM_CLOSE_ASYNC   (WM_APP + 21)
#define ZWB_WM_RESIZE_ASYNC  (WM_APP + 22)
#define ZWB_WM_STATE_ASYNC   (WM_APP + 23)
#define ZWB_WM_AUTOMATION    (WM_APP + 24)

// Timer IDs
#define ZWB_TIMER_DEADLINE   1
#define ZWB_TIMER_GRACE      2
#define ZWB_TIMER_AFTER      3
#define ZWB_TIMER_FRAME      100
#define ZWB_TIMER_KEEP       101

// Extended window style flags matching platform_macos/window_backend.blood
#define ZWB_STYLE_TITLED      1u
#define ZWB_STYLE_CLOSABLE    2u
#define ZWB_STYLE_MINI        4u
#define ZWB_STYLE_RESIZABLE   8u
#define ZWB_STYLE_FULLSIZE    16u
#define ZWB_STYLE_VIBRANCY    32u
#define ZWB_STYLE_PANEL       64u
#define ZWB_STYLE_FOCUSABLE   128u
#define ZWB_STYLE_SHADOW      256u
#define ZWB_STYLE_TRANSPARENT 512u

// OS status codes matching platform_macos/services_os_menu.blood zos_map_status
#define ZWB_ZOS_OK           0
#define ZWB_ZOS_INVALID      1
#define ZWB_ZOS_TOO_LARGE    2
#define ZWB_ZOS_NO_MEMORY    3
#define ZWB_ZOS_LIMIT        4
#define ZWB_ZOS_UNAVAILABLE  5
#define ZWB_ZOS_NOT_FOUND    7
#define ZWB_ZOS_EXISTS       8
#define ZWB_ZOS_DENIED       9
#define ZWB_ZOS_FAILED       10

// Drop payload item kinds
#define ZWB_DROP_FILES       1u
#define ZWB_DROP_IMAGE       2u

// Internal per-window record (owned by win_window.c, inspected by win_input/win_dnd/win_ax).
typedef struct ZwbWin {
    zw_id id;
    HWND hwnd;
    zw_host host;
    zw_params params;
    _Atomic int alive;
    int ready;
    _Atomic int shown;
    _Atomic int hidden;
    _Atomic int paused;
    int keep_drawing;
    int fullscreen;
    int automation;
    int cursor_kind;
    int tracking_mouse;
    uint32_t mouse_buttons_down;
    int drop_registered;
    void *drop_target;
    int dwm_extended;
    int dwm_has_backdrop;
    void *ax_provider;
    float scale;
    float corner_radius;
    float titlebar_h;
    float last_x, last_y;
    uint32_t click_count;
    DWORD last_click_time;
    POINT last_click_pt;
    uint32_t last_click_btn;
    uint32_t high_surrogate;
    int in_ime_comp;
    int active_caret;
    float caret_x, caret_y, caret_w, caret_h;
    uint64_t tick_target_ns;
    uint64_t tick_enter_ns;
    uint64_t tick_period_ns;
    int tick_is_timer;
    uint64_t last_gpu_ns;
    uint64_t last_frame_ns;
    uint32_t bg_rgb;
    uint32_t appearance;
    uint32_t vibrancy;
    uint32_t style;
    uint32_t test_input;
    int has_saved_placement;
    WINDOWPLACEMENT saved_placement;
    DWORD saved_style;
    DWORD saved_ex_style;
    int modal_blocked;
    int secure_input;
    const uint8_t *boot_bgra;
    uint32_t boot_w;
    uint32_t boot_h;
} ZwbWin;

// ---- Utilities (win_loop.c) ----
uint64_t zwb_now_ns(void);
uint32_t zwb_main_thread_id(void);
int zwb_is_main_thread(void);
HWND zwb_msg_window(void);
wchar_t *zwb_utf8_to_wide(const uint8_t *utf8, size_t len, size_t *out_wlen);
char *zwb_wide_to_utf8(const wchar_t *wide, int wlen, size_t *out_len);
void zwb_copy_str_clamp(const char *src, size_t src_len, char *dst, size_t dst_cap);
void zwb_app_event_push(uint32_t kind, uint32_t a, uint32_t b);
void zwb_lifecycle_push(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, const uint8_t *bytes, uint32_t len);
void zwb_guard_beat(void);
void zwb_guard_rest(void);
int zwb_win_handle_copydata(const COPYDATASTRUCT *cds);
LRESULT zwb_session(HWND hwnd, UINT msg, WPARAM wp);

// ---- Window internal hooks (win_window.c) ----
ZwbWin *zwb_win_lookup(zw_id id);
ZwbWin *zwb_win_from_hwnd(HWND hwnd);
HWND zwb_win_primary_hwnd(void);
int zwb_win_any_unpaused(void);
void zwb_win_vsync_clear(void);
void zwb_win_dispatch_vsync(void);
void zwb_win_apply_cursor(ZwbWin *w);
void zwb_win_emit_frame(ZwbWin *w, int is_timer);
void zwb_win_emit_state(ZwbWin *w);
int zwb_win_is_win11(void);
void zwb_win_get_dpi_and_scale(HWND hwnd, UINT *out_dpi, float *out_scale);
void zwb_win_compute_chrome(ZwbWin *w, zw_chrome *out);
void zwb_win_set_fullscreen_internal(ZwbWin *w, int enter);
void zwb_win_get_monitor_work_area(HWND hwnd, RECT *out_work, float *out_scale, uint32_t *out_id);
void zwb_win_refresh_vsync_thread(void);
void zwb_win_attach_pending_dnd(void);
int zwb_win_is_key_internal(ZwbWin *w);
void zwb_win_request_close_internal(ZwbWin *w);
void zwb_win_bring_all_front(void);

// ---- Input & IME hooks (win_input.c) ----
int zwb_input_handle_msg(ZwbWin *w, UINT msg, WPARAM wp, LPARAM lp, LRESULT *out);
int zwb_input_synth_dispatch(ZwbWin *w, const zw_synth *ev);
void zwb_input_discard_marked(ZwbWin *w);
void zwb_input_set_caret(ZwbWin *w, float x, float y, float width, float height);
void zwb_input_pointer_cancel(ZwbWin *w);
uint32_t zwb_input_current_mods(void);

// ---- Clipboard & OLE DropTarget hooks (win_clipboard_dnd.c) ----
void zwb_dnd_attach(ZwbWin *w);
void zwb_dnd_detach(ZwbWin *w);
uint8_t *zwb_encode_png_rgba(const uint8_t *rgba, uint32_t w, uint32_t h, size_t *out_len);
uint8_t *zwb_dib_to_png(const void *dib, size_t dib_size, size_t *out_len);

// ---- Tray & Menu hooks (win_tray_menu.c) ----
int zwb_tray_handle_msg(UINT msg, WPARAM wp, LPARAM lp, LRESULT *out);
int zwb_menu_handle_command(uint32_t cmd_id);
int zwb_menu_dispatch_accel(const zw_input *in);
// The icon of the program (`windows: Windows { icon, .. }` in package.blood), or the plain one of Windows. Not to be destroyed.
HICON zwb_program_icon(void);
HICON zwb_icon_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h);
int zwb_tray_notify_balloon(const wchar_t *title, const wchar_t *body);
void zwb_tray_taskbar_created(void);

// ---- Hotkey & Services hooks (win_services.c) ----
int zwb_hotkey_handle_msg(WPARAM wp, LPARAM lp);
void zwb_services_cleanup(void);

// ---- UI Automation hooks (win_ax.c) ----
int zwb_ax_handle_getobject(ZwbWin *w, WPARAM wp, LPARAM lp, LRESULT *out);
void zwb_ax_detach(ZwbWin *w);
void zwb_ax_notify_changed(ZwbWin *w, int layout, uint32_t focus_index, uint32_t focus_gen);
int zwb_ax_notify_announce(ZwbWin *w, const uint8_t *utf8, size_t len, int assertive);

#endif
