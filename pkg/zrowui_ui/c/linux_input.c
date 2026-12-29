// Keyboard (libxkbcommon), pointer, touch, input methods and the clipboard of the Linux host.
#if defined(__linux__) && !defined(__ANDROID__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "host_json.h"
#include "linux_host.h"
#include "ui_host_shim.h"
#include "zh.h"

#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

// `zw_input` and `zw_wheel` (pkg/platform_macos/c/window_abi.h): what ui_host_shim.c takes.
typedef struct in_event {
    uint32_t kind, button;
    float x, y;
    uint32_t modifiers, keycode, repeat, click_count;
    uint64_t timestamp_ns;
    char chars[16], plain[16];
    uint32_t flags, provenance, move_kind, pointer_type;
} in_event;
typedef struct in_wheel { float x, y, dx, dy; uint32_t modifiers, flags; uint64_t timestamp_ns; uint32_t phase, momentum_phase; } in_wheel;
_Static_assert(sizeof(in_event) == 88 && sizeof(in_wheel) == 40, "the layouts of window_abi.h");
typedef struct key_platform { void *user; int (*menu)(void *, const in_event *); int (*ime)(void *, const in_event *); } key_platform;
enum { DOWN = 1, UP = 2, MOVE = 3, EXIT = 4, KEY_DOWN = 5, KEY_UP = 6, NO_RANGE = -1, IME_DORMANT = 2 };
enum { PRECISE = 1, BEGAN = 1, CHANGED = 4, ENDED = 8 };
enum { NO_KEY = 0xFFFF, FLAG_NO_KEY = 4, SCRIPTED = 1 };  // of window_abi.h

// Of libxkbcommon.so.0
#define XKB(X) \
    X(void *, xkb_context_new, (int flags)) \
    X(void, xkb_context_unref, (void *c)) \
    X(void *, xkb_keymap_new_from_string, (void *c, const char *text, int format, int flags)) \
    X(void, xkb_keymap_unref, (void *k)) \
    X(int, xkb_keymap_key_repeats, (void *k, uint32_t key)) \
    X(void *, xkb_state_new, (void *k)) \
    X(void, xkb_state_unref, (void *s)) \
    X(int, xkb_state_update_mask, (void *s, uint32_t d, uint32_t la, uint32_t lo, uint32_t dg, uint32_t lag, uint32_t log)) \
    X(uint32_t, xkb_state_key_get_one_sym, (void *s, uint32_t key)) \
    X(int, xkb_state_key_get_utf8, (void *s, uint32_t key, char *out, size_t cap)) \
    X(int, xkb_keysym_to_utf8, (uint32_t sym, char *out, size_t cap)) \
    X(int, xkb_state_mod_name_is_active, (void *s, const char *name, int kind)) \
    X(void *, xkb_compose_table_new_from_locale, (void *c, const char *locale, int flags)) \
    X(void, xkb_compose_table_unref, (void *t)) \
    X(void *, xkb_compose_state_new, (void *t, int flags)) \
    X(void, xkb_compose_state_unref, (void *s)) \
    X(int, xkb_compose_state_feed, (void *s, uint32_t sym)) \
    X(int, xkb_compose_state_get_status, (void *s)) \
    X(int, xkb_compose_state_get_utf8, (void *s, char *out, size_t cap)) \
    X(void, xkb_compose_state_reset, (void *s))
static struct { XKB(ZLX_FIELD) } xkb;

// Of libwayland-cursor.so.0, for a compositor that does not know the shapes itself.
typedef struct cursor_image { uint32_t w, h, hot_x, hot_y, delay; } cursor_image;
typedef struct cursor { unsigned count; cursor_image **images; char *name; } cursor;
static struct {
    void *(*wl_cursor_theme_load)(const char *name, int size, void *shm);
    void (*wl_cursor_theme_destroy)(void *theme);
    cursor *(*wl_cursor_theme_get_cursor)(void *theme, const char *name);
    void *(*wl_cursor_image_get_buffer)(cursor_image *image);
} themes;

static void *g_context, *g_keymap, *g_state, *g_compose_table, *g_compose;
static bool g_has_xkb;
static uint32_t g_mods;
static int32_t g_rate = 25, g_delay = 600;
static uint32_t g_held;            // evdev code of the key that repeats, 0 for none
static uint64_t g_repeat_at;

static void *g_pointer, *g_keyboard, *g_touch, *g_shape_device;
static float g_x, g_y;
static uint32_t g_hit;             // on the frame around the window
static void *g_theme, *g_cursor_surface;
static int g_theme_size;
static uint32_t g_clicks, g_click_button, g_pressed;
static uint64_t g_click_at;
static float g_click_x, g_click_y;
static struct { float dx, dy; int32_t steps_x, steps_y; uint32_t source; bool any, stop, has_steps; } g_axis;
static bool g_scrolling;           // two fingers are on the pad
static float g_speed_x, g_speed_y; // points a second
static uint64_t g_scroll_at, g_glide_at;
static zlx_win *g_rolled;           // the window the wheel turned over
static zlx_win *g_press_win;        // of the last press of the left button, until somebody made something of it

static void *g_text;               // zwp_text_input_v3
static zlx_win *g_text_win;        // the window it writes into
static bool g_text_here, g_text_enabled, g_marked;
static char *g_preedit, *g_commit;
static int32_t g_pre_from, g_pre_to;

// What another application offers: the kinds of it are bits of MIMES.
typedef struct offer { void *proxy; uint32_t mimes; } offer;
static void *g_data_device, *g_source;
static offer g_new, g_board, g_drag;  // just announced, on the clipboard, dragged over a window of ours
static zlx_win *g_drag_win;
static uint32_t g_drag_kinds, g_drag_serial;
static float g_drag_x, g_drag_y;
static char *g_copied;             // what this app offers to the others
static size_t g_copied_len;
enum { MAX_PASTES = 4, PASTE_MS = 3000 };
static struct { int fd; uint64_t id, until; char *text; size_t len, cap; } g_pastes[MAX_PASTES] = { { .fd = -1 }, { .fd = -1 }, { .fd = -1 }, { .fd = -1 } };
static const char *const MIMES[] = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT", "STRING", "text/uri-list", "image/png" };
enum { TEXT_MIMES = 5, MIME_FILES = 5, MIME_PNG = 6, MIME_COUNT = 7 };

// ---- Pointer ----

static const struct { const char *name, *old; uint32_t shape; } SHAPES[] = {
    { "default", "left_ptr", 1 }, { "text", "xterm", 9 }, { "pointer", "hand2", 4 }, { "crosshair", "cross", 8 }, { "not-allowed", "crossed_circle", 15 },
    { "grab", "openhand", 16 }, { "grabbing", "closedhand", 17 }, { "ew-resize", "sb_h_double_arrow", 26 }, { "ns-resize", "sb_v_double_arrow", 27 },
    { "w-resize", "left_side", 25 }, { "e-resize", "right_side", 18 }, { "n-resize", "top_side", 19 }, { "s-resize", "bottom_side", 22 },
    { "nw-resize", "top_left_corner", 21 }, { "ne-resize", "top_right_corner", 20 }, { "sw-resize", "bottom_left_corner", 24 }, { "se-resize", "bottom_right_corner", 23 },
};

