// The host contract (pkg/host/c/zh.h) over the Win32 windows and loop of pkg/platform_windows and the event queues of ui_host_shim.c.
//
// While a person moves a window, drags its edge or has its menu open, Windows runs a loop of its own inside of the dispatch of one message, and the app
// would stand still. So the messages are taken on a fiber: when a frame, a new size or a wake comes in the middle of such a loop, the app gets its turn
// at once, and goes back into that loop when it waits again. The question whether the session may end is one message too, and the app answers it
// in the same way.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include "host_json.h"
#include "ui_host_shim.h"
#include "zh.h"

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int32_t zwb_win_open_plain(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t capture, uint32_t titlebar_flags, const void *host, uint64_t *out_id, void **out_hwnd);
extern void zwb_win_show(uint64_t id);
extern void zwb_win_set_boot_dib(uint64_t id, const uint8_t *bgra, uint32_t w_px, uint32_t h_px);
extern void zwb_win_set_title(uint64_t id, const uint8_t *title, size_t title_len);
extern uint64_t zwb_win_drag_event(uint64_t id);
extern void zwb_win_chrome_state(uint64_t id, void *out_chrome);
extern int32_t zwb_panel_open(uint64_t win, uint32_t kind, uint32_t flags, const uint8_t *packed, size_t len, uint32_t type_count, uint64_t *token);
extern int32_t zwb_panel_poll(uint64_t token, uint8_t *out, size_t cap, int32_t *status, uint32_t *count, uint64_t *need);
extern void zwb_panels_cancel_all(void);
extern uint64_t zwb_win_native_window(uint64_t id);
extern int32_t zwb_os_file_reveal(const uint8_t *path, size_t len);
extern void zwb_win_destroy(uint64_t id);
extern int32_t zwb_win_focus(uint64_t id);
extern uint32_t zwb_win_rooms(float *rows, uint32_t cap);
extern uint32_t zwb_win_stand(uint64_t id, float place[4]);
extern void zwb_win_set_place(uint64_t id, const float place[4]);
extern void zwb_win_size(uint64_t id, uint32_t *w_px, uint32_t *h_px, float *scale);
extern void zwb_win_set_paused(uint64_t id, int32_t paused);
extern void zwb_win_set_cursor(uint64_t id, int32_t kind);
extern void zwb_win_set_caret(uint64_t id, float x, float y, float w, float h);
extern void zwb_win_ax_changed(uint64_t id, int32_t layout, uint32_t focus_index, uint32_t focus_gen);
extern int32_t zwb_loop_pump_begin(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake, uint64_t on_trigger, uint32_t signals, uint32_t deadline_ms);
extern int32_t zwb_loop_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke);
extern int32_t zwb_loop_pump_end(uint32_t *signals, uint32_t *runs, uint32_t *off_main, uint32_t *teardown_failed);
extern int32_t zwb_loop_wake(void);
extern int32_t zwb_loop_after(uint32_t ms);
extern void zwb_loop_after_cancel(void);
extern int32_t zwb_loop_watch_handle(uint32_t slot, uint64_t handle_val);
extern int32_t zwb_loop_watch_proc(uint32_t slot, uint32_t pid);
extern int32_t zwb_loop_watch_cancel_begin(uint32_t slot);
extern uint64_t zwb_loop_watch_ready_mask(void);
extern int32_t zwb_loop_watch_take(uint32_t slot);
extern void zwb_loop_on_session(int32_t (*on_session)(void *hwnd, uint32_t what));
enum { ZWB_SESSION_ASKS = 1, ZWB_SESSION_ENDS = 2, ZWB_SESSION_STAYS = 3 };
extern int32_t zwb_guard_start(uint32_t threshold_ms, uint32_t say);
extern int32_t zwb_guard_stop(void);
extern void zwb_guard_beat(void);
extern void zwb_guard_rest(void);
extern int32_t zwb_appearance_read(void *out);
extern int32_t zwb_url_open(const uint8_t *url, size_t len, uint64_t token);
extern int32_t zwb_pb_open(uint32_t kind, const uint8_t *name, size_t name_len, uint64_t *out_pb);
extern void zwb_pb_close(uint64_t pb);
extern int32_t zwb_pb_write_text(uint64_t pb, const uint8_t *text, size_t len, int64_t expect_change, int64_t *out_change);
extern uint64_t zwb_pb_read_text(uint64_t pb, uint8_t *out, size_t cap, int64_t *out_change, int32_t *out_status);

