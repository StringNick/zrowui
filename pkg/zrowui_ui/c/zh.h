// The host contract in C. One system fills in a `zh_system` and registers it; the Blood side calls the functions of the first part.
//
// Two threads. The system's own (UIKit, the Android UI thread, AppKit) and the one the app runs on. On iOS and Android they are two, and the
// system owns the loop: it pushes events and never waits for the app, except where it takes the surface away. On macOS both are the main thread,
// and `wait` pumps AppKit.
//
// The number of a window is 1 for the first and goes up to ZH_WINDOWS; `zh_open` gives the lowest one that is free. 0 is no window, and as the window of
// an event it means the whole app. A call for a window that is not open does nothing.
#ifndef ZH_H
#define ZH_H

#include <stddef.h>
#include <stdint.h>

enum { ZH_FIRST = 1u, ZH_WINDOWS = 16u };

// Kinds of `zh_poll`. 1..15 are those of `zui_macos_host_poll` (ui_host_shim.h), with the same words.
enum {
    ZH_EV_NONE = 0,
    ZH_EV_FRAME = 1,          // the display wants the next frame: f = [period in ms]
    ZH_EV_CLOSE = 3,
    ZH_EV_INPUT = 4,
    ZH_EV_WHEEL = 5,
    ZH_EV_TEXT_INSERT = 7,
    ZH_EV_TEXT_MARK = 8,
    ZH_EV_TEXT_UNMARK = 9,
    ZH_EV_EDIT = 13,          // chosen in the Edit menu: u = [ZH_EDIT_*]
    ZH_EV_MAGNIFY = 14,
    ZH_EV_AX_ACTION = 15,     // u = [node index, node generation, ZH_AX_*]
    ZH_EV_TOUCH = 20,         // u = [ZH_TOUCH_*, finger], f = [x, y, force]
    ZH_EV_SCREEN = 21,        // size, insets, keyboard, colors or text size changed: ask `zh_screen`
    ZH_EV_SURFACE = 22,       // a surface came or goes: ask `zh_surface`
    ZH_EV_LIFE = 23,          // u = [ZH_LIFE_*], of the whole app
    ZH_EV_BACK = 24,          // u = [ZH_BACK_*], f = [progress 0..1, x, y]
    ZH_EV_FIELD = 25,         // the keyboard changed the text: u = [from, to, selection from, selection to, number, ZH_FIELD_*] in UTF-16 units,
                              // text = what stands between `from` and `to` now
    ZH_EV_ANSWER = 26,        // to `zh_ask`: u = [id low, id high, ZH_ANSWER_*], text = JSON
    ZH_EV_SYSTEM = 27,        // something nobody asked for: text = JSON of `SystemEvent`
    ZH_EV_WAKE = 28,          // another thread called `zh_wake`
    ZH_EV_KEY = 29,           // a key by its DOM name in text: u = [1 down or 0 up, ZH_MOD_*, repeated]
    ZH_EV_PICTURE = 30,       // the camera has a new picture: ask `zh_take_picture`
    ZH_EV_QUIT = 31,          // the whole app is asked to end: u = [ZH_QUIT_*]. It closes its windows, or goes on and calls `zh_stay`
    ZH_EV_REOPEN = 32,        // the person clicked the icon of the app, and none of its windows is to be seen
    ZH_EV_TRAY = 33,          // u = [ZH_TRAY_*, the number of the item]
    ZH_EV_MENU = 34,          // chosen in the menu bar: u = [the number of the command]. The window is the one in front
};