static int edge_cursor(uint32_t edge) {
    switch (edge) { case 1: return 11; case 2: return 12; case 4: return 9; case 8: return 10; case 5: return 13; case 9: return 14; case 6: return 15; case 10: return 16; }
    return 0;
}

static void theme_cursor(int kind) {
    static const zlx_symbol rows[] = {
        { "wl_cursor_theme_load", (void **)&themes.wl_cursor_theme_load }, { "wl_cursor_theme_destroy", (void **)&themes.wl_cursor_theme_destroy },
        { "wl_cursor_theme_get_cursor", (void **)&themes.wl_cursor_theme_get_cursor }, { "wl_cursor_image_get_buffer", (void **)&themes.wl_cursor_image_get_buffer },
    };
    if (!themes.wl_cursor_image_get_buffer && !zlx_load("libwayland-cursor.so.0", rows, 4)) return;
    const char *asked = getenv("XCURSOR_SIZE");
    int size = asked ? atoi(asked) : 0, scale = (int)ceilf(zlx.pointer_win->scale);
    size = (size > 0 && size < 256 ? size : 24) * scale;
    if (!g_theme || g_theme_size != size) {
        if (g_theme) themes.wl_cursor_theme_destroy(g_theme);
        g_theme = themes.wl_cursor_theme_load(getenv("XCURSOR_THEME"), size, zlx.shm);
        g_theme_size = size;
    }
    if (!g_theme) return;
    cursor *c = themes.wl_cursor_theme_get_cursor(g_theme, SHAPES[kind].name);
    if (!c) c = themes.wl_cursor_theme_get_cursor(g_theme, SHAPES[kind].old);
    if (!c) c = themes.wl_cursor_theme_get_cursor(g_theme, "left_ptr");
    void *buffer = c && c->count ? themes.wl_cursor_image_get_buffer(c->images[0]) : NULL;
    if (!buffer) return;
    if (!g_cursor_surface) g_cursor_surface = NEW(zlx.compositor, wl_compositor_create_surface, wl_surface, NULL);
    const cursor_image *image = c->images[0];
    // The size of a buffer has to be a multiple of its scale, and a theme has the sizes it has.
    if (image->w % (uint32_t)scale || image->h % (uint32_t)scale || WL(wl_proxy_get_version)(g_cursor_surface) < 3) scale = 1;
    if (WL(wl_proxy_get_version)(g_cursor_surface) >= 3) REQ(g_cursor_surface, wl_surface_set_buffer_scale, scale);
    REQ(g_cursor_surface, wl_surface_attach, buffer, 0, 0);
    REQ(g_cursor_surface, wl_surface_damage, 0, 0, 0x7FFFFFFF, 0x7FFFFFFF);
    REQ(g_cursor_surface, wl_surface_commit);
    REQ(g_pointer, wl_pointer_set_cursor, zlx.pointer_serial, g_cursor_surface, (int32_t)image->hot_x / scale, (int32_t)image->hot_y / scale);
}

static void show_cursor(void) {
    if (!g_pointer || !zlx.pointer_win) return;
    const zlx_win *w = zlx.pointer_win;
    int kind = zlx.pointer_on == w->surface ? w->cursor : g_hit < 16u ? edge_cursor(g_hit) : 0;
    if (kind < 0 || kind >= (int)(sizeof SHAPES / sizeof SHAPES[0])) kind = 0;
    if (g_shape_device) REQ(g_shape_device, wp_cursor_shape_device_v1_set_shape, zlx.pointer_serial, SHAPES[kind].shape);
    else theme_cursor(kind);
}

void zlx_input_cursor(zlx_win *w, int kind) {
    if (w->cursor == kind) return;
    w->cursor = kind;
    if (w == zlx.pointer_win) show_cursor();
}

static bool on_content(void) { return zlx.pointer_win && zlx.pointer_on == zlx.pointer_win->surface; }

static void send_pointer(zlx_win *w, uint32_t kind, uint32_t button, uint32_t clicks) {
    in_event e = { .kind = kind, .button = button, .x = g_x, .y = g_y, .modifiers = g_mods, .click_count = clicks, .timestamp_ns = zlx_now() };
    w->calls->on_input(w->calls->user, &e);
}

static void send_wheel(float dx, float dy, uint32_t flags, uint32_t phase, uint32_t momentum) {
    in_wheel e = { .x = g_x, .y = g_y, .dx = dx, .dy = dy, .modifiers = g_mods, .flags = flags, .timestamp_ns = zlx_now(), .phase = phase, .momentum_phase = momentum };
    if (g_rolled) g_rolled->calls->on_wheel(g_rolled->calls->user, &e);
}

static void stop_glide(void) {
    if (g_glide_at) send_wheel(0.0f, 0.0f, PRECISE, 0, ENDED);
    g_glide_at = 0;
}

// What one report of the pointer said of the wheel, as one event. A wheel moves by steps of 60 points as on Windows; a pad gives points of its own.
static void flush_axis(void) {
    if (!g_axis.any && !g_axis.stop) return;
    bool fingers = g_axis.source == 1u;
    uint64_t now = zlx_now();
    if (!on_content()) { memset(&g_axis, 0, sizeof g_axis); return; }
    if (g_axis.any) {
        stop_glide();
        g_rolled = zlx.pointer_win;
        if (g_axis.has_steps) {
            uint32_t precise = g_axis.steps_x % 120 || g_axis.steps_y % 120 ? PRECISE : 0;
            send_wheel((float)g_axis.steps_x * 0.5f, (float)g_axis.steps_y * 0.5f, precise, 0, 0);
        } else {
            send_wheel(g_axis.dx, g_axis.dy, PRECISE, fingers ? (g_scrolling ? CHANGED : BEGAN) : 0, 0);
            if (fingers) {
                float dt = g_scrolling ? (float)(now - g_scroll_at) * 1e-9f : 0.0f;
                if (dt > 0.0005f) {
                    float k = fminf(dt / 0.04f, 1.0f);
                    g_speed_x += (g_axis.dx / dt - g_speed_x) * k;
                    g_speed_y += (g_axis.dy / dt - g_speed_y) * k;
                } else g_speed_x = g_speed_y = 0.0f;
                g_scroll_at = now;
                g_scrolling = true;
            }
        }
    }
    if (g_axis.stop && g_scrolling) {
        g_scrolling = false;
        send_wheel(0.0f, 0.0f, PRECISE, ENDED, 0);
        // The desktop leaves it to the app to let a list run on after the fingers have left.
        if (now - g_scroll_at < 60000000ull && hypotf(g_speed_x, g_speed_y) > 80.0f) {
            g_glide_at = now;
            send_wheel(0.0f, 0.0f, PRECISE, 0, BEGAN);
        }
    }
    memset(&g_axis, 0, sizeof g_axis);
}

