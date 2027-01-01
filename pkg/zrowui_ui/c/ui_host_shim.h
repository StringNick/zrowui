// Minimal C trampoline for Mode 2 Pure-Blood UI:
//   1. Native macOS AppKit `zw_host` event ring queue (with full keyboard + IME callbacks).
//   2. Hot-reload dynamic view entrypoint invocation (`dlopen` -> `zui_dl_call_view_render`).
#ifndef ZROWUI_UI_HOST_SHIM_H
#define ZROWUI_UI_HOST_SHIM_H

#include <stddef.h>
#include <stdint.h>

// Event kinds returned by `zui_macos_host_poll`.
enum {
    ZUI_EV_NONE = 0,
    ZUI_EV_FRAME = 1,
    ZUI_EV_RESIZE = 2,
    ZUI_EV_CLOSE = 3,
    ZUI_EV_INPUT = 4,
    ZUI_EV_WHEEL = 5,
    ZUI_EV_STATE = 6,
    ZUI_EV_TEXT_INSERT = 7,
    ZUI_EV_TEXT_MARK = 8,
    ZUI_EV_TEXT_UNMARK = 9,
    ZUI_EV_DROP_OVER = 10,
    ZUI_EV_DROP_LEAVE = 11,
    ZUI_EV_DROP = 12,
    ZUI_EV_EDIT = 13,
    ZUI_EV_MAGNIFY = 14,
    ZUI_EV_AX_ACTION = 15,
};

uint64_t zui_macos_host_create(void);
void zui_macos_host_destroy(uint64_t handle);
uint64_t zui_macos_host_ptr(uint64_t handle);
void zui_macos_host_set_text_active(uint64_t handle, int32_t active);
// The menu bar is zrowui's own: its key equivalents come before the app, which cannot have given them another meaning there.
void zui_macos_host_set_menu_first(uint64_t handle, int32_t on);
// Returns 1 if window visibility/occlusion or state changed since the last call (and clears the flag), else 0.
int32_t zui_macos_host_take_window_changed(uint64_t handle);
// Publishes the live accessibility node tree snapshot (parents before children) and dropped element IDs for VoiceOver/NSAccessibility.
void zui_macos_host_set_ax_tree(
    uint64_t handle,
    const uint8_t *packed,
    size_t packed_len,
    const uint32_t *dropped,
    size_t dropped_count
);
uint32_t zui_macos_host_ax_count(uint64_t handle);
// Returns 1 once an OS accessibility client (VoiceOver / UIA) has queried the AX tree, else 0.
int32_t zui_macos_host_ax_queried(uint64_t handle);

// Where the caret of the focused field is, in view points: an input method opens its list there. No height: not known.
void zui_macos_host_set_caret(uint64_t handle, float x, float y, float w, float height);
// Which commands of the Edit menu have something to do, bit n for ZW_EDIT_* n. A chosen one comes as ZUI_EV_EDIT.
void zui_macos_host_set_edits(uint64_t handle, uint32_t mask);
// Takes drags from other applications: 1 files, 2 pictures. Before the window is opened.
void zui_macos_host_take_drops(uint64_t handle, uint32_t kinds);
int32_t zui_macos_host_test_call(uint64_t handle, uint32_t call, uint32_t a, uint32_t b, float x, float y, const uint8_t *bytes, size_t len);

// Whole text of the text event polled last (`out_chars` below holds its first 16 bytes only); for ZUI_EV_DROP the items.
int32_t zui_macos_host_event_text(uint64_t handle, uint8_t *out, size_t cap, uint32_t *out_len);
// Sends one key press through the key route with a stand-in for the system input method. For tests; no window is needed.
int32_t zui_macos_host_test_insert(uint64_t handle, const uint8_t *utf8, size_t len);
int32_t zui_macos_host_test_key(uint64_t handle, uint32_t mode, uint32_t keycode, uint32_t modifiers, const uint8_t *chars, size_t len);

// Returns event kind (ZUI_EV_*). Writes event payload into `out_u32` (8 words) and `out_f32` (4 floats).
// For ZUI_EV_INPUT: u32 = [kind, button, modifiers, keycode, repeat, click_count, flags, provenance]
//                   f32 = [x, y, 0, 0]
// For ZUI_EV_RESIZE: u32 = [w_px, h_px, live, 0, 0, 0, 0, 0], f32 = [scale, 0, 0, 0]
// For ZUI_EV_WHEEL: u32 = [modifiers, flags, phase, momentum_phase, 0, 0, 0, 0], f32 = [x, y, dx, dy]
// For ZUI_EV_MAGNIFY: u32 = [modifiers, 0, phase], f32 = [x, y, magnification]
// For ZUI_EV_TEXT_*: u32 = [bytes, selection start, selection length, replace start, replace length, from a key press] in UTF-16
// For ZUI_EV_TEXT_INSERT / ZUI_EV_TEXT_MARK: chars holds UTF-8 bytes (up to 16 bytes) and `out_chars_len`.
//   `replace length` of an insert: so many units typed just before it go away (the accent list of a held key).
// For ZUI_EV_DROP_OVER / ZUI_EV_DROP: u32 = [kinds, count], f32 = [x, y]; an item is a u32 kind (1 file path, 2 PNG, 3 TIFF), a u32 length, bytes
// For ZUI_EV_EDIT: u32 = [ZW_EDIT_*]
// Writes `timestamp_ns` to `*out_ts_ns` and UTF-8 key chars (up to 16 bytes) to `out_chars`.
int32_t zui_macos_host_poll(
    uint64_t handle,
    uint32_t *out_u32,
    size_t u32_len,
    float *out_f32,
    size_t f32_len,
    uint64_t *out_ts_ns,
    uint8_t *out_chars,
    size_t chars_len,
    uint32_t *out_chars_len
);

// 1 when an event waits, and the place of the first one among those of all handles: the lowest came first.
int32_t zui_macos_host_waits(uint64_t handle, uint64_t *place);

// Loop callbacks used with `zrowui_platform_macos.loop_run`.
uint64_t zui_loop_cb_ready(void);
uint64_t zui_loop_cb_stopped(void);
uint64_t zui_loop_cb_wake(void);
uint64_t zui_loop_cb_trigger(void);
int32_t zui_loop_state_poll(uint64_t handle, uint32_t *out_ready, uint32_t *out_wakes, uint32_t *out_stop_reason);
void zui_loop_state_reset(uint64_t handle);

// Hot-reload dylib call trampolines.
uint32_t zui_dl_call_u32_void(uint64_t fn_ptr);
int64_t zui_dl_call_view_render(
    uint64_t fn_ptr,
    const uint8_t *state_ptr,
    size_t state_len,
    uint8_t *out_ptr,
    size_t out_cap
);

// Forwards desktop panel cancellation into `zrowui_host` without widening callers' `needs { DesktopHostC }`.
void zui_host_panels_cancel_all(void);
void zui_host_panels_window_closing(uint64_t native_window);

#endif
