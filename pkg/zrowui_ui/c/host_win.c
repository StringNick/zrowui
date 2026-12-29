// The host contract (pkg/host/c/zh.h) over the Win32 window and loop of pkg/platform_windows and the event queue of ui_host_shim.c.
//
// While a person moves a window, drags its edge or has its menu open, Windows runs a loop of its own inside of the dispatch of one message, and the app
// would stand still. So the messages are taken on a fiber: when a frame, a new size or a wake comes in the middle of such a loop, the app gets its turn
// at once, and goes back into that loop when it waits again.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include "host_json.h"
#include "ui_host_shim.h"
#include "zh.h"

#include <stdbool.h>
#include <stdio.h>

extern int32_t zwb_win_open_plain(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t capture, const void *host, uint64_t *out_id, void **out_hwnd);
extern void zwb_win_show(uint64_t id);
extern void zwb_win_set_title(uint64_t id, const uint8_t *title, size_t title_len);
extern void zwb_win_destroy(uint64_t id);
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

// The slots of `zw_host` that ui_host_shim.c fills in. Three of them go through here.
enum { HOST_SLOTS = 60 };
typedef union window_calls {
    void *slots[HOST_SLOTS];
    struct {
        void *user;
        void (*on_frame)(void *user);
        void (*on_resize)(void *user, uint32_t w_px, uint32_t h_px, float scale, int live);
        void *on_close, *on_visibility, *on_input, *on_wheel;
        void (*on_state)(void *user);
    } f;
} window_calls;

// A turn of the loop longer than this is told of on stderr.
enum { STALL_SAID_MS = 250 };

static uint64_t g_queue, g_window;
static HWND g_hwnd;
static window_calls g_theirs;
static void *g_app, *g_pump;      // fibers
static bool g_was_fiber, g_guarded;
static bool g_inside;             // the pump waits in the middle of a message
static bool g_ending;
static uint32_t g_timeout;
static int32_t g_step;
static bool g_look, g_active, g_minimized, g_frames;
static int g_last_cursor = -1;

static float text_scale(void) {
    DWORD percent = 100, size = sizeof percent;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", RRF_RT_REG_DWORD, NULL, &percent, &size)) return 1.0f;
    return percent >= 100 && percent <= 225 ? (float)percent / 100.0f : 1.0f;
}

static void put_screen(void) {
    // Behind the taskbar a window has no size, and the app keeps the one it had.
    if (!g_window || IsIconic(g_hwnd)) return;
    zh_screen_info s = { .text_scale = text_scale() };
    zwb_win_size(g_window, &s.w_px, &s.h_px, &s.scale);
    enum { DARK, CONTRAST, OPAQUE_GLASS, STILL, WORDS = 28 };
    uint32_t look[WORDS] = { 0 };
    if (!zwb_appearance_read(look)) {
        if (look[DARK]) s.flags |= ZH_SCREEN_DARK;
        if (look[CONTRAST]) s.flags |= ZH_SCREEN_CONTRAST;
        if (look[STILL]) s.flags |= ZH_SCREEN_REDUCED_MOTION;
    }
    if (g_queue && zui_macos_host_ax_queried(g_queue)) s.flags |= ZH_SCREEN_AX_ON;
    zh_put_screen(ZH_FIRST, &s);
}

static void life(uint32_t what) { zh_push(0, ZH_EV_LIFE, &what, 1, NULL, 0, 0, NULL, 0); }

// Something about the window, the display or the settings has changed.
static void look_around(void) {
    g_look = false;
    put_screen();
    bool active = GetForegroundWindow() == g_hwnd, minimized = IsIconic(g_hwnd) != 0;
    if (minimized != g_minimized) {
        g_minimized = minimized;
        zwb_win_set_paused(g_window, !g_frames || minimized);
        life(minimized ? ZH_LIFE_BACKGROUND : ZH_LIFE_FOREGROUND);
    }
    if (active != g_active) { g_active = active; life(active ? ZH_LIFE_ACTIVE : ZH_LIFE_INACTIVE); }
}

// ---- The two fibers ----