static uint32_t glide(uint64_t now) {
    enum { STEP_MS = 7 };
    if (!g_glide_at) return UINT32_MAX;
    float dt = (float)(now - g_glide_at) * 1e-9f;
    if (dt < STEP_MS * 0.001f) return STEP_MS;
    // Slows down as a list on macOS does: by the time constant of 325 ms.
    float keep = expf(-dt / 0.325f), go = 0.325f * (1.0f - keep);
    send_wheel(g_speed_x * go, g_speed_y * go, PRECISE, 0, CHANGED);
    g_speed_x *= keep;
    g_speed_y *= keep;
    g_glide_at = now;
    if (hypotf(g_speed_x, g_speed_y) < 15.0f) { stop_glide(); return UINT32_MAX; }
    return STEP_MS;
}

static uint32_t count_click(uint32_t button) {
    uint64_t now = zlx_now();
    bool again = button == g_click_button && now - g_click_at < 400000000ull && fabsf(g_x - g_click_x) <= 4.0f && fabsf(g_y - g_click_y) <= 4.0f;
    g_clicks = again && g_clicks < 3u ? g_clicks + 1u : 1u;
    g_click_button = button;
    g_click_at = now;
    g_click_x = g_x;
    g_click_y = g_y;
    return g_clicks;
}

static void zoom(zlx_win *w) { REQ(w->toplevel, w->maximized ? xdg_toplevel_unset_maximized : xdg_toplevel_set_maximized); }

static void press_frame(zlx_win *w, uint32_t button, uint32_t serial, bool down) {
    if (button == 1u && down && g_hit == ZLX_HIT_MOVE) {
        REQ(w->toplevel, xdg_toplevel_show_window_menu, zlx.seat, serial, (int32_t)g_x, (int32_t)g_y - (int32_t)zlx_frame_bar(w));
        return;
    }
    if (button != 0u) return;
    if (down && g_hit < 16u && g_hit) { REQ(w->toplevel, xdg_toplevel_resize, zlx.seat, serial, g_hit); return; }
    if (down && g_hit == ZLX_HIT_MOVE) {
        if (count_click(button) == 2u) zoom(w);
        else REQ(w->toplevel, xdg_toplevel_move, zlx.seat, serial);
        return;
    }
    static uint32_t held;
    if (down) { held = g_hit; return; }
    if (held != g_hit) return;
    if (g_hit == ZLX_HIT_MIN) REQ(w->toplevel, xdg_toplevel_set_minimized);
    if (g_hit == ZLX_HIT_MAX) zoom(w);
    if (g_hit == ZLX_HIT_CLOSE) zlx_ask_close(w);
}

// What the last press of the left button becomes when the app says that the ground under it moves the window. 0: there was none. 1: the window goes with the
// pointer, and the release stays with the compositor. 2: the second press of two, the window fills the screen or goes back. 3: a click, nothing moves.
uint32_t zlx_input_carry(zlx_win *w) {
    if (g_press_win != w) return 0u;
    g_press_win = NULL;
    if (g_clicks == 2u) { zoom(w); return 2u; }
    if (!(g_pressed & 1u) || w->fullscreen) return 3u;
    g_pressed &= ~1u;
    REQ(w->toplevel, xdg_toplevel_move, zlx.seat, zlx.press_serial);
    return 1u;
}

static void moved(int32_t fx, int32_t fy) {
    g_x = (float)fx / 256.0f;
    g_y = (float)fy / 256.0f;
    zlx_win *w = zlx.pointer_win;
    if (!w) return;
    if (on_content()) { send_pointer(w, MOVE, 0, 0); return; }
    uint32_t hit = zlx_frame_hit(w, zlx.pointer_on, g_x, g_y);
    if (hit == g_hit) return;
    g_hit = hit;
    zlx_frame_hover(w, hit);
    show_cursor();
}

static int on_pointer(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)m;
    switch (op) {
        case wl_pointer_EV_enter:
            zlx.pointer_serial = a[0].u;
            zlx.pointer_on = a[1].o;
            zlx.pointer_win = zlx_win_of(a[1].o);
            g_hit = ZLX_HIT_NONE;
            moved(a[2].f, a[3].f);
            show_cursor();
            break;
        case wl_pointer_EV_leave:
            if (on_content()) send_pointer(zlx.pointer_win, EXIT, 0, 0);
            if (zlx.pointer_win) zlx_frame_hover(zlx.pointer_win, ZLX_HIT_NONE);
            zlx.pointer_on = NULL;
            zlx.pointer_win = NULL;
            g_hit = ZLX_HIT_NONE;
            break;
        case wl_pointer_EV_motion: moved(a[1].f, a[2].f); break;
        case wl_pointer_EV_button: {
            enum { BTN_LEFT = 0x110, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA, BTN_FORWARD, BTN_BACK };
            uint32_t code = a[2].u, button;
            switch (code) {
                case BTN_LEFT: button = 0; break;
                case BTN_RIGHT: button = 1; break;
                case BTN_MIDDLE: button = 2; break;
                case BTN_SIDE: case BTN_BACK: button = 3; break;
                case BTN_EXTRA: case BTN_FORWARD: button = 4; break;
                default: return 0;
            }
            bool down = a[3].u != 0u;
            stop_glide();
            zlx_win *w = zlx.pointer_win;
            if (down) zlx.serial = zlx.press_serial = a[0].u;
            if (!w) break;
            if (!on_content()) { press_frame(w, button, a[0].u, down); break; }
            if (down) {
                g_pressed |= 1u << button;
                if (button == 0u) g_press_win = w;
                send_pointer(w, DOWN, button, count_click(button));
            } else if (g_pressed & 1u << button) { g_pressed &= ~(1u << button); send_pointer(w, UP, button, g_clicks); }
            break;
        }
        case wl_pointer_EV_axis:
            if (a[1].u == 0u) g_axis.dy += (float)a[2].f / 256.0f; else g_axis.dx += (float)a[2].f / 256.0f;
            g_axis.any = true;
            if (WL(wl_proxy_get_version)(target) < 5) flush_axis();
            break;
        case wl_pointer_EV_axis_source: g_axis.source = a[0].u; break;
        case wl_pointer_EV_axis_stop: g_axis.stop = true; break;
        case wl_pointer_EV_axis_discrete:
        case wl_pointer_EV_axis_value120: {
            int32_t steps = a[1].i * (op == wl_pointer_EV_axis_discrete ? 120 : 1);
            if (a[0].u == 0u) g_axis.steps_y += steps; else g_axis.steps_x += steps;
            g_axis.has_steps = true;
            break;
        }
        case wl_pointer_EV_frame: flush_axis(); break;
    }
    return 0;
}