// The slots of `zw_host` that ui_host_shim.c fills in. Four of them go through here.
enum { HOST_SLOTS = 60 };
typedef union window_calls {
    void *slots[HOST_SLOTS];
    struct {
        void *user;
        void (*on_frame)(void *user);
        void (*on_resize)(void *user, uint32_t w_px, uint32_t h_px, float scale, int live);
        void (*on_close)(void *user);
        void *on_visibility, *on_input, *on_wheel;
        void (*on_state)(void *user);
    } f;
} window_calls;

// A turn of the loop longer than this is told of on stderr.
enum { STALL_SAID_MS = 250 };

typedef struct host_window {
    uint64_t queue, id;
    HWND hwnd;                    // NULL: no window has this number
    int cursor;
    bool frames, minimized, titlebar;
} host_window;

typedef struct win_chrome_state {
    float x, y, w, h, titlebar;
    uint32_t flags;
} win_chrome_state;

typedef struct win_panel_wait {
    uint64_t ask_id, token;
    bool is_dir;
} win_panel_wait;

static win_panel_wait g_panel_waits[8];

static host_window g_wins[ZH_WINDOWS + 1];  // by number, from ZH_FIRST
static uint32_t g_open, g_heard;  // how many there are, and whose event was polled last
static window_calls g_theirs;
static void *g_app, *g_pump;      // fibers
static bool g_was_fiber, g_guarded;
static bool g_inside;             // the pump waits in the middle of a message
static bool g_leaving;            // the pump has to get out of that message, the app takes no turn
static HWND g_asks;               // the window that is asked whether the session may end
static bool g_stays;              // the answer: it may not
static bool g_signaled, g_stopped;
static uint32_t g_timeout;
static int32_t g_step;
static bool g_look, g_active, g_hidden;
static uint8_t *g_boot_buf;
static size_t g_boot_cap;
static bool g_boot_retired;

static host_window *window_of(void *queue) {
    for (uint32_t win = ZH_FIRST; win <= ZH_WINDOWS; win++) if (g_wins[win].hwnd && g_wins[win].queue == (uint64_t)(uintptr_t)queue) return &g_wins[win];
    return NULL;
}

static float text_scale(void) {
    DWORD percent = 100, size = sizeof percent;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", RRF_RT_REG_DWORD, NULL, &percent, &size)) return 1.0f;
    return percent >= 100 && percent <= 225 ? (float)percent / 100.0f : 1.0f;
}

// What the settings of the person say, for every window.
static zh_screen_info look_now(void) {
    zh_screen_info s = { .text_scale = text_scale() };
    enum { DARK, CONTRAST, OPAQUE_GLASS, STILL, WORDS = 28 };
    uint32_t look[WORDS] = { 0 };
    if (zwb_appearance_read(look)) return s;
    if (look[DARK]) s.flags |= ZH_SCREEN_DARK;
    if (look[CONTRAST]) s.flags |= ZH_SCREEN_CONTRAST;
    if (look[STILL]) s.flags |= ZH_SCREEN_REDUCED_MOTION;
    return s;
}

static void put_screen(uint32_t win, zh_screen_info s) {
    const host_window *w = &g_wins[win];
    // Behind the taskbar a window has no size, and the app keeps the one it had.
    if (!w->hwnd || IsIconic(w->hwnd)) return;
    zwb_win_size(w->id, &s.w_px, &s.h_px, &s.scale);
    if (w->titlebar) {
        win_chrome_state ch = { 0 };
        zwb_win_chrome_state(w->id, &ch);
        if ((ch.flags & 1u) != 0u && ch.w > 0.0f) {
            float sc = s.scale > 0.0f ? s.scale : 1.0f;
            float win_w = (float)s.w_px / sc;
            s.caption[1] = (win_w > ch.x && ch.x > 0.0f) ? (win_w - ch.x) : ch.w;
        }
        if (ch.titlebar > 0.0f) s.caption[2] = ch.titlebar;
    }
    if (zui_macos_host_ax_queried(w->queue)) s.flags |= ZH_SCREEN_AX_ON;
    zh_put_screen(win, &s);
}

static void life(uint32_t what) { zh_push(0, ZH_EV_LIFE, &what, 1, NULL, 0, 0, NULL, 0); }
static void ask_to_quit(void) { zh_push(0, ZH_EV_QUIT, (uint32_t[]){ ZH_QUIT_SYSTEM }, 1, NULL, 0, 0, NULL, 0); }