enum { ZH_TOUCH_DOWN = 0, ZH_TOUCH_MOVE = 1, ZH_TOUCH_UP = 2, ZH_TOUCH_CANCEL = 3 };
enum { ZH_LIFE_ACTIVE = 1, ZH_LIFE_INACTIVE = 2, ZH_LIFE_BACKGROUND = 3, ZH_LIFE_FOREGROUND = 4, ZH_LIFE_MEMORY_LOW = 5 };
enum { ZH_QUIT_PERSON = 0, ZH_QUIT_SYSTEM = 1 /* a logout, which may wait for the answer, or a signal */ };
enum { ZH_TRAY_CLICK = 0, ZH_TRAY_ITEM = 1 };
enum { ZH_EDIT_COPY = 1, ZH_EDIT_CUT, ZH_EDIT_PASTE, ZH_EDIT_SELECT_ALL, ZH_EDIT_UNDO, ZH_EDIT_REDO };
enum { ZH_BACK_BEGIN = 0, ZH_BACK_PROGRESS = 1, ZH_BACK_COMMIT = 2, ZH_BACK_CANCEL = 3 };
enum { ZH_AX_PRESS = 1, ZH_AX_FOCUS = 2, ZH_AX_SCROLL_DOWN = 3, ZH_AX_SCROLL_UP = 4, ZH_AX_SHOW = 5 /* it is read now: bring it into view */ };
enum { ZH_ANSWER_OK = 0, ZH_ANSWER_DENIED = 1, ZH_ANSWER_CANCELLED = 2, ZH_ANSWER_UNAVAILABLE = 3, ZH_ANSWER_FAILED = 4 };
// PLAIN: the text is typed. MARKED: an input method still works on it. LEFT: the marked text stays as it is. HIDDEN: the person put the keyboard away.
enum { ZH_FIELD_PLAIN = 0, ZH_FIELD_MARKED = 1, ZH_FIELD_LEFT = 2, ZH_FIELD_HIDDEN = 3 };
enum { ZH_MOD_SHIFT = 1u, ZH_MOD_CONTROL = 2u, ZH_MOD_ALT = 4u, ZH_MOD_META = 8u };
enum { ZH_OK = 0, ZH_UNAVAILABLE = -1, ZH_STOPPED = -2 };
// Bits of `zh_stand`. SEEN: some of the window is on a display. ASIDE: it fills the screen or lies in the Dock, so its place is not the one it goes back to.
enum { ZH_STAND_SEEN = 1u, ZH_STAND_ASIDE = 2u };
enum { ZH_SURFACE_NONE = 0, ZH_SURFACE_METAL = 1, ZH_SURFACE_ANDROID = 2, ZH_SURFACE_WAYLAND = 3, ZH_SURFACE_WIN32 = 4 };

// Bits of `zh_screen_info.flags`.
enum {
    ZH_SCREEN_DARK = 1u, ZH_SCREEN_REDUCED_MOTION = 2u, ZH_SCREEN_CONTRAST = 4u, ZH_SCREEN_BOLD_TEXT = 8u, ZH_SCREEN_TOUCH = 16u,
    ZH_SCREEN_AX_ON = 32u, ZH_SCREEN_RTL = 64u,
};

typedef struct zh_screen_info {
    uint32_t w_px, h_px;
    float scale;                         // pixels in a point
    float safe[4];                       // top, right, bottom, left, in points
    float caption[3];                    // left, right, top of integrated title bar controls, in points
    float keyboard;                      // what the on-screen keyboard covers from the bottom, in points
    float text_scale;                    // the text size the person chose, 1 is the usual one
    float corner;                        // radius of the display's corners in points, 0 when not known
    uint32_t flags;
} zh_screen_info;

// What the app says of the field that has the focus. Offsets are UTF-16 units of `text`.
typedef struct zh_editor {
    uint32_t active;
    uint32_t version;                    // goes up with every change of the text or the selection that the app made
    uint32_t seen;                       // the last ZH_EV_FIELD the app has taken in
    uint32_t kind;                       // ZH_KEYS_*
    uint32_t enter;                      // ZH_ENTER_*
    uint32_t traits;                     // ZH_TRAIT_*
    uint32_t sel_from, sel_to;
    float caret[4];
    const char *text;                    // UTF-8, valid during the call
    uint32_t text_len;
} zh_editor;