// The host contract knows fingers. In a window of a desktop app one finger is the left button of a mouse.
static void finger(zlx_win *w, uint32_t action, uint32_t id, float x, float y) {
    static uint32_t first = UINT32_MAX;
    if (w->hosted) { zh_push_touch(w->hosted, action, id, x, y, 0.0f, zlx_now()); return; }
    if (action == ZH_TOUCH_DOWN && first == UINT32_MAX) first = id;
    if (id != first) return;
    g_x = x;
    g_y = y;
    send_pointer(w, action == ZH_TOUCH_DOWN ? DOWN : action == ZH_TOUCH_MOVE ? MOVE : UP, 0, action == ZH_TOUCH_DOWN ? count_click(0) : action == ZH_TOUCH_MOVE ? 0 : g_clicks);
    if (action == ZH_TOUCH_UP || action == ZH_TOUCH_CANCEL) first = UINT32_MAX;
}

static int on_touch(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    static uint32_t held;  // the fingers that are on the app
    static float at[32][2];
    static zlx_win *on[32];
    (void)kind; (void)target; (void)m;
    if (op == wl_touch_EV_cancel) {
        for (uint32_t i = 0; i < 32u; i++) if (held & 1u << i && on[i]->used) finger(on[i], ZH_TOUCH_CANCEL, i, at[i][0], at[i][1]);
        held = 0;
        return 0;
    }
    if (op != wl_touch_EV_down && op != wl_touch_EV_up && op != wl_touch_EV_motion) return 0;
    int32_t id = op == wl_touch_EV_down ? a[3].i : op == wl_touch_EV_up ? a[2].i : a[1].i;
    if (id < 0 || id >= 32) return 0;
    uint32_t bit = 1u << id;
    if (op == wl_touch_EV_down) { on[id] = zlx_win_of(a[2].o); if (!on[id] || a[2].o != on[id]->surface) return 0; held |= bit; zlx.serial = a[0].u; }
    if (!(held & bit)) return 0;
    if (op != wl_touch_EV_up) {
        const union wl_argument *xy = a + (op == wl_touch_EV_down ? 4 : 2);
        at[id][0] = (float)xy[0].f / 256.0f;
        at[id][1] = (float)xy[1].f / 256.0f;
    } else held &= ~bit;
    if (on[id]->used) finger(on[id], op == wl_touch_EV_down ? ZH_TOUCH_DOWN : op == wl_touch_EV_up ? ZH_TOUCH_UP : ZH_TOUCH_MOVE, (uint32_t)id, at[id][0], at[id][1]);
    return 0;
}

// ---- Keyboard ----

static int dormant(void *user, const in_event *e) { (void)user; (void)e; return IME_DORMANT; }

// The app names these keys by their place, and here a layout may have moved them: Escape on Caps Lock, for one. So they get the place that means them.
static const struct { uint32_t sym, code; } NAMED[] = {
    { 0xff08, 14 }, { 0xff09, 15 }, { 0xfe20, 15 }, { 0xff0d, 28 }, { 0xff8d, 96 }, { 0xff1b, 1 }, { 0xff50, 102 }, { 0xff51, 105 }, { 0xff52, 103 }, { 0xff53, 106 },
    { 0xff54, 108 }, { 0xff55, 104 }, { 0xff56, 109 }, { 0xff57, 107 }, { 0xff63, 110 }, { 0xffff, 111 }, { 0xff67, 127 }, { 0xff13, 119 }, { 0xff14, 70 }, { 0xff61, 99 },
    { 0xff7f, 69 }, { 0xff95, 102 }, { 0xff96, 105 }, { 0xff97, 103 }, { 0xff98, 106 }, { 0xff99, 108 }, { 0xff9a, 104 }, { 0xff9b, 109 }, { 0xff9c, 107 }, { 0xff9e, 110 },
    { 0xff9f, 111 }, { 0xffe1, 42 }, { 0xffe2, 54 }, { 0xffe3, 29 }, { 0xffe4, 97 }, { 0xffe5, 58 }, { 0xffe9, 56 }, { 0xffea, 100 }, { 0xfe03, 100 }, { 0xffeb, 125 },
    { 0xffec, 126 }, { 0xffbe, 59 }, { 0xffbf, 60 }, { 0xffc0, 61 }, { 0xffc1, 62 }, { 0xffc2, 63 }, { 0xffc3, 64 }, { 0xffc4, 65 }, { 0xffc5, 66 }, { 0xffc6, 67 },
    { 0xffc7, 68 }, { 0xffc8, 87 }, { 0xffc9, 88 },
};

static uint32_t place_of(uint32_t sym, uint32_t code) {
    enum { COUNT = sizeof NAMED / sizeof NAMED[0] };
    for (int i = 0; i < COUNT; i++) if (NAMED[i].sym == sym) return NAMED[i].code;
    for (int i = 0; i < COUNT; i++) {
        if (NAMED[i].code != code) continue;
        // A named key that types: it stands for the key that types this on a US keyboard.
        static const char letters[] = "\0\0001234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
        uint32_t c = sym >= 'A' && sym <= 'Z' ? sym + 32u : sym;
        for (uint32_t k = 2; c && c < 128u && k < sizeof letters; k++) if ((uint32_t)(unsigned char)letters[k] == c) return k;
        return 0;
    }
    return code;
}

static void send_key(uint32_t code, bool down, bool again) {
    if (!zlx.keys) return;
    in_event e = { .kind = down ? KEY_DOWN : KEY_UP, .x = g_x, .y = g_y, .modifiers = g_mods, .keycode = code, .repeat = again, .timestamp_ns = zlx_now() };
    if (g_state) {
        uint32_t key = code + 8u, sym = xkb.xkb_state_key_get_one_sym(g_state, key);
        e.keycode = place_of(sym, code);
        if (xkb.xkb_state_key_get_utf8(g_state, key, e.chars, sizeof e.chars) >= (int)sizeof e.chars) e.chars[0] = 0;
        // With Control it is a control code, of the Latin letter in every layout: the app wants the letter.
        if (g_mods & ZH_MOD_CONTROL) {
            unsigned char c = (unsigned char)e.chars[0];
            if (c >= 1u && c <= 26u && sym < 0xfe00u) { e.chars[0] = (char)('a' + c - 1); e.chars[1] = 0; }
            else if (c < 0x20u && xkb.xkb_keysym_to_utf8(sym, e.chars, sizeof e.chars) < 1) e.chars[0] = 0;
        }
        if (down && !again && g_compose && xkb.xkb_compose_state_feed(g_compose, sym)) {
            enum { NOTHING, COMPOSING, COMPOSED, CANCELLED };
            int status = xkb.xkb_compose_state_get_status(g_compose);
            if (status == COMPOSING) return;
            if (status == COMPOSED && xkb.xkb_compose_state_get_utf8(g_compose, e.chars, sizeof e.chars) >= (int)sizeof e.chars) e.chars[0] = 0;
            if (status != NOTHING) xkb.xkb_compose_state_reset(g_compose);
            if (status == CANCELLED) return;
        }
    }
    // With Alt a letter is a command and no text.
    const key_platform types = { .ime = g_mods & ZH_MOD_ALT ? NULL : dormant };
    const zlx_calls *c = zlx.keys->calls;
    c->key_route(c->user, down ? 1u : 2u, &e, &types, c);
}