// Something about a window, the display or the settings has changed.
static void look_around(void) {
    g_look = false;
    zh_screen_info look = look_now();
    HWND front = GetForegroundWindow();
    bool active = false, hidden = true;
    for (uint32_t win = ZH_FIRST; win <= ZH_WINDOWS; win++) {
        host_window *w = &g_wins[win];
        if (!w->hwnd) continue;
        put_screen(win, look);
        bool minimized = IsIconic(w->hwnd) != 0;
        if (minimized != w->minimized) { w->minimized = minimized; zwb_win_set_paused(w->id, !w->frames || minimized); }
        if (w->hwnd == front) active = true;
        if (!minimized) hidden = false;
    }
    // The app is hidden when all of its windows are, and active while one of them is.
    if (hidden != g_hidden) { g_hidden = hidden; life(hidden ? ZH_LIFE_BACKGROUND : ZH_LIFE_FOREGROUND); }
    if (active != g_active) { g_active = active; life(active ? ZH_LIFE_ACTIVE : ZH_LIFE_INACTIVE); }
}

// ---- The two fibers ----

static bool system_loops(void) {
    GUITHREADINFO at = { .cbSize = sizeof at };
    return GetGUIThreadInfo(GetCurrentThreadId(), &at) && (at.flags & (GUI_INMOVESIZE | GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
}

// The app does what there is to do, until it waits again.
static void turn(void) {
    g_inside = true;
    zwb_guard_beat();
    SwitchToFiber(g_app);
    g_inside = false;
    zwb_guard_rest();
}

static void turn_of_app(void) { if (g_pump && !g_leaving && GetCurrentFiber() == g_pump && system_loops()) turn(); }

static void CALLBACK pump(void *arg) {
    (void)arg;
    for (;;) {
        uint32_t events, woke;
        g_step = zwb_loop_pump_step(g_timeout, &events, &woke);
        SwitchToFiber(g_app);
    }
}

static void on_frame(void *user) { if (window_of(user)) { g_theirs.f.on_frame(user); turn_of_app(); } }
static void on_state(void *user) { if (window_of(user)) { g_look = true; g_theirs.f.on_state(user); } }
static void on_close(void *user) { if (window_of(user)) { g_theirs.f.on_close(user); turn_of_app(); } }

static void on_resize(void *user, uint32_t w_px, uint32_t h_px, float scale, int live) {
    const host_window *w = window_of(user);
    if (!w || IsIconic(w->hwnd)) return;
    g_theirs.f.on_resize(user, w_px, h_px, scale, live);
    turn_of_app();
}

static void on_wake(uint64_t user) { (void)user; g_look = true; turn_of_app(); }

// The first signal of the console asks the app, the second ends it.
static int32_t on_trigger(uint64_t user, uint32_t reason, uint32_t arg) {
    (void)user; (void)arg;
    enum { STOP = 1, SIGNAL = 2 };
    if (reason == SIGNAL && !g_signaled) { g_signaled = true; ask_to_quit(); return 0; }
    if (reason == STOP || reason == SIGNAL) g_stopped = true;
    return g_stopped;
}

// Windows wants the answer as the result of the message, and shows the person who holds it up when that takes more than five seconds. The app has said no
// when it calls `zh_stay`, yes when it closes its last window, and needs time when it only waits again.
static int32_t on_session(void *hwnd, uint32_t what) {
    if (what == ZWB_SESSION_STAYS) { ShutdownBlockReasonDestroy(hwnd); return 0; }
    if (!g_pump || g_leaving || GetCurrentFiber() != g_pump) return what == ZWB_SESSION_ASKS;
    if (what == ZWB_SESSION_ENDS) {
        // Nobody waited for the answer. The process may be gone as soon as this returns.
        g_stopped = true;
        turn();
        return 0;
    }
    if (g_asks) return 0;
    g_asks = hwnd;
    g_stays = false;
    ShutdownBlockReasonCreate(hwnd, L"There is something to save first.");
    ask_to_quit();
    turn();
    while (!g_leaving && !g_stays && !g_stopped) {
        uint32_t events, woke;
        g_step = zwb_loop_pump_step(g_timeout, &events, &woke);
        // The last window may have gone in the middle of that.
        if (!g_leaving) turn();
    }
    g_asks = NULL;
    return !g_stays;
}

// ---- The contract ----

static bool begin(void) {
    if (zwb_loop_pump_begin(0, 0, 0, (uint64_t)(uintptr_t)on_wake, (uint64_t)(uintptr_t)on_trigger, 1, 0)) return false;
    zwb_loop_on_session(on_session);
    g_was_fiber = IsThreadAFiber() != 0;
    g_app = g_was_fiber ? GetCurrentFiber() : ConvertThreadToFiberEx(NULL, FIBER_FLAG_FLOAT_SWITCH);
    // Without fibers everything works but the live size, and a logout is not held.
    g_pump = g_app ? CreateFiberEx(64u << 10, 1u << 20, FIBER_FLAG_FLOAT_SWITCH, pump, NULL) : NULL;
    g_inside = g_leaving = g_active = g_hidden = g_signaled = g_stopped = false;
    g_guarded = false;
    return true;
}

static void end(void) {
    zwb_loop_on_session(NULL);
    if (g_guarded) { zwb_guard_stop(); g_guarded = false; }
    uint32_t a, b, c, d;
    zwb_loop_pump_end(&a, &b, &c, &d);
    if (g_pump) DeleteFiber(g_pump);
    if (g_app && !g_was_fiber) ConvertFiberToThread();
    g_app = g_pump = NULL;
}

static void let_go(host_window *w) {
    if (w->id) zwb_win_destroy(w->id);
    zui_macos_host_destroy(w->queue);
    *w = (host_window){ 0 };
}

static int32_t win_open(uint32_t win, const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device) {
    (void)gpu_device;
    if (flags & ZH_OPEN_PANEL) return ZH_UNAVAILABLE;
    const bool titlebar = (flags & ZH_OPEN_TITLEBAR) != 0u;
    host_window *at = &g_wins[win];
    at->queue = zui_macos_host_create();
    if (!at->queue) return ZH_UNAVAILABLE;
    zui_macos_host_take_drops(at->queue, 3u);
    memcpy(&g_theirs, (const void *)(uintptr_t)zui_macos_host_ptr(at->queue), sizeof g_theirs);
    window_calls ours = g_theirs;
    ours.f.on_frame = on_frame;
    ours.f.on_resize = on_resize;
    ours.f.on_close = on_close;
    ours.f.on_state = on_state;
    void *hwnd = NULL;
    const uint32_t tb_flags = titlebar ? (1u | (flags & (0xFFu << ZH_OPEN_TITLEBAR_HEIGHT_SHIFT))) : 0u;
    int32_t rc = zwb_win_open_plain(title, w, h, bg_rgb, flags & ZH_OPEN_CAPTURE, tb_flags, &ours, &at->id, &hwnd);
    if (rc) { at->id = 0; let_go(at); return rc; }
    if (!g_open && !begin()) { let_go(at); return ZH_UNAVAILABLE; }
    g_open++;
    at->hwnd = hwnd;
    at->cursor = -1;
    at->titlebar = titlebar;
    if (win == ZH_FIRST) g_boot_retired = false;
    g_look = true;
    put_screen(win, look_now());
    zh_put_surface(win, hwnd, ZH_SURFACE_WIN32);
    return ZH_OK;
}

static void win_show(uint32_t win) { zwb_win_show(g_wins[win].id); }
static void win_front(uint32_t win) { zwb_win_focus(g_wins[win].id); }
static void win_title(uint32_t win, const char *title) { zwb_win_set_title(g_wins[win].id, (const uint8_t *)title, strlen(title)); }
static uint32_t win_stand(uint32_t win, float place[4]) { return zwb_win_stand(g_wins[win].id, place); }
static uint64_t win_native(uint32_t win) { return g_wins[win].id; }
static void win_stay(void) { g_stays = true; }

static void win_place(uint32_t win, const float place[4]) {
    zwb_win_set_place(g_wins[win].id, place);
    put_screen(win, look_now());
}

static bool boot_eq_ci(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

static int32_t win_cpu_boot_enabled(void) {
    char env[32];
    DWORD n = GetEnvironmentVariableA("ZROWUI_CPU_BOOT", env, (DWORD)sizeof(env));
    if (n > 0u && n < (DWORD)sizeof(env)) {
        char *p = env;
        char *e = env + n;
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
        *e = '\0';
        if (boot_eq_ci(p, "0") || boot_eq_ci(p, "off") ||
            boot_eq_ci(p, "false") || boot_eq_ci(p, "no")) {
            return 0;
        }
    }
    return (g_wins[ZH_FIRST].hwnd != NULL && !g_boot_retired) ? 1 : 0;
}

static int32_t win_cpu_boot_present(uint32_t w, uint32_t h, const float *clear_4, size_t clear_len,
                                    uint64_t instances_ptr, uint32_t instance_count,
                                    const uint32_t *batches_7, size_t batches_len,
                                    const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                                    const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h) {
    const host_window *win = &g_wins[ZH_FIRST];
    if (!win->hwnd || g_boot_retired) return 0;
    if (w == 0u || h == 0u || !clear_4 || clear_len < 4u || (batches_len % 7u) != 0u) return 0;
    if (instance_count > 0u && instances_ptr == 0u) return 0;
    if (batches_len / 7u > (size_t)UINT32_MAX) return 0;
    if ((uint64_t)w > (uint64_t)INT32_MAX / 4u || (uint64_t)w * (uint64_t)h > (uint64_t)INT32_MAX / 4u) return 0;
    const void *insts = (const void *)(uintptr_t)instances_ptr;
    uint32_t batch_count = (uint32_t)(batches_len / 7u);
    if (!zh_cpu_boot_can_raster(insts, instance_count, batches_7, batch_count)) return 0;
    size_t need = (size_t)w * (size_t)h * 4u;
    if (need > g_boot_cap) {
        zwb_win_set_boot_dib(win->id, NULL, 0u, 0u);
        uint8_t *nb = (uint8_t *)realloc(g_boot_buf, need);
        if (!nb) return 0;
        g_boot_buf = nb;
        g_boot_cap = need;
    }
    if (!zh_cpu_boot_raster(g_boot_buf, w * 4u, w, h, 0 /* BGRA8 */,
                            clear_4[0], clear_4[1], clear_4[2], clear_4[3],
                            insts, instance_count, batches_7, batch_count,
                            mask_px, mask_len, mask_w, mask_h,
                            color_px, color_len, color_w, color_h)) {
        return 0;
    }
    zwb_win_set_boot_dib(win->id, g_boot_buf, w, h);
    return 1;
}

static void win_cpu_boot_retire(void) {
    g_boot_retired = true;
    if (g_wins[ZH_FIRST].id) {
        zwb_win_set_boot_dib(g_wins[ZH_FIRST].id, NULL, 0u, 0u);
    }
    free(g_boot_buf);
    g_boot_buf = NULL;
    g_boot_cap = 0u;
}

static void win_cpu_boot_resume(void) {
    if (g_wins[ZH_FIRST].hwnd) g_boot_retired = false;
}

static void win_close(uint32_t win) {
    host_window *w = &g_wins[win];
    if (!w->hwnd) return;
    if (win == ZH_FIRST) win_cpu_boot_retire();
    bool last = g_open == 1u;
    if (g_inside) {
        GUITHREADINFO at = { .cbSize = sizeof at };
        GetGUIThreadInfo(GetCurrentThreadId(), &at);
        HWND busy = at.hwndMoveSize ? at.hwndMoveSize : at.hwndMenuOwner;
        // The loop of the system has to end before its window or its fiber can. That of another window goes on.
        if (last || (busy == w->hwnd && !g_asks)) {
            if (busy) PostMessageW(busy, WM_CANCELMODE, 0, 0);
            g_leaving = true;
            SwitchToFiber(g_pump);
            g_leaving = g_inside = false;
        }
    }
    if (last) end();
    let_go(w);
    g_open--;
    if (g_heard == win) g_heard = 0;
    g_look = true;
}

static void poll_panels(void);

static int32_t win_wait(uint32_t timeout_ms) {
    if (!g_open || g_stopped) return ZH_STOPPED;
    poll_panels();
    if (!g_guarded) g_guarded = zwb_guard_start(STALL_SAID_MS, 1) == 0;
    if (g_look) { look_around(); timeout_ms = 0; }
    g_step = 0;
    if (g_pump) {
        // The loop of the system does not know of the time the app wants to sleep.
        bool timed = g_inside;
        if (timed) { if (timeout_ms) zwb_loop_after(timeout_ms); else zwb_loop_wake(); }
        g_timeout = timeout_ms;
        SwitchToFiber(g_pump);
        if (timed) zwb_loop_after_cancel();
    } else {
        uint32_t events, woke;
        g_step = zwb_loop_pump_step(timeout_ms, &events, &woke);
    }
    if (g_look) look_around();
    poll_panels();
    return g_step || g_stopped ? ZH_STOPPED : ZH_OK;
}

static int32_t win_poll(uint32_t *win, uint32_t *u, float *f, uint64_t *ts_ns, uint8_t *chars, uint32_t *chars_len) {
    uint32_t first = 0;
    uint64_t place = 0, at = 0;
    for (uint32_t i = ZH_FIRST; i <= ZH_WINDOWS; i++) if (zui_macos_host_waits(g_wins[i].queue, &at) && (!first || at < place)) { place = at; first = i; }
    if (!first) return ZH_EV_NONE;
    *win = g_heard = first;
    int32_t kind = zui_macos_host_poll(g_wins[first].queue, u, 8, f, 4, ts_ns, chars, 16, chars_len);
    if (kind == ZUI_EV_RESIZE) put_screen(first, look_now());
    return kind == ZUI_EV_RESIZE || kind == ZUI_EV_STATE ? ZH_EV_WAKE : kind;
}

static int32_t win_text(uint8_t *out, size_t cap, uint32_t *len) { return g_heard ? zui_macos_host_event_text(g_wins[g_heard].queue, out, cap, len) : -1; }

static void win_frames(uint32_t win, int on) {
    host_window *w = &g_wins[win];
    w->frames = on != 0;
    zwb_win_set_paused(w->id, !on || w->minimized);
}

static void win_cursor(uint32_t win, int kind) {
    if (kind == g_wins[win].cursor) return;
    g_wins[win].cursor = kind;
    zwb_win_set_cursor(g_wins[win].id, kind);
}

static void win_editor(uint32_t win, const zh_editor *e) {
    const host_window *w = &g_wins[win];
    if (!w->hwnd || !e) return;
    zui_macos_host_set_text_active(w->queue, e->active ? 1 : 0);
    if (e->active) zwb_win_set_caret(w->id, e->caret[0], e->caret[1], e->caret[2], e->caret[3]);
    else zwb_win_set_caret(w->id, 0.0f, 0.0f, 0.0f, 0.0f);
}

static void win_ax(uint32_t win, const uint8_t *packed, size_t len, const uint32_t *dropped, size_t dropped_count, int layout_changed, uint32_t focus_index, uint32_t focus_generation) {
    const host_window *w = &g_wins[win];
    if (!w->hwnd) return;
    zui_macos_host_set_ax_tree(w->queue, packed, len, dropped, dropped_count);
    zwb_win_ax_changed(w->id, layout_changed, focus_index, focus_generation);
}

static void win_wake(void) { zwb_loop_wake(); }

// ---- What an app asks for ----

// Lines end with CR LF on the clipboard of Windows and with LF in an app.
static int32_t copy(uint64_t pb, const char *text, size_t len) {
    char *out = malloc(len * 2u + 1u);
    if (!out) return -1;
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        if (text[i] == '\n' && (!i || text[i - 1u] != '\r')) out[n++] = '\r';
        out[n++] = text[i];
    }
    int32_t rc = zwb_pb_write_text(pb, (const uint8_t *)out, n, -1, NULL);
    free(out);
    return rc;
}

static void paste(uint64_t pb, uint64_t id) {
    size_t cap = 64u << 10, n = 0;
    char *text = NULL;
    for (;;) {
        char *more = realloc(text, cap);
        if (!more) { free(text); text = NULL; n = 0; break; }
        text = more;
        int32_t status = 0;
        n = (size_t)zwb_pb_read_text(pb, (uint8_t *)text, cap, NULL, &status);
        if (status) n = 0;
        if (n < cap) break;
        cap *= 4u;
    }
    size_t kept = 0;
    for (size_t i = 0; i < n; i++) if (text[i] != '\r' || i + 1u == n || text[i + 1u] != '\n') text[kept++] = text[i];
    host_answer_text(id, text ? text : "", kept);
    free(text);
}

static uint32_t win_window_drag(uint32_t win) {
    const host_window *w = &g_wins[win];
    return w->id ? (uint32_t)zwb_win_drag_event(w->id) : 0u;
}

static size_t pack_str(uint8_t *dst, const char *s, size_t n) {
    uint32_t u = (uint32_t)n;
    memcpy(dst, &u, 4);
    if (n) memcpy(dst + 4, s, n);
    return 4u + n;
}

static int32_t start_panel(
    uint64_t ask_id,
    uint32_t kind,
    uint32_t flags,
    uint64_t window_id,
    const char *prompt,
    size_t prompt_len,
    const char *message,
    size_t message_len,
    const char *name,
    size_t name_len,
    const char *folder,
    size_t folder_len,
    bool is_dir
) {
    int slot = -1;
    for (int i = 0; i < 8; i++) if (!g_panel_waits[i].token) { slot = i; break; }
    if (slot < 0) return ZH_UNAVAILABLE;
    uint64_t owner = 0u;
    if (window_id) {
        owner = zwb_win_native_window(window_id);
        if (!owner) return ZH_UNAVAILABLE;
    } else {
        owner = g_wins[ZH_FIRST].hwnd ? (uint64_t)(uintptr_t)g_wins[ZH_FIRST].hwnd : 0u;
    }
    if (message_len > SIZE_MAX - 20u || prompt_len > SIZE_MAX - 20u - message_len
        || name_len > SIZE_MAX - 20u - message_len - prompt_len
        || folder_len > SIZE_MAX - 20u - message_len - prompt_len - name_len) {
        return ZH_UNAVAILABLE;
    }
    size_t total = 20u + message_len + prompt_len + name_len + folder_len;
    uint8_t *packed = (uint8_t *)malloc(total);
    if (!packed) return ZH_UNAVAILABLE;
    size_t at = 0;
    // win_services.c maps slot 0 to SetTitle (message), skips slot 1, slot 2 to SetOkButtonLabel (prompt),
    // slot 3 to SetFileName (name), and slot 4 to SetFolder (start folder).
    at += pack_str(packed + at, message ? message : "", message_len);
    at += pack_str(packed + at, "", 0);
    at += pack_str(packed + at, prompt ? prompt : "", prompt_len);
    at += pack_str(packed + at, name ? name : "", name_len);
    at += pack_str(packed + at, folder ? folder : "", folder_len);
    uint64_t token = 0;
    int32_t rc = zwb_panel_open(owner, kind, flags, packed, at, 0u, &token);
    free(packed);
    if (rc != 0 || !token) return ZH_UNAVAILABLE;
    g_panel_waits[slot] = (win_panel_wait){ .ask_id = ask_id, .token = token, .is_dir = is_dir };
    return ZH_OK;
}

static void poll_panels(void) {
    for (int i = 0; i < 8; i++) {
        if (!g_panel_waits[i].token) continue;
        size_t cap = 4096u;
        uint8_t *buf = (uint8_t *)malloc(cap);
        if (!buf) continue;
        int32_t status = 0, rc = 0;
        uint32_t count = 0;
        uint64_t need = 0;
        for (;;) {
            rc = zwb_panel_poll(g_panel_waits[i].token, buf, cap, &status, &count, &need);
            if (rc == 2 && need > cap) {
                cap = (size_t)need;
                uint8_t *more = (uint8_t *)realloc(buf, cap);
                if (!more) { rc = -1; break; }
                buf = more;
                continue;
            }
            break;
        }
        if (rc == 0) { free(buf); continue; }
        uint64_t ask_id = g_panel_waits[i].ask_id;
        bool is_dir = g_panel_waits[i].is_dir;
        g_panel_waits[i] = (win_panel_wait){ 0 };
        if (rc < 0 || (status != 0 && status != -7)) {
            zh_push_answer(ask_id, ZH_ANSWER_FAILED, NULL, 0);
        } else if (status == -7 || count == 0) {
            zh_push_answer(ask_id, ZH_ANSWER_CANCELLED, NULL, 0);
        } else {
            char **paths = (char **)calloc(count, sizeof(char *));
            size_t got = 0, off = 0;
            for (uint32_t k = 0; paths && k < count && off + 4u <= need; k++) {
                uint32_t slen = 0;
                memcpy(&slen, buf + off, 4);
                off += 4u;
                if (off + slen > need) break;
                paths[got] = (char *)malloc(slen + 1u);
                if (paths[got]) { memcpy(paths[got], buf + off, slen); paths[got][slen] = 0; got++; }
                off += slen;
            }
            host_answer_files(ask_id, (const char *const *)paths, got, is_dir);
            if (paths) { for (size_t k = 0; k < got; k++) free(paths[k]); free(paths); }
        }
        free(buf);
    }
}

static int32_t win_ask(uint64_t id, const char *json, size_t len) {
    host_ask ask = host_ask_read(json, len);
    int32_t rc = ZH_UNAVAILABLE;
    uint64_t pb = 0;
    if (!ask.op) { host_ask_free(&ask); return rc; }
    if (!strcmp(ask.op, "Paste") && !zwb_pb_open(0, NULL, 0, &pb)) { paste(pb, id); rc = ZH_OK; }
    else if (ask.text && !strcmp(ask.op, "Copy") && !zwb_pb_open(0, NULL, 0, &pb)) {
        zh_push_answer(id, copy(pb, ask.text, ask.text_len) ? ZH_ANSWER_FAILED : ZH_ANSWER_OK, NULL, 0);
        rc = ZH_OK;
    } else if (ask.text && !strcmp(ask.op, "OpenUrl")) {
        zh_push_answer(id, zwb_url_open((const uint8_t *)ask.text, ask.text_len, 0) ? ZH_ANSWER_FAILED : ZH_ANSWER_OK, NULL, 0);
        rc = ZH_OK;
    } else if (!strcmp(ask.op, "PickFile")) {
        rc = start_panel(id, 1u, 2u | (ask.many ? 1u : 0u), ask.window_id, ask.prompt, ask.prompt_len, ask.message, ask.message_len, NULL, 0u, ask.start, ask.start_len, false);
    } else if (!strcmp(ask.op, "PickFolder")) {
        rc = start_panel(id, 1u, 4u | (ask.can_create ? 16u : 0u), ask.window_id, ask.prompt, ask.prompt_len, ask.message, ask.message_len, NULL, 0u, ask.start, ask.start_len, true);
    } else if (!strcmp(ask.op, "SaveFile")) {
        rc = start_panel(id, 2u, 16u, 0u, NULL, 0u, NULL, 0u, ask.name, ask.name_len, ask.start, ask.start_len, false);
    } else if (ask.path && !strcmp(ask.op, "RevealFile")) {
        int32_t s = zwb_os_file_reveal((const uint8_t *)ask.path, ask.path_len);
        if (s == 0) zh_push_answer(id, ZH_ANSWER_OK, NULL, 0);
        else if (s == 7) host_answer_missing(id);
        else zh_push_answer(id, ZH_ANSWER_FAILED, NULL, 0);
        rc = ZH_OK;
    }
    if (pb) zwb_pb_close(pb);
    host_ask_free(&ask);
    return rc;
}

// ---- Facts ----

static void narrow(const wchar_t *wide, char *out, size_t cap) {
    if (!WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)cap, NULL, NULL)) *out = 0;
}