enum { ZH_KEYS_TEXT = 0, ZH_KEYS_URL = 1, ZH_KEYS_EMAIL = 2, ZH_KEYS_NUMBER = 3, ZH_KEYS_PHONE = 4, ZH_KEYS_DECIMAL = 5 };
enum { ZH_ENTER_DEFAULT = 0, ZH_ENTER_SEND = 1, ZH_ENTER_SEARCH = 2, ZH_ENTER_GO = 3, ZH_ENTER_DONE = 4, ZH_ENTER_NEXT = 5 };
enum { ZH_TRAIT_MULTILINE = 1u, ZH_TRAIT_SECURE = 2u, ZH_TRAIT_LITERAL = 4u /* no corrections, no capitals */ };

// Flags of `zh_open`. CAPTURE: what is drawn can be read back. ASKS: the app is asked before the window closes, so the small menu bar has Close Window.
// PANEL: it has no frame, is clear where nothing is drawn, and lies over the other apps without taking their place. A press outside and Escape are its
// close button. `zh_set_place` moves it at any time. TITLEBAR: integrated transparent title bar (`flags >> 16 & 0xFF` is height in points; 0 is default).
enum { ZH_OPEN_CAPTURE = 1u, ZH_OPEN_ASKS = 2u, ZH_OPEN_PANEL = 4u, ZH_OPEN_TITLEBAR = 8u, ZH_OPEN_TITLEBAR_HEIGHT_SHIFT = 16u };

// ---- What Blood calls, all on the thread of the app ----