static uint32_t repeat(uint64_t now) {
    if (!g_held || g_rate <= 0) return UINT32_MAX;
    if (now >= g_repeat_at) {
        send_key(g_held, true, true);
        g_repeat_at += 1000000000ull / (uint64_t)g_rate;
        // The app was busy: what it missed is not typed all at once.
        if (g_repeat_at < now) g_repeat_at = now + 1000000000ull / (uint64_t)g_rate;
    }
    return (uint32_t)((g_repeat_at - now) / 1000000ull) + 1u;
}

static void read_keymap(int fd, uint32_t size) {
    char *text = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (text == MAP_FAILED) return;
    void *map = g_has_xkb && size && !text[size - 1u] ? xkb.xkb_keymap_new_from_string(g_context, text, 1, 0) : NULL;
    munmap(text, size);
    void *state = map ? xkb.xkb_state_new(map) : NULL;
    if (!state) { if (map) xkb.xkb_keymap_unref(map); return; }
    if (g_state) xkb.xkb_state_unref(g_state);
    if (g_keymap) xkb.xkb_keymap_unref(g_keymap);
    g_keymap = map;
    g_state = state;
}

static int on_keyboard(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    switch (op) {
        case wl_keyboard_EV_keymap: if (a[0].u == 1u) read_keymap(a[1].h, a[2].u); else close(a[1].h); break;
        case wl_keyboard_EV_enter: zlx.serial = a[0].u; zlx.keys = zlx_win_of(a[1].o); break;
        case wl_keyboard_EV_leave:
            g_held = 0;
            g_mods = 0;
            zlx.keys = NULL;
            if (g_compose) xkb.xkb_compose_state_reset(g_compose);
            break;
        case wl_keyboard_EV_key: {
            uint32_t code = a[2].u;
            bool down = a[3].u != 0u;
            zlx.serial = a[0].u;
            stop_glide();
            if (!down && code == g_held) g_held = 0;
            if (down && (!g_keymap || xkb.xkb_keymap_key_repeats(g_keymap, code + 8u))) {
                g_held = code;
                g_repeat_at = zlx_now() + (uint64_t)(g_delay > 0 ? g_delay : 1) * 1000000ull;
            }
            send_key(code, down, false);
            break;
        }
        case wl_keyboard_EV_modifiers: {
            if (!g_state) break;
            enum { EFFECTIVE = 1 << 3 };
            xkb.xkb_state_update_mask(g_state, a[1].u, a[2].u, a[3].u, 0, 0, a[4].u);
            const struct { const char *name; uint32_t bit; } mods[] = { { "Shift", ZH_MOD_SHIFT }, { "Control", ZH_MOD_CONTROL }, { "Mod1", ZH_MOD_ALT }, { "Mod4", ZH_MOD_META } };
            g_mods = 0;
            for (int i = 0; i < 4; i++) if (xkb.xkb_state_mod_name_is_active(g_state, mods[i].name, EFFECTIVE) > 0) g_mods |= mods[i].bit;
            break;
        }
        case wl_keyboard_EV_repeat_info: g_rate = a[0].i; g_delay = a[1].i; break;
    }
    return 0;
}

// ---- Input methods ----

static void sync_text(bool moved_only) {
    if (!g_text || !g_text_here) return;
    const zlx_editor *e = &g_text_win->editor;
    if (!e->on) {
        if (!g_text_enabled) return;
        g_text_enabled = false;
        REQ(g_text, zwp_text_input_v3_disable);
        REQ(g_text, zwp_text_input_v3_commit);
        return;
    }
    if (moved_only && !g_text_enabled) moved_only = false;
    if (!moved_only) {
        enum { HINT_HIDDEN = 0x40, HINT_SENSITIVE = 0x80, HINT_MULTILINE = 0x200, PURPOSE_NORMAL = 0, PURPOSE_PASSWORD = 8 };
        g_text_enabled = true;
        REQ(g_text, zwp_text_input_v3_enable);
        REQ(g_text, zwp_text_input_v3_set_content_type, (e->secure ? HINT_HIDDEN | HINT_SENSITIVE : 0u) | (e->multiline ? HINT_MULTILINE : 0u), e->secure ? PURPOSE_PASSWORD : PURPOSE_NORMAL);
    }
    REQ(g_text, zwp_text_input_v3_set_cursor_rectangle, (int32_t)e->caret[0], (int32_t)e->caret[1], (int32_t)ceilf(e->caret[2]), (int32_t)ceilf(e->caret[3]));
    REQ(g_text, zwp_text_input_v3_commit);
}

// Each window has its own; the one with the keys counts.
void zlx_input_editor(zlx_win *w, const zlx_editor *e) {
    zlx_editor *was = &w->editor;
    bool same = e->on == was->on && e->secure == was->secure && e->multiline == was->multiline;
    if (same && (!e->on || !memcmp(e->caret, was->caret, sizeof e->caret))) return;
    *was = *e;
    if (g_text_win != w) return;
    if (!e->on) g_marked = false;
    sync_text(same);
}

static void keep(char **at, const char *s) { free(*at); *at = s && *s ? strdup(s) : NULL; }

// Throws away what the input method is still working on; it begins anew.
void zlx_input_unmark(const zlx_win *w) {
    if (g_text_win != w || !g_marked) return;
    g_marked = false;
    keep(&g_preedit, NULL);
    keep(&g_commit, NULL);
    sync_text(false);
}

static uint32_t units(const char *s, int32_t bytes) {
    uint32_t n = 0;
    for (int32_t i = 0; i < bytes && s[i]; i++) { unsigned char c = (unsigned char)s[i]; n += (c & 0xC0u) == 0x80u ? 0u : c >= 0xF0u ? 2u : 1u; }
    return n;
}