static bool system_loops(void) {
    GUITHREADINFO at = { .cbSize = sizeof at };
    return GetGUIThreadInfo(GetCurrentThreadId(), &at) && (at.flags & (GUI_INMOVESIZE | GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
}

static void turn_of_app(void) {
    if (!g_pump || g_ending || GetCurrentFiber() != g_pump || !system_loops()) return;
    g_inside = true;
    zwb_guard_beat();
    SwitchToFiber(g_app);
    g_inside = false;
    zwb_guard_rest();
}

static void CALLBACK pump(void *arg) {
    (void)arg;
    for (;;) {
        uint32_t events, woke;
        g_step = zwb_loop_pump_step(g_timeout, &events, &woke);
        SwitchToFiber(g_app);
    }
}

static void on_frame(void *user) { g_theirs.f.on_frame(user); turn_of_app(); }
static void on_state(void *user) { g_look = true; g_theirs.f.on_state(user); }

static void on_resize(void *user, uint32_t w_px, uint32_t h_px, float scale, int live) {
    if (IsIconic(g_hwnd)) return;
    g_theirs.f.on_resize(user, w_px, h_px, scale, live);
    turn_of_app();
}

static void on_wake(void *user) {
    ((void (*)(void *))(uintptr_t)zui_loop_cb_wake())(user);
    turn_of_app();
}

// ---- The contract ----

static void let_go(void) {
    if (g_window) zwb_win_destroy(g_window);
    zui_macos_host_destroy(g_queue);
    g_queue = g_window = 0;
    g_hwnd = NULL;
}

static int32_t win_open(uint32_t win, const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device) {
    (void)gpu_device;
    if (g_window) return ZH_UNAVAILABLE;
    g_queue = zui_macos_host_create();
    if (!g_queue) return ZH_UNAVAILABLE;
    memcpy(&g_theirs, (const void *)(uintptr_t)zui_macos_host_ptr(g_queue), sizeof g_theirs);
    window_calls ours = g_theirs;
    ours.f.on_frame = on_frame;
    ours.f.on_resize = on_resize;
    ours.f.on_state = on_state;
    void *hwnd = NULL;
    int32_t rc = zwb_win_open_plain(title, w, h, bg_rgb, flags & ZH_OPEN_CAPTURE, &ours, &g_window, &hwnd);
    if (rc) { g_window = 0; let_go(); return rc; }
    g_hwnd = hwnd;
    if (zwb_loop_pump_begin(g_queue, zui_loop_cb_ready(), zui_loop_cb_stopped(), (uint64_t)(uintptr_t)on_wake, zui_loop_cb_trigger(), 1, 0)) { let_go(); return ZH_UNAVAILABLE; }
    g_was_fiber = IsThreadAFiber() != 0;
    g_app = g_was_fiber ? GetCurrentFiber() : ConvertThreadToFiberEx(NULL, FIBER_FLAG_FLOAT_SWITCH);
    // Without fibers everything works but the live size.
    g_pump = g_app ? CreateFiberEx(64u << 10, 1u << 20, FIBER_FLAG_FLOAT_SWITCH, pump, NULL) : NULL;
    g_inside = g_ending = g_active = g_minimized = g_frames = false;
    g_look = true;
    g_guarded = zwb_guard_start(STALL_SAID_MS, 1) == 0;
    put_screen();
    zh_put_surface(win, hwnd, ZH_SURFACE_WIN32);
    return ZH_OK;
}

static void win_show(uint32_t win) { (void)win; if (g_window) zwb_win_show(g_window); }
static void win_title(uint32_t win, const char *title) { (void)win; if (g_window) zwb_win_set_title(g_window, (const uint8_t *)title, strlen(title)); }

static void win_close(uint32_t win) {
    (void)win;
    if (!g_window) return;
    g_ending = true;
    if (g_inside) {
        // The loop of the system has to end before its fiber can.
        PostMessageW(g_hwnd, WM_CANCELMODE, 0, 0);
        SwitchToFiber(g_pump);
        g_inside = false;
    }
    if (g_guarded) zwb_guard_stop();
    uint32_t a, b, c, d;
    zwb_loop_pump_end(&a, &b, &c, &d);
    if (g_pump) DeleteFiber(g_pump);
    if (g_app && !g_was_fiber) ConvertFiberToThread();
    g_app = g_pump = NULL;
    let_go();
    g_last_cursor = -1;
}

static int32_t win_wait(uint32_t timeout_ms) {
    if (!g_queue) return ZH_STOPPED;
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
    uint32_t ready, wakes, reason = 0;
    zui_loop_state_poll(g_queue, &ready, &wakes, &reason);
    zui_loop_state_reset(g_queue);
    if (g_look) look_around();
    return g_step || reason == 1u || reason == 2u ? ZH_STOPPED : ZH_OK;  // asked to stop, or a signal
}

static int32_t win_poll(uint32_t *win, uint32_t *u, float *f, uint64_t *ts_ns, uint8_t *chars, uint32_t *chars_len) {
    if (!g_queue) return ZH_EV_NONE;
    *win = ZH_FIRST;
    int32_t kind = zui_macos_host_poll(g_queue, u, 8, f, 4, ts_ns, chars, 16, chars_len);
    if (kind == ZUI_EV_RESIZE) put_screen();
    return kind == ZUI_EV_RESIZE || kind == ZUI_EV_STATE ? ZH_EV_WAKE : kind;
}

static int32_t win_text(uint8_t *out, size_t cap, uint32_t *len) { return g_queue ? zui_macos_host_event_text(g_queue, out, cap, len) : -1; }

static void win_frames(uint32_t win, int on) {
    (void)win;
    g_frames = on != 0;
    if (g_window) zwb_win_set_paused(g_window, !on || g_minimized);
}

static void win_cursor(uint32_t win, int kind) {
    (void)win;
    if (!g_window || kind == g_last_cursor) return;
    g_last_cursor = kind;
    zwb_win_set_cursor(g_window, kind);
}

static void win_editor(uint32_t win, const zh_editor *e) {
    (void)win;
    if (!g_queue || !e) return;
    zui_macos_host_set_text_active(g_queue, e->active ? 1 : 0);
    if (e->active) zwb_win_set_caret(g_window, e->caret[0], e->caret[1], e->caret[2], e->caret[3]);
    else zwb_win_set_caret(g_window, 0.0f, 0.0f, 0.0f, 0.0f);
}

static void win_ax(uint32_t win, const uint8_t *packed, size_t len, const uint32_t *dropped, size_t dropped_count, int layout_changed, uint32_t focus_index, uint32_t focus_generation) {
    (void)win;
    if (!g_queue || !g_window) return;
    zui_macos_host_set_ax_tree(g_queue, packed, len, dropped, dropped_count);
    zwb_win_ax_changed(g_window, layout_changed, focus_index, focus_generation);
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

static int32_t win_ask(uint64_t id, const char *json, size_t len) {
    host_ask ask = host_ask_read(json, len);
    int32_t rc = ZH_UNAVAILABLE;
    uint64_t pb = 0;
    if (!ask.op) return rc;
    if (!strcmp(ask.op, "Paste") && !zwb_pb_open(0, NULL, 0, &pb)) { paste(pb, id); rc = ZH_OK; }
    else if (ask.text && !strcmp(ask.op, "Copy") && !zwb_pb_open(0, NULL, 0, &pb)) {
        zh_push_answer(id, copy(pb, ask.text, ask.text_len) ? ZH_ANSWER_FAILED : ZH_ANSWER_OK, NULL, 0);
        rc = ZH_OK;
    } else if (ask.text && !strcmp(ask.op, "OpenUrl")) {
        zh_push_answer(id, zwb_url_open((const uint8_t *)ask.text, ask.text_len, 0) ? ZH_ANSWER_FAILED : ZH_ANSWER_OK, NULL, 0);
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
    if (!g_queue) return ZH_UNAVAILABLE;
    // A handle has 32 bits that count, and the sign goes on.
    return (what == ZH_WATCH_EXIT ? zwb_loop_watch_proc(slot, (uint32_t)of) : zwb_loop_watch_handle(slot, (uint64_t)(int64_t)of)) ? ZH_STOPPED : ZH_OK;
}

static void watch_stop(uint32_t slot) { zwb_loop_watch_cancel_begin(slot); }

static uint64_t watch_told(void) {
    uint64_t told = zwb_loop_watch_ready_mask();
    for (uint32_t slot = 0; slot < ZH_WATCHES; slot++) if (told >> slot & 1u) zwb_loop_watch_take(slot);
    return told;
}

__attribute__((constructor)) static void win_register(void) {
    static const zh_watcher watcher = { .start = watch_start, .stop = watch_stop, .told = watch_told };
    static zh_system s = {
        .open = win_open, .show = win_show, .close = win_close, .wait = win_wait, .poll = win_poll, .text = win_text, .frames = win_frames,
        .editor = win_editor, .cursor = win_cursor, .title = win_title, .ax = win_ax, .ask = win_ask, .info = win_info, .wake = win_wake,
        .watcher = &watcher,
    };
    s.uses = UINT64_MAX;  // nothing has to be declared
    s.caps = 1ull << 2 | 1ull << 6;  // Clipboard, OpenUrl
    zh_register(&s);
}
#endif