// The number of the new window, or an error below 0. A system without `Ability.ManyWindows` has one at a time.
// The id of the app, for a system that reads it from the window and not from a bundle: Linux. Before the first `zh_open`. One that is NULL, empty, longer
// than 255 bytes, or has '/' or an ASCII control byte (including 0) counts as none. `zh_app_id` is "" then.
void zh_set_app_id(const uint8_t *id, size_t id_len);
const char *zh_app_id(void);
int32_t zh_open(const uint8_t *title, size_t title_len, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, uint64_t gpu_device);
void zh_show(uint32_t win);
// Before all other windows, with the keys. Nothing for one that was not shown yet.
void zh_front(uint32_t win);
void zh_set_title(uint32_t win, const uint8_t *title, size_t title_len);
// Hands the current left mouse press to the system to move or zoom the window. 0: nothing moved, 1: dragged, 2: zoomed, 3: click.
uint32_t zh_window_drag(uint32_t win);
// Where the content of the window stands, f = [x, y, w, h] in points, from the top left of the first display; the answer is bits of ZH_STAND_*. A system
// that does not tell says SEEN and a width of 0. When it may have changed, ZH_EV_WAKE or ZH_EV_FRAME comes with the window.
uint32_t zh_stand(uint32_t win, float *f, size_t fn);
// Between `zh_open` and `zh_show`.
void zh_set_place(uint32_t win, const float *f, size_t fn);
// The room for windows on each display, rows of [x, y, w, h], the first display first. Returns how many there are, also when they did not fit.
uint32_t zh_displays(float *f, size_t fn);
// What the system's own functions for windows know it by (`desktop_win_*` of zrowui_ui), 0 when there are none.
uint64_t zh_native(uint32_t win);
// What the window has not been polled for is gone with it.
void zh_close(uint32_t win);
// Sleeps until any window has something to poll or `timeout_ms` is over. ZH_STOPPED: the app has to end.
int32_t zh_wait(uint32_t timeout_ms);
// Wakes `zh_wait` when a descriptor can be read or has come to its end (on Windows: when a handle is signalled), or when a process ends. `slot` is one of
// ZH_WATCHES and free, and tells once. ZH_UNAVAILABLE: there is no loop yet, or none that can do it. Another error: there is nothing to watch. A watch goes
// before its descriptor is closed.
enum { ZH_WATCHES = 64, ZH_WATCH_READABLE = 0, ZH_WATCH_EXIT = 1 };
int32_t zh_watch(uint32_t slot, uint32_t what, int32_t of);
void zh_watch_stop(uint32_t slot);
// A bit for each slot that has told since the last call.
uint64_t zh_watched(void);
// The app goes on although it was asked to end. A logout that waits for it is called off.
void zh_stay(void);
// The icon of the app in the menu bar or beside the clock, one at a time. While it is there `zh_wait` goes on without a window too. An error below 0.
int32_t zh_tray_open(void);
void zh_tray_close(void);
// A PNG. `mask`: only its alpha counts, and the system gives the colour.
int32_t zh_tray_icon(const uint8_t *png, size_t len, int32_t mask);
// `beside` stands beside the icon where there is room for it.
void zh_tray_text(const uint8_t *beside, size_t beside_len, const uint8_t *tip, size_t tip_len);
// `top` rows as `pack_menu` of zrowui_services writes them. `clicks`: a click comes as ZH_EV_TRAY, and only the other button opens the menu.
int32_t zh_tray_menu(const uint8_t *rows, size_t len, uint32_t top, int32_t clicks);
// Where the icon is, and the room of the display it is on: f = [x, y, w, h] twice, as `zh_stand` has it. 0: it is not to be seen.
int32_t zh_tray_place(float *f, size_t fn);
// The menus of the app between that of the system and "Window", where a system has a bar for all windows; before that it has only those two. `top` rows as
// `MenuItem.pack` of zrowui_platform_macos writes them, and for each command its number and bits: 1 it can be chosen, 2 it is checked.
int32_t zh_menu_bar(const uint8_t *rows, size_t len, uint32_t top, const uint32_t *states, size_t words);
// The next event of any window, in their order; `win` is the one it belongs to, 0 for the whole app.
int32_t zh_poll(uint32_t *win, uint32_t *u, size_t un, float *f, size_t fn, uint64_t *ts_ns, uint8_t *chars, size_t cn, uint32_t *chars_len);
// All of the text of the event polled last.
int32_t zh_text(uint8_t *out, size_t cap, uint32_t *len);
uint64_t zh_surface(uint32_t win, uint32_t *kind, uint32_t *generation);
// The connection a surface of Wayland belongs to, 0 for the others.
uint64_t zh_surface_display(void);
// Bottom corner radius in physical pixels when the app draws the window frame; 0 leaves corners square.
float zh_surface_corner_radius(uint32_t win);
// The app holds nothing of any surface up to `generation` any more. The system may be waiting for this.
void zh_surface_done(uint32_t win, uint32_t generation);
// A frame of this size is on its way to the display.
void zh_presented(uint32_t win, uint32_t w_px, uint32_t h_px);
// Moves a finger as a benchmark wants it, from a thread of its own: the finger of a person does not wait for the app either. Rows of four: ms since
// the call, ZH_TOUCH_*, x and y in points. One way at a time, in the first window.
int32_t zh_play(const float *rows, size_t n);
int32_t zh_playing(void);
// On a phone it is known before the window is open. f = [scale, safe top, right, bottom, left, keyboard, text scale, corner], u = [w_px, h_px, flags]
void zh_screen(uint32_t win, float *f, size_t fn, uint32_t *u, size_t un);
void zh_set_frames(uint32_t win, int32_t on);
// u = [active, version, seen, kind, enter, traits, selection from, selection to], f = [x, y, w, h] of the caret
void zh_set_editor(uint32_t win, const uint32_t *u, size_t un, const float *f, size_t fn, const uint8_t *text, size_t text_len);
void zh_set_cursor(uint32_t win, int32_t kind);
// The app has a place to go back to: the gesture or the button of the system is for it, and comes as ZH_EV_BACK.
void zh_set_back(uint32_t win, int32_t on);
// The color of the app under the bars of the system: 0xBBGGRR.
void zh_set_ground(uint32_t win, uint32_t rgb);
int32_t zh_park(uint32_t win, uint64_t iosurface, uint32_t w, uint32_t h, uint32_t mode);
void zh_set_ax(uint32_t win, const uint8_t *packed, size_t packed_len, const uint32_t *dropped, size_t dropped_count, int32_t layout_changed, uint32_t focus_index, uint32_t focus_generation);
uint64_t zh_caps(void);
// What the app has declared in `mobile.uses`; all bits where nothing has to be declared.
uint64_t zh_uses(void);
int64_t zh_unix_ms(void);
// A line for who writes the app, in the log of the system.
void zh_log(const uint8_t *text, size_t len);
// `json` is a `HostAsk`. The answer comes as ZH_EV_ANSWER with `id`. Not ZH_OK: no answer will come.
int32_t zh_ask(uint64_t id, const uint8_t *json, size_t len);
// Removes and returns the oldest queued ZH_EV_ANSWER without consuming other events or calling window poll.
// 0: none waiting. 1: popped into `out` (`*len` bytes). 2: `out` is shorter than `*len`, nothing removed.
int32_t zh_poll_answer(uint64_t *id, uint32_t *status, uint8_t *out, size_t cap, uint32_t *len);
// Resolves a desktop window id (`desktop_win_open`) to its native handle (`NSWindow *` or `HWND`), or 0.
uint64_t zh_window_native(uint64_t win_id);
// Cancels active `HostAsk` file panels (all, or those attached as sheets to `native_window`).
void zh_panels_cancel_all(void);
void zh_panels_window_closing(uint64_t native_window);
// Tests: while on, macOS `HostAsk` file panels track cancellation/ownership without presenting AppKit sheets.
void zh_panels_test_hidden(int32_t on);
// The newest picture of the camera, size = [w, h]: what the renderer takes as a live image. 0 when there is none since the last call. It stays good
// until two more were taken, or `zh_drop_pictures`, so that a frame on the GPU still has it.
uint64_t zh_take_picture(uint32_t *size, size_t n);
void zh_drop_pictures(void);
// Any thread. Waits for a small copy of what the camera sees with a number above `after`; 0 when none came. `read` is ZH_OK while it is still that one.
uint64_t zh_frame_wait(uint64_t after, uint32_t timeout_ms, uint32_t *size, size_t n);
int32_t zh_frame_read(uint64_t number, uint8_t *out, size_t cap);
// UTF-8 of a ZH_INFO_*; the length is what there is, also when it did not fit.
int32_t zh_info(uint32_t what, uint8_t *out, size_t cap, uint32_t *len);
// Any thread.
void zh_wake(void);
uint64_t zh_wake_fn_ptr(void);
uint64_t zh_u32_ptr(const uint32_t *buf, size_t len);
int32_t zh_cpu_boot_enabled(void);
int32_t zh_cpu_boot_present(uint32_t w, uint32_t h, const float *clear_4, size_t clear_len,
                            uint64_t instances_ptr, uint32_t instance_count,
                            const uint32_t *batches_7, size_t batches_len,
                            const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                            const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h);