static int on_text(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    if (op == zwp_text_input_v3_EV_enter) g_text_win = zlx_win_of(a[0].o);
    if (!g_text_win) return 0;
    const zlx_calls *c = g_text_win->calls;
    switch (op) {
        case zwp_text_input_v3_EV_enter: g_text_here = true; g_text_enabled = false; sync_text(false); break;
        case zwp_text_input_v3_EV_leave:
            // A leave ends the state on the other side by itself.
            g_text_here = g_text_enabled = false;
            if (g_marked) c->text_unmark(c->user);
            g_marked = false;
            g_text_win = NULL;
            break;
        case zwp_text_input_v3_EV_preedit_string: keep(&g_preedit, a[0].s); g_pre_from = a[1].i; g_pre_to = a[2].i; break;
        case zwp_text_input_v3_EV_commit_string: keep(&g_commit, a[0].s); break;
        case zwp_text_input_v3_EV_done:
            if (g_commit) { c->text_insert(c->user, g_commit, (uint32_t)strlen(g_commit), (uint32_t)NO_RANGE, 0); g_marked = false; }
            if (g_preedit) {
                uint32_t all = (uint32_t)strlen(g_preedit), from = g_pre_from < 0 ? units(g_preedit, (int32_t)all) : units(g_preedit, g_pre_from);
                uint32_t to = g_pre_to < 0 ? from : units(g_preedit, g_pre_to);
                c->text_mark(c->user, g_preedit, all, from, to > from ? to - from : 0u, (uint32_t)NO_RANGE, 0);
                g_marked = true;
            } else if (g_marked) {
                c->text_mark(c->user, "", 0, 0, 0, (uint32_t)NO_RANGE, 0);
                g_marked = false;
            }
            keep(&g_preedit, NULL);
            keep(&g_commit, NULL);
            break;
    }
    return 0;
}

// ---- Clipboard ----

static int on_offer(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)m;
    if (op != wl_data_offer_EV_offer || target != g_new.proxy) return 0;
    for (int i = 0; i < MIME_COUNT; i++) if (!strcmp(a[0].s, MIMES[i])) g_new.mimes |= 1u << i;
    return 0;
}

static void drop_offer(offer *o) { zlx_drop(&o->proxy, wl_data_offer_destroy); o->mimes = 0; }

static int text_mime(uint32_t mimes) { int i = 0; while (i < TEXT_MIMES && !(mimes & 1u << i)) i++; return i < TEXT_MIMES ? i : -1; }

enum { READ_MS = 1000, READ_MAX = 256 << 20 };