static void variable(const wchar_t *name, char *out, size_t cap) {
    wchar_t wide[MAX_PATH * 4];
    DWORD n = GetEnvironmentVariableW(name, wide, sizeof wide / sizeof wide[0]);
    if (n && n < sizeof wide / sizeof wide[0]) narrow(wide, out, cap);
}

static int32_t win_info(uint32_t what, char *out, size_t cap) {
    char s[4096] = "";
    switch (what) {
        case ZH_INFO_SYSTEM: {
            // `GetVersionEx` says what the manifest of the program asks for.
            RTL_OSVERSIONINFOW v = { .dwOSVersionInfoSize = sizeof v };
            LONG (WINAPI *version)(RTL_OSVERSIONINFOW *) = (LONG (WINAPI *)(RTL_OSVERSIONINFOW *))(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
            if (version && !version(&v)) snprintf(s, sizeof s, "windows %lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
            break;
        }
        case ZH_INFO_DATA_DIR: variable(L"APPDATA", s, sizeof s); break;
        case ZH_INFO_CACHE_DIR: variable(L"LOCALAPPDATA", s, sizeof s); break;
        case ZH_INFO_LOCALE: {
            wchar_t name[LOCALE_NAME_MAX_LENGTH];
            if (GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH)) narrow(name, s, sizeof s);
            break;
        }
        case ZH_INFO_LAUNCH: {
            int count = 0;
            wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
            for (int i = 1; args && i < count; i++) {
                size_t n = strlen(s);
                if (i > 1 && n + 1u < sizeof s) { s[n++] = '\n'; s[n] = 0; }
                narrow(args[i], s + n, sizeof s - n);
            }
            if (args) LocalFree(args);
            break;
        }
        default: break;
    }
    size_t n = strlen(s);
    if (n > cap) n = 0;
    memcpy(out, s, n);
    return (int32_t)n;
}

static int32_t watch_start(uint32_t slot, uint32_t what, int32_t of) {
    if (!g_open) return ZH_UNAVAILABLE;
    // A handle has 32 bits that count, and the sign goes on.
    return (what == ZH_WATCH_EXIT ? zwb_loop_watch_proc(slot, (uint32_t)of) : zwb_loop_watch_handle(slot, (uint64_t)(int64_t)of)) ? ZH_STOPPED : ZH_OK;
}

static void watch_stop(uint32_t slot) { zwb_loop_watch_cancel_begin(slot); }

static uint64_t watch_told(void) {
    uint64_t told = zwb_loop_watch_ready_mask();
    for (uint32_t slot = 0; slot < ZH_WATCHES; slot++) if (told >> slot & 1u) zwb_loop_watch_take(slot);
    return told;
}

static BOOL CALLBACK win_register_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    static const zh_watcher watcher = { .start = watch_start, .stop = watch_stop, .told = watch_told };
    static zh_system s = {
        .open = win_open, .show = win_show, .close = win_close, .wait = win_wait, .poll = win_poll, .text = win_text, .frames = win_frames,
        .editor = win_editor, .cursor = win_cursor, .title = win_title, .window_drag = win_window_drag, .ax = win_ax, .ask = win_ask, .info = win_info, .wake = win_wake,
        .cpu_boot_enabled = win_cpu_boot_enabled,
        .cpu_boot_present = win_cpu_boot_present,
        .cpu_boot_retire = win_cpu_boot_retire,
        .cpu_boot_resume = win_cpu_boot_resume,
        .watcher = &watcher,
        .front = win_front, .stand = win_stand, .place = win_place, .displays = zwb_win_rooms, .native = win_native, .stay = win_stay,
        .window_native = zwb_win_native_window, .poll_answers = poll_panels, .cancel_panels = zwb_panels_cancel_all,
    };
    s.uses = UINT64_MAX;  // nothing has to be declared
    // Clipboard, OpenUrl, PickFile, PickFolder, SaveFile, RevealFile
    s.caps = ZH_CAN_MANY_WINDOWS | (1ull << 2) | (1ull << 6) | (1ull << 17) | (1ull << 38) | (1ull << 39) | (1ull << 40);
    zh_register(&s);
    return TRUE;
}

void zh_host_auto_register(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, win_register_once, NULL, NULL);
}
#endif