void zh_cpu_boot_retire(void);
void zh_cpu_boot_resume(void);  // after a retire: no Vulkan surface came of it, or there is a new one
int32_t zh_cpu_boot_raster_rgba(uint8_t *out_rgba, size_t out_len, uint32_t w, uint32_t h,
                                const float *clear_4, size_t clear_len,
                                uint64_t instances_ptr, uint32_t instance_count,
                                const uint32_t *batches_7, size_t batches_len,
                                const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                                const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h);
int32_t zh_cpu_boot_can_raster(const void *instances, uint32_t inst_count,
                               const uint32_t *batches_7, uint32_t batch_count);
int32_t zh_cpu_boot_raster(uint8_t *dst, uint32_t dst_stride, uint32_t w, uint32_t h, int32_t out_rgba,
                           float clear_r, float clear_g, float clear_b, float clear_a,
                           const void *instances, uint32_t inst_count,
                           const uint32_t *batches_7, uint32_t batch_count,
                           const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                           const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h);

enum {
    ZH_INFO_SYSTEM = 0,        // "ios 26.0"
    ZH_INFO_DATA_DIR = 1,      // files of the app that are kept
    ZH_INFO_CACHE_DIR = 2,
    ZH_INFO_LOCALE = 3,        // "en-US"
    ZH_INFO_APP_ID = 4,
    ZH_INFO_APP_VERSION = 5,
    ZH_INFO_LAUNCH = 6,        // options given to the app at the start, one a line
    ZH_INFO_FONT_DIR = 7,      // the folder with the fonts of the system
};