// All that an application gives for `mime`. Waits for it: `READ_MS` after its last word it counts as gone. To be freed by the caller, NULL when nothing came.
static char *read_offer(const offer *o, int mime, size_t *len) {
    int ends[2];
    *len = 0;
    if (!o->proxy || mime < 0 || !(o->mimes & 1u << mime) || pipe2(ends, O_CLOEXEC)) return NULL;
    REQ(o->proxy, wl_data_offer_receive, MIMES[mime], ends[1]);
    WL(wl_display_flush)(zlx.display);
    close(ends[1]);
    char *out = NULL;
    size_t cap = 0;
    bool whole = false;
    struct pollfd p = { .fd = ends[0], .events = POLLIN };
    while (*len < READ_MAX) {
        if (cap - *len < 65536u) {
            size_t wide = cap ? cap * 2u : 131072u;
            char *more = realloc(out, wide);
            if (!more) break;
            out = more;
            cap = wide;
        }
        int ready = poll(&p, 1, READ_MS);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        ssize_t n = read(ends[0], out + *len, cap - *len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { whole = n == 0; break; }
        *len += (size_t)n;
    }
    close(ends[0]);
    if (whole && *len) return out;
    free(out);
    *len = 0;
    return NULL;
}

static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

// The files of a `text/uri-list` as the items of a drop: a u32 kind (1), a u32 length and the path of each. What is no file of this machine is left out.
char *zlx_input_files(const char *list, size_t len, size_t *out_len, uint32_t *count) {
    char *out = malloc(len * 2u + 16u);  // a line that counts has 8 letters at least, `file:///`, and an item has 8 bytes more than its path
    *out_len = 0;
    *count = 0;
    if (!out) return NULL;
    for (size_t at = 0; at < len;) {
        size_t end = at;
        while (end < len && list[end] != '\n' && list[end] != '\r') end++;
        const char *line = list + at;
        size_t n = end - at;
        at = end + 1u;
        if (n < 8u || memcmp(line, "file://", 7)) continue;
        const char *path = memchr(line + 7, '/', n - 7u);
        if (!path || (path != line + 7 && (path - line != 16 || memcmp(line + 7, "localhost", 9)))) continue;
        uint32_t head[2] = { 1u, 0u };
        char *to = out + *out_len + sizeof head;
        bool good = true;
        for (const char *c = path; good && c < line + n; c++) {
            char v = *c;
            if (v == '%') {
                int hi = c + 2 < line + n ? hex(c[1]) : -1, lo = hi < 0 ? -1 : hex(c[2]);
                v = lo < 0 ? 0 : (char)(hi * 16 + lo);
                c += 2;
            }
            good = v != 0;
            to[head[1]++] = v;
        }
        if (!good) continue;
        memcpy(out + *out_len, head, sizeof head);
        *out_len += sizeof head + head[1];
        ++*count;
    }
    return out;
}

static void drag_to(float x, float y) {
    g_drag_x = x;
    g_drag_y = y;
    const zlx_calls *c = g_drag_win->calls;
    bool takes = g_drag_kinds && c->drop_update(c->user, x, y, g_drag_kinds);
    enum { COPY = 1 };
    REQ(g_drag.proxy, wl_data_offer_accept, g_drag_serial, takes ? MIMES[g_drag_kinds & 1u ? MIME_FILES : MIME_PNG] : NULL);
    if (WL(wl_proxy_get_version)(g_drag.proxy) >= 3) REQ(g_drag.proxy, wl_data_offer_set_actions, takes ? COPY : 0, takes ? COPY : 0);
}

static void end_drag(bool dropped) {
    const zlx_calls *c = g_drag_win ? g_drag_win->calls : NULL;
    size_t len = 0, n = 0;
    uint32_t count = 0;
    char *items = NULL;
    if (dropped && c && g_drag_kinds) {
        char *body = read_offer(&g_drag, g_drag_kinds & 1u ? MIME_FILES : MIME_PNG, &len);
        if (body && g_drag_kinds & 1u) items = zlx_input_files(body, len, &n, &count);
        else if (body && (items = malloc(len + 8u))) {
            uint32_t head[2] = { 2u, (uint32_t)len };
            memcpy(items, head, sizeof head);
            memcpy(items + sizeof head, body, len);
            n = len + sizeof head;
            count = 1u;
        }
        free(body);
        if (WL(wl_proxy_get_version)(g_drag.proxy) >= 3) REQ(g_drag.proxy, wl_data_offer_finish);
    }
    if (c && count) c->drop_perform(c->user, g_drag_x, g_drag_y, g_drag_kinds, count, (const uint8_t *)items, (uint32_t)n);
    else if (c && g_drag_kinds) c->drop_leave(c->user);
    free(items);
    drop_offer(&g_drag);
    g_drag_win = NULL;
    g_drag_kinds = 0;
}

static int on_data_device(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    switch (op) {
        // An offer comes first, then what it is for: the clipboard or a drag.
        case wl_data_device_EV_data_offer:
            drop_offer(&g_new);
            g_new.proxy = a[0].o;
            zlx_listen(g_new.proxy, on_offer);
            break;
        case wl_data_device_EV_selection:
            drop_offer(&g_board);
            if (a[0].o && a[0].o == g_new.proxy) { g_board = g_new; g_new = (offer){ 0 }; }
            break;
        case wl_data_device_EV_enter: {
            if (!a[4].o || a[4].o != g_new.proxy) break;
            drop_offer(&g_drag);
            g_drag = g_new;
            g_new = (offer){ 0 };
            g_drag_serial = a[0].u;
            g_drag_win = zlx_win_of(a[1].o);
            bool inside = g_drag_win && a[1].o == g_drag_win->surface;
            g_drag_kinds = !inside ? 0u : g_drag.mimes & 1u << MIME_FILES ? 1u : g_drag.mimes & 1u << MIME_PNG ? 2u : 0u;
            if (g_drag_win) drag_to((float)a[2].f / 256.0f, (float)a[3].f / 256.0f);
            break;
        }
        case wl_data_device_EV_motion: if (g_drag.proxy && g_drag_win) drag_to((float)a[1].f / 256.0f, (float)a[2].f / 256.0f); break;
        case wl_data_device_EV_drop: if (g_drag.proxy) end_drag(true); break;
        case wl_data_device_EV_leave: if (g_drag.proxy) end_drag(false); break;
    }
    return 0;
}

typedef struct parcel { int fd; size_t len; char text[]; } parcel;

// On a thread of its own: who asked may read as slowly as it likes.
static void *hand_over(void *arg) {
    parcel *p = arg;
    for (size_t at = 0; at < p->len;) {
        ssize_t n = write(p->fd, p->text + at, p->len - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        at += (size_t)n;
    }
    close(p->fd);
    free(p);
    return NULL;
}

static void give(int fd) {
    parcel *p = malloc(sizeof *p + g_copied_len);
    if (!p) { close(fd); return; }
    *p = (parcel){ .fd = fd, .len = g_copied_len };
    memcpy(p->text, g_copied, g_copied_len);
    // Who asked may go away before all is written. The thread takes the mask of this one.
    sigset_t pipe_signal, old;
    sigemptyset(&pipe_signal);
    sigaddset(&pipe_signal, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_signal, &old);
    pthread_t t;
    if (pthread_create(&t, NULL, hand_over, p)) { close(fd); free(p); }
    else pthread_detach(t);
    pthread_sigmask(SIG_SETMASK, &old, NULL);
}

static int on_source(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)m;
    if (op == wl_data_source_EV_send) { if (target == g_source && g_copied) give(a[1].h); else close(a[1].h); }
    if (op == wl_data_source_EV_cancelled) {
        if (target == g_source) { g_source = NULL; free(g_copied); g_copied = NULL; }
        zlx_drop(&target, wl_data_source_destroy);
    }
    return 0;
}

int32_t zlx_input_copy(const char *text, size_t len) {
    char *mine = g_data_device ? malloc(len + 1u) : NULL;
    if (!mine) return ZH_UNAVAILABLE;
    memcpy(mine, text, len);
    zlx_drop(&g_source, wl_data_source_destroy);
    free(g_copied);
    g_copied = mine;
    g_copied_len = len;
    g_source = NEW(zlx.data_devices, wl_data_device_manager_create_data_source, wl_data_source, NULL);
    zlx_listen(g_source, on_source);
    for (int i = 0; i < TEXT_MIMES; i++) REQ(g_source, wl_data_source_offer, MIMES[i]);
    REQ(g_data_device, wl_data_device_set_selection, g_source, zlx.serial);
    return ZH_OK;
}

// What is on the clipboard, `kind` 0 text, 1 the files as items of a drop, 2 a PNG. NULL when there is no such thing. To be freed.
char *zlx_input_board(int kind, size_t *len) {
    *len = 0;
    if (g_source && g_copied) {
        char *mine = kind == 0 ? malloc(g_copied_len + 1u) : NULL;
        if (mine) { memcpy(mine, g_copied, g_copied_len); *len = g_copied_len; }
        return mine;
    }
    char *body = read_offer(&g_board, kind == 0 ? text_mime(g_board.mimes) : kind == 1 ? MIME_FILES : MIME_PNG, len);
    if (kind != 1 || !body) return body;
    uint32_t count;
    char *files = zlx_input_files(body, *len, len, &count);
    free(body);
    if (count) return files;
    free(files);
    *len = 0;
    return NULL;
}

bool zlx_input_has_board(void) { return g_data_device != NULL; }

int32_t zlx_input_paste(uint64_t id) {
    if (!g_data_device) return ZH_UNAVAILABLE;
    if (g_source && g_copied) { host_answer_text(id, g_copied, g_copied_len); return ZH_OK; }
    int mime = text_mime(g_board.mimes), slot = 0, ends[2];
    while (slot < MAX_PASTES && g_pastes[slot].fd >= 0) slot++;
    if (!g_board.proxy || mime < 0 || slot == MAX_PASTES || pipe2(ends, O_CLOEXEC)) { host_answer_text(id, "", 0); return ZH_OK; }
    REQ(g_board.proxy, wl_data_offer_receive, MIMES[mime], ends[1]);
    WL(wl_display_flush)(zlx.display);
    close(ends[1]);
    fcntl(ends[0], F_SETFL, O_NONBLOCK);
    g_pastes[slot].fd = ends[0];
    g_pastes[slot].id = id;
    g_pastes[slot].until = zlx_now() + PASTE_MS * 1000000ull;
    return ZH_OK;
}

static void end_paste(int i) {
    close(g_pastes[i].fd);
    host_answer_text(g_pastes[i].id, g_pastes[i].text, g_pastes[i].len);
    free(g_pastes[i].text);
    memset(&g_pastes[i], 0, sizeof g_pastes[i]);
    g_pastes[i].fd = -1;
}

int zlx_input_fds(int *fds, int cap) {
    int n = 0;
    for (int i = 0; i < MAX_PASTES && n < cap; i++) if (g_pastes[i].fd >= 0) fds[n++] = g_pastes[i].fd;
    return n;
}

void zlx_input_readable(int fd) {
    for (int i = 0; i < MAX_PASTES; i++) {
        if (g_pastes[i].fd != fd || fd < 0) continue;
        for (;;) {
            if (g_pastes[i].cap - g_pastes[i].len < 65536u) {
                size_t cap = g_pastes[i].cap ? g_pastes[i].cap * 2u : 131072u;
                char *more = realloc(g_pastes[i].text, cap);
                if (!more) { end_paste(i); return; }
                g_pastes[i].text = more;
                g_pastes[i].cap = cap;
            }
            ssize_t n = read(fd, g_pastes[i].text + g_pastes[i].len, g_pastes[i].cap - g_pastes[i].len);
            if (n > 0) { g_pastes[i].len += (size_t)n; g_pastes[i].until = zlx_now() + PASTE_MS * 1000000ull; continue; }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && errno == EAGAIN) return;
            end_paste(i);
            return;
        }
    }
}

// ---- All of it ----