// ---- What a system fills in. Everything runs on the thread of the app; NULL means there is no such thing here.
// `win` is always a window that is open; the number is given before `open` is called ----

enum { ZH_CAN_MANY_WINDOWS = 1u << 1 };  // the bit of `Ability` that `zh_open` looks at

// NULL in `zh_system` where there is no tray. The functions are called between `open` and `close`.
typedef struct zh_tray {
    int32_t (*open)(void);
    void (*close)(void);
    int32_t (*icon)(const uint8_t *png, size_t len, int mask);
    void (*text)(const uint8_t *beside, size_t beside_len, const uint8_t *tip, size_t tip_len);
    int32_t (*menu)(const uint8_t *rows, size_t len, uint32_t top, int clicks);
    int32_t (*place)(float f[8]);
} zh_tray;

// NULL in `zh_system` where the loop cannot do it.
typedef struct zh_watcher {
    int32_t (*start)(uint32_t slot, uint32_t what, int32_t of);
    void (*stop)(uint32_t slot);
    uint64_t (*told)(void);
} zh_watcher;

typedef struct zh_system {
    uint64_t caps;             // bits of `Ability` (caps.blood), in its order
    uint64_t uses;             // bits of `Use` (permission.blood), in its order
    int32_t (*open)(uint32_t win, const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device);
    void (*show)(uint32_t win);
    void (*close)(uint32_t win);
    void (*front)(uint32_t win);
    void (*title)(uint32_t win, const char *title);
    uint32_t (*window_drag)(uint32_t win);
    uint32_t (*stand)(uint32_t win, float place[4]);
    void (*place)(uint32_t win, const float place[4]);
    uint32_t (*displays)(float *rows, uint32_t cap);  // writes up to `cap` rows, returns how many there are
    uint64_t (*native)(uint32_t win);
    int32_t (*wait)(uint32_t timeout_ms);
    void (*stay)(void);
    // For a system with a queue of its own; asked when the common one is empty. `text` gives what its last event carried.
    int32_t (*poll)(uint32_t *win, uint32_t *u, float *f, uint64_t *ts_ns, uint8_t *chars, uint32_t *chars_len);
    int32_t (*text)(uint8_t *out, size_t cap, uint32_t *len);
    void (*frames)(uint32_t win, int on);
    void (*editor)(uint32_t win, const zh_editor *e);
    void (*cursor)(uint32_t win, int kind);
    void (*back)(uint32_t win, int on);
    void (*ground)(uint32_t win, uint32_t rgb);
    void (*ax)(uint32_t win, const uint8_t *packed, size_t len, const uint32_t *dropped, size_t dropped_count, int layout_changed, uint32_t focus_index, uint32_t focus_generation);
    int32_t (*ask)(uint64_t id, const char *json, size_t len);
    int32_t (*info)(uint32_t what, char *out, size_t cap);  // bytes written
    void (*wake)(void);
    void *(*display)(void);    // `zh_surface_display`
    int32_t (*cpu_boot_enabled)(void);
    int32_t (*cpu_boot_present)(uint32_t w, uint32_t h, const float *clear_4, size_t clear_len,
                                uint64_t instances_ptr, uint32_t instance_count,
                                const uint32_t *batches_7, size_t batches_len,
                                const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                                const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h);
    void (*cpu_boot_retire)(void);
    void (*cpu_boot_resume)(void);
    const zh_tray *tray;
    int32_t (*menu_bar)(const uint8_t *rows, size_t len, uint32_t top, const uint32_t *states, size_t words);
    const zh_watcher *watcher;
    float (*corner_radius)(uint32_t win);  // `zh_surface_corner_radius`; appended to preserve earlier offsets
    void (*presented)(uint32_t win);       // called after a frame was presented to the window
    uint64_t (*window_native)(uint64_t win_id);
    void (*poll_answers)(void);
    void (*cancel_panels)(void);
    // Optional (iOS): parks the window on a single IOSurface (mode 0, takes ownership of retained IOSurfaceRef),
    // unparks to a fresh CAMetalLayer (mode 1), clears the idle overlay after first scheduled present (mode 2),
    // or probes support (mode 3). Returns 1 when handled/supported, 0 otherwise.
    int32_t (*park)(uint32_t win, uint64_t iosurface, uint32_t w, uint32_t h, uint32_t mode);
} zh_system;

void zh_register(const zh_system *system);

// ---- What a system calls, any thread ----

void zh_push(uint32_t win, int32_t kind, const uint32_t *u, uint32_t un, const float *f, uint32_t fn, uint64_t ts_ns, const char *text, size_t text_len);
// A finger that moves twice before the app looks has only moved to where it is now.
void zh_push_touch(uint32_t win, uint32_t action, uint32_t finger, float x, float y, float force, uint64_t ts_ns);
void zh_push_frame(uint32_t win, float period_ms);
void zh_push_answer(uint64_t id, uint32_t status, const char *json, size_t len);
void zh_push_system(const char *json, size_t len);
// For what comes many times a second and is only worth its last word: one that still waits gets the new words, in its place, and the app is not woken again.
enum { ZH_NEWEST_MOTION = 1u };
void zh_push_newest(uint32_t what, const char *json, size_t len);
// zh_motion.c. Readings are pushed from now on at most `hz` times a second, 1 to 100: the rate that comes back.
uint32_t zh_motion_begin(uint32_t hz);
enum { ZH_MOTION_APPLE, ZH_MOTION_ANDROID };
// One reading as the system has it, by the axes of the device: gravity, acceleration without it, turning (3 each), and how the device stands as x, y, z, w.
// Then the same against north, if there is a compass. `turn`: by how many quarters the device is turned against the clock from the way its screen shows.
// Of two threads only one at a time.
void zh_motion_read(uint32_t system, uint32_t turn, uint64_t at_ns, const float *v, size_t n);
void zh_put_screen(uint32_t win, const zh_screen_info *s);
// The app gets a surface to draw on. A new generation each time, also for the same one.
void zh_put_surface(uint32_t win, void *native, uint32_t kind);
// Takes it away and waits until the app has let go of it. 0 when it did in time.
int zh_take_surface(uint32_t win, uint32_t timeout_ms);
// Waits until a frame of this size was presented. 0 when it was.
int zh_wait_presented(uint32_t win, uint32_t w_px, uint32_t h_px, uint32_t timeout_ms);
// A picture that is on the GPU. `live`: a texture and what keeps it (Metal, `zr_mtl_live`), or an `AHardwareBuffer *` and its image. `drop` is called once,
// on any thread, when nobody looks at it any more. A new one takes the place of one the app has not looked at.
typedef struct zh_picture {
    void *live[2];
    uint32_t w, h;
    void (*drop)(struct zh_picture *p);
} zh_picture;
void zh_put_picture(const zh_picture *p);
// Somebody waits for a copy; then `rgba` (w * h * 4, copied) is one.
int zh_wants_frame(void);
void zh_put_frame(const uint8_t *rgba, uint32_t w, uint32_t h);
// `zh_wait` answers ZH_STOPPED from now on.
void zh_stop(void);
uint64_t zh_now_ns(void);
// Starts the app's own thread, with a big stack, on the function its library exports. Once per process. `ended` hears on that thread what it gave back.
int zh_start_app(int32_t (*app_main)(void), int32_t (*enter)(void), void (*leave)(void), void (*ended)(int32_t code));

#endif