uint32_t zlx_input_timers(uint64_t now) {
    uint32_t next = repeat(now), g = glide(now);
    if (g < next) next = g;
    for (int i = 0; i < MAX_PASTES; i++) {
        if (g_pastes[i].fd < 0) continue;
        if (now >= g_pastes[i].until) { end_paste(i); continue; }
        uint32_t left = (uint32_t)((g_pastes[i].until - now) / 1000000ull) + 1u;
        if (left < next) next = left;
    }
    return next;
}

static void load_keys(void) {
    if (g_has_xkb) return;
#define ROW(ret, name, args) { #name, (void **)&xkb.name },
    static const zlx_symbol rows[] = { XKB(ROW) };
#undef ROW
    if (!zlx_load("libxkbcommon.so.0", rows, sizeof rows / sizeof rows[0])) return;
    g_context = xkb.xkb_context_new(0);
    g_has_xkb = g_context != NULL;
    if (!g_has_xkb) return;
    const char *locale = getenv("LC_ALL");
    if (!locale || !*locale) locale = getenv("LC_CTYPE");
    if (!locale || !*locale) locale = getenv("LANG");
    g_compose_table = xkb.xkb_compose_table_new_from_locale(g_context, locale && *locale ? locale : "C", 0);
    g_compose = g_compose_table ? xkb.xkb_compose_state_new(g_compose_table, 0) : NULL;
}

void zlx_input_seat(uint32_t has) {
    bool old = WL(wl_proxy_get_version)(zlx.seat) < 3;
    if ((has & 1u) && !g_pointer) {
        zlx_listen(g_pointer = NEW(zlx.seat, wl_seat_get_pointer, wl_pointer, NULL), on_pointer);
        if (zlx.cursor_shapes) g_shape_device = NEW(zlx.cursor_shapes, wp_cursor_shape_manager_v1_get_pointer, wp_cursor_shape_device_v1, NULL, g_pointer);
    } else if (!(has & 1u) && g_pointer) {
        zlx_drop(&g_shape_device, wp_cursor_shape_device_v1_destroy);
        zlx_drop(&g_pointer, old ? -1 : wl_pointer_release);
        zlx.pointer_on = NULL;
        zlx.pointer_win = NULL;
    }
    if ((has & 2u) && !g_keyboard) {
        load_keys();
        zlx_listen(g_keyboard = NEW(zlx.seat, wl_seat_get_keyboard, wl_keyboard, NULL), on_keyboard);
    } else if (!(has & 2u) && g_keyboard) { zlx_drop(&g_keyboard, old ? -1 : wl_keyboard_release); g_held = g_mods = 0; zlx.keys = NULL; }
    if ((has & 4u) && !g_touch) zlx_listen(g_touch = NEW(zlx.seat, wl_seat_get_touch, wl_touch, NULL), on_touch);
    else if (!(has & 4u) && g_touch) zlx_drop(&g_touch, old ? -1 : wl_touch_release);
}

void zlx_input_ready(void) {
    if (!zlx.seat) return;
    if (zlx.texts) zlx_listen(g_text = NEW(zlx.texts, zwp_text_input_manager_v3_get_text_input, zwp_text_input_v3, NULL, zlx.seat), on_text);
    if (zlx.data_devices) zlx_listen(g_data_device = NEW(zlx.data_devices, wl_data_device_manager_get_data_device, wl_data_device, NULL, zlx.seat), on_data_device);
}

void zlx_input_gone(const zlx_win *w) {
    if (zlx.pointer_win == w) { zlx.pointer_win = NULL; zlx.pointer_on = NULL; g_hit = ZLX_HIT_NONE; g_pressed = 0; }
    if (zlx.keys == w) { zlx.keys = NULL; g_held = 0; }
    if (g_rolled == w) { g_rolled = NULL; g_glide_at = 0; g_scrolling = false; }
    if (g_press_win == w) g_press_win = NULL;
    if (g_text_win == w) { g_text_win = NULL; g_text_here = g_text_enabled = g_marked = false; }
    if (g_drag_win == w) { g_drag_win = NULL; g_drag_kinds = 0; }
}

// An event that a test makes up, on the way a real one takes behind the compositor.
int32_t zlx_input_synth(zlx_win *w, const zlx_synth *s) {
    if (s->kind < DOWN || s->kind > KEY_UP) return ZH_UNAVAILABLE;
    in_event e = { .kind = s->kind, .button = s->button, .x = s->x, .y = s->y, .modifiers = s->modifiers, .timestamp_ns = zlx_now(), .provenance = SCRIPTED };
    if (s->kind <= EXIT) {
        g_x = s->x;
        g_y = s->y;
        if (s->kind == DOWN) e.click_count = s->repeat ? s->repeat : 1u;
        w->calls->on_input(w->calls->user, &e);
        return ZH_OK;
    }
    e.x = g_x;
    e.y = g_y;
    e.repeat = s->repeat;
    e.keycode = s->keycode == NO_KEY ? 0u : s->keycode;
    if (s->keycode == NO_KEY) e.flags = FLAG_NO_KEY;
    memcpy(e.chars, s->chars, strnlen(s->chars, sizeof e.chars - 1u));
    memcpy(e.plain, e.chars, sizeof e.plain);
    const key_platform types = { .ime = s->modifiers & ZH_MOD_ALT ? NULL : dormant };
    w->calls->key_route(w->calls->user, s->kind == KEY_DOWN ? 1u : 2u, &e, &types, w->calls);
    return ZH_OK;
}

void zlx_input_close(void) {
    for (int i = 0; i < MAX_PASTES; i++) if (g_pastes[i].fd >= 0) end_paste(i);
    if (g_theme) themes.wl_cursor_theme_destroy(g_theme);
    if (zlx.display) {
        void **proxies[] = { &g_shape_device, &g_pointer, &g_keyboard, &g_touch, &g_cursor_surface, &g_text, &g_source, &g_new.proxy, &g_board.proxy, &g_drag.proxy, &g_data_device };
        for (size_t i = 0; i < sizeof proxies / sizeof proxies[0]; i++) zlx_drop(proxies[i], -1);
    }
    if (g_compose) xkb.xkb_compose_state_unref(g_compose);
    if (g_compose_table) xkb.xkb_compose_table_unref(g_compose_table);
    if (g_state) xkb.xkb_state_unref(g_state);
    if (g_keymap) xkb.xkb_keymap_unref(g_keymap);
    if (g_context) xkb.xkb_context_unref(g_context);
    g_theme = g_compose = g_compose_table = g_state = g_keymap = g_context = NULL;
    keep(&g_preedit, NULL);
    keep(&g_commit, NULL);
    free(g_copied);
    g_copied = NULL;
    g_has_xkb = g_text_here = g_text_enabled = g_marked = g_scrolling = false;
    g_held = g_mods = g_pressed = g_drag_kinds = 0;
    g_new = g_board = g_drag = (offer){ 0 };
    g_drag_win = g_rolled = g_press_win = g_text_win = NULL;
    g_glide_at = 0;
}
#endif
