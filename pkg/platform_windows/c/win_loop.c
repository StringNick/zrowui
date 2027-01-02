#include "win_internal.h"
#include "win_bridge.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdatomic.h>

enum {
    ZWB_LOOP_OK = 0,
    ZWB_LOOP_NOT_MAIN = -1,
    ZWB_LOOP_RUNNING = -2,
    ZWB_LOOP_UNAVAILABLE = -3,
    ZWB_LOOP_FAILED = -4,
    ZWB_WATCH_SLOTS = 64,
    ZWB_WATCH_OK = 0,
    ZWB_WATCH_NOT_MAIN = -1,
    ZWB_WATCH_NO_LOOP = -2,
    ZWB_WATCH_BUSY = -3,
    ZWB_WATCH_BAD_TARGET = -4,
    ZWB_WATCH_NOT_WATCHING = -6,
    ZWB_REASON_STOP = 1,
    ZWB_REASON_SIGNAL = 2,
    ZWB_REASON_DEADLINE = 5,
    ZWB_REASON_GRACE = 6,
    ZWB_REASON_RELOAD = 7,
    ZWB_EV_CAP = 64,
    ZWB_LIFE_CAP = 32,
};

typedef void (*zwb_fn_ready)(uint64_t user);
typedef void (*zwb_fn_stopped)(uint64_t user);
typedef void (*zwb_fn_wake)(uint64_t user);
typedef int32_t (*zwb_fn_trigger)(uint64_t user, uint32_t reason, uint32_t arg);
typedef void (*zwb_fn_cb)(void *user);

typedef struct ZwbAsyncTask {
    zwb_fn_cb fn;
    void *user;
    HANDLE done_event;
    _Atomic int32_t refs;
    _Atomic int32_t canceled;
} ZwbAsyncTask;

static void async_task_release(ZwbAsyncTask *t) {
    if (!t) return;
    if (atomic_fetch_sub_explicit(&t->refs, 1, memory_order_acq_rel) == 1) {
        if (t->done_event) CloseHandle(t->done_event);
        free(t);
    }
}

typedef struct ZwbWatchSlot {
    HANDLE handle;
    int owns_handle;
    int active;
    int ready;
} ZwbWatchSlot;

typedef struct ZwbAppEv {
    uint32_t kind, a, b;
} ZwbAppEv;

typedef struct ZwbLifeEv {
    uint32_t kind, a, b, c;
    uint8_t *bytes;
    uint32_t len;
} ZwbLifeEv;

static _Atomic uint32_t g_main_tid = 0;
static LARGE_INTEGER g_qpc_freq;
static INIT_ONCE g_qpc_once = INIT_ONCE_STATIC_INIT;

static HWND g_msg_hwnd = NULL;
static int g_msg_class_registered = 0;
static HWND g_bcast_hwnd = NULL;
static int g_bcast_class_registered = 0;
static UINT g_wm_taskbar_created = 0;

typedef BOOL (WINAPI *pfn_ChangeWindowMessageFilterEx)(HWND, UINT, DWORD, PVOID);

static int g_loop_running = 0;
static int g_loop_stopping = 0;
static uint64_t g_loop_user = 0;
static zwb_fn_ready g_on_ready = NULL;
static zwb_fn_stopped g_on_stopped = NULL;
static zwb_fn_wake g_on_wake = NULL;
static zwb_fn_trigger g_on_trigger = NULL;
static uint32_t g_deadline_ms = 0;
static _Atomic uint32_t g_wake_signals = 0;
static _Atomic uint32_t g_wake_runs = 0;
static _Atomic uint32_t g_off_main_calls = 0;
static _Atomic uint32_t g_teardown_failed = 0;
static _Atomic int32_t g_wake_pending = 0;
static _Atomic int32_t g_inspect_activity = 0;
static uint32_t g_main_wait_ms = 5000;
static uint32_t g_watch_cursor = 0;
static ZwbWatchSlot g_watch[ZWB_WATCH_SLOTS];

// Queues for app menu/notification events and lifecycle events.
static ZwbAppEv g_app_ev[ZWB_EV_CAP];
static uint32_t g_app_ev_head = 0, g_app_ev_count = 0;
static ZwbLifeEv g_life_ev[ZWB_LIFE_CAP];
static uint32_t g_life_head = 0, g_life_count = 0;
static int g_delegate_installed = 0;
static int g_term_pending = 0;
static int g_quit_repeat = 0;
static uint32_t g_next_quit_token = 1;
static HANDLE g_single_mutex = NULL;
static wchar_t g_single_class[128];

// MainGuard watchdog state (single owner per fact, matching pkg/platform_macos/c/main_guard.c):
// - Main thread alone counts finished stalls and writes stalls/longest_ms/last_ms/last_seq/last_text.
// - Watcher thread alone records live `g_guard_pending_beat` and writes to stderr.
typedef struct ZwbGuardCtx {
    HANDLE wake;
    _Atomic int32_t run;
    _Atomic int32_t sleeping;
    _Atomic int32_t wake_once;
    _Atomic int32_t refs;
    uint64_t gen;
    uint32_t say;
} ZwbGuardCtx;

static HANDLE g_guard_thread = NULL;
static ZwbGuardCtx *g_guard_ctx = NULL;
static uint64_t g_guard_gen = 0;
static _Atomic int32_t g_guard_has_unprinted = 0;
static _Atomic uint64_t g_guard_beat_ns = 0;
static _Atomic uint32_t g_guard_thresh_ms = 0;
static _Atomic uint32_t g_guard_say = 0;
static _Atomic uint32_t g_guard_stalls = 0;
static _Atomic uint32_t g_guard_longest_ms = 0;
static _Atomic uint32_t g_guard_last_ms = 0;
static CRITICAL_SECTION g_guard_cs;
static int g_guard_cs_init = 0;
static uint64_t g_guard_pending_beat = 0;
static uint32_t g_guard_last_seq = 0;
static uint32_t g_guard_last_ms_val = 0;
static char g_guard_last_text[4096];
static size_t g_guard_last_len = 0;
static uint32_t g_guard_missed_ms = 0;
static uint32_t g_guard_missed_count = 0;

static BOOL CALLBACK init_qpc_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    QueryPerformanceFrequency(&g_qpc_freq);
    return TRUE;
}

uint64_t zwb_now_ns(void) {
    InitOnceExecuteOnce(&g_qpc_once, init_qpc_cb, NULL, NULL);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    if (g_qpc_freq.QuadPart <= 0) return 0;
    uint64_t q = (uint64_t)c.QuadPart / (uint64_t)g_qpc_freq.QuadPart;
    uint64_t r = (uint64_t)c.QuadPart % (uint64_t)g_qpc_freq.QuadPart;
    return q * 1000000000ULL + (r * 1000000000ULL) / (uint64_t)g_qpc_freq.QuadPart;
}

uint64_t zwb_clock_uptime_raw_ns(void) {
    return zwb_now_ns();
}

uint32_t zwb_main_thread_id(void) {
    return atomic_load_explicit(&g_main_tid, memory_order_acquire);
}

int zwb_is_main_thread(void) {
    uint32_t tid = atomic_load_explicit(&g_main_tid, memory_order_acquire);
    if (tid == 0) return 1;
    return GetCurrentThreadId() == tid;
}

static void record_main_thread(void) {
    uint32_t expected = 0;
    atomic_compare_exchange_strong(&g_main_tid, &expected, (uint32_t)GetCurrentThreadId());
}

HWND zwb_msg_window(void) {
    return g_msg_hwnd;
}

wchar_t *zwb_utf8_to_wide(const uint8_t *utf8, size_t len, size_t *out_wlen) {
    if (out_wlen) *out_wlen = 0;
    if (!utf8 || len == 0) {
        wchar_t *empty = (wchar_t *)calloc(1, sizeof(wchar_t));
        return empty;
    }
    int need = MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, NULL, 0);
    if (need <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)(need + 1) * sizeof(wchar_t));
    if (!w) return NULL;
    int got = MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, w, need);
    if (got <= 0) {
        free(w);
        return NULL;
    }
    w[got] = L'\0';
    if (out_wlen) *out_wlen = (size_t)got;
    return w;
}

char *zwb_wide_to_utf8(const wchar_t *wide, int wlen, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!wide || wlen == 0) {
        char *empty = (char *)calloc(1, 1);
        return empty;
    }
    int need = WideCharToMultiByte(CP_UTF8, 0, wide, wlen, NULL, 0, NULL, NULL);
    if (need <= 0) return NULL;
    char *s = (char *)malloc((size_t)need + 1);
    if (!s) return NULL;
    int got = WideCharToMultiByte(CP_UTF8, 0, wide, wlen, s, need, NULL, NULL);
    if (got <= 0) {
        free(s);
        return NULL;
    }
    s[got] = '\0';
    if (out_len) *out_len = (size_t)got;
    return s;
}

void zwb_copy_str_clamp(const char *src, size_t src_len, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return;
    if (!src || src_len == 0) {
        dst[0] = '\0';
        return;
    }
    size_t n = src_len < (dst_cap - 1) ? src_len : (dst_cap - 1);
    // Keep UTF-8 boundary valid when truncating.
    while (n > 0 && ((unsigned char)src[n] & 0xC0u) == 0x80u && n < src_len) {
        n--;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void zwb_app_event_push(uint32_t kind, uint32_t a, uint32_t b) {
    if (g_app_ev_count < ZWB_EV_CAP) {
        uint32_t idx = (g_app_ev_head + g_app_ev_count++) % ZWB_EV_CAP;
        g_app_ev[idx].kind = kind;
        g_app_ev[idx].a = a;
        g_app_ev[idx].b = b;
    }
    zwb_loop_wake();
}

void zwb_lifecycle_push(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, const uint8_t *bytes, uint32_t len) {
    if (g_life_count == ZWB_LIFE_CAP) {
        free(g_life_ev[g_life_head].bytes);
        g_life_ev[g_life_head].bytes = NULL;
        g_life_head = (g_life_head + 1) % ZWB_LIFE_CAP;
        g_life_count--;
    }
    uint32_t idx = (g_life_head + g_life_count++) % ZWB_LIFE_CAP;
    g_life_ev[idx].kind = kind;
    g_life_ev[idx].a = a;
    g_life_ev[idx].b = b;
    g_life_ev[idx].c = c;
    g_life_ev[idx].len = 0;
    g_life_ev[idx].bytes = NULL;
    if (bytes && len > 0) {
        uint8_t *cp = (uint8_t *)malloc(len);
        if (cp) {
            memcpy(cp, bytes, len);
            g_life_ev[idx].bytes = cp;
            g_life_ev[idx].len = len;
        }
    }
    zwb_loop_wake();
}

int zwb_win_handle_copydata(const COPYDATASTRUCT *cds) {
    if (!cds || !cds->lpData || cds->cbData == 0) return 0;
    // Kind 4 = OpenUrls, Kind 5 = OpenFiles (v1 string batch: u32 version=1, u32 count, [u32 len, bytes]*).
    uint32_t kind = (cds->dwData == 5) ? 5u : 4u;
    if (cds->cbData >= 8) {
        const uint8_t *p = (const uint8_t *)cds->lpData;
        uint32_t ver = 0;
        memcpy(&ver, p, 4);
        if (ver == 1u) {
            zwb_lifecycle_push(kind, 0, 0, 0, p, (uint32_t)cds->cbData);
            return 1;
        }
    }
    // Wrap plain UTF-8 single string into v1 batch.
    uint32_t slen = (uint32_t)cds->cbData;
    uint32_t total = 12u + slen;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return 0;
    uint32_t one = 1u;
    memcpy(buf, &one, 4);
    memcpy(buf + 4, &one, 4);
    memcpy(buf + 8, &slen, 4);
    memcpy(buf + 12, cds->lpData, slen);
    zwb_lifecycle_push(kind, 0, 0, 0, buf, total);
    free(buf);
    return 1;
}

static void fire_trigger(uint32_t reason, uint32_t arg) {
    if (g_on_trigger && g_on_trigger(g_loop_user, reason, arg) != 0) {
        g_loop_stopping = 1;
    } else if (reason == ZWB_REASON_STOP || reason == ZWB_REASON_DEADLINE || reason == ZWB_REASON_GRACE) {
        g_loop_stopping = 1;
    }
}

static int32_t (*g_on_session)(void *hwnd, uint32_t what);

void zwb_loop_on_session(int32_t (*on_session)(void *hwnd, uint32_t what)) { g_on_session = on_session; }

// The end of the session, which only the windows of the app hear of, and not the one of the loop.
LRESULT zwb_session(HWND hwnd, UINT msg, WPARAM wp) {
    int asks = msg == WM_QUERYENDSESSION;
    if (g_on_session) return g_on_session(hwnd, asks ? ZWB_SESSION_ASKS : wp ? ZWB_SESSION_ENDS : ZWB_SESSION_STAYS);
    if (asks && g_delegate_installed) {
        uint32_t tok = g_next_quit_token++;
        g_term_pending = 1;
        zwb_lifecycle_push(1u, tok, 1u, (uint32_t)(g_quit_repeat != 0), NULL, 0);
        g_quit_repeat = 1;
    }
    if (!asks && wp) fire_trigger(ZWB_REASON_SIGNAL, 0);
    return asks ? TRUE : 0;
}

static LRESULT CALLBACK msg_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case ZWB_WM_WAKE: {
            atomic_store_explicit(&g_wake_pending, 0, memory_order_release);
            atomic_fetch_add_explicit(&g_wake_runs, 1, memory_order_relaxed);
            if (g_on_wake) g_on_wake(g_loop_user);
            return 0;
        }
        case ZWB_WM_TRIGGER: {
            fire_trigger((uint32_t)wp, (uint32_t)lp);
            return 0;
        }
        case ZWB_WM_VSYNC: {
            zwb_win_vsync_clear();
            zwb_win_dispatch_vsync();
            return 0;
        }
        case ZWB_WM_ASYNC_MAIN: {
            ZwbAsyncTask *t = (ZwbAsyncTask *)lp;
            if (t) {
                if (!atomic_load_explicit(&t->canceled, memory_order_acquire) && t->fn) {
                    t->fn(t->user);
                }
                if (t->done_event) SetEvent(t->done_event);
                async_task_release(t);
            }
            return 0;
        }
        case ZWB_WM_TRAY_CALLBACK: {
            LRESULT out = 0;
            if (zwb_tray_handle_msg(msg, wp, lp, &out)) return out;
            return 0;
        }
        case WM_HOTKEY: {
            zwb_hotkey_handle_msg(wp, lp);
            return 0;
        }
        case WM_COMMAND: {
            uint32_t cmd = LOWORD(wp);
            if (zwb_menu_handle_command(cmd)) return 0;
            break;
        }
        case WM_COPYDATA: {
            if (zwb_win_handle_copydata((const COPYDATASTRUCT *)lp)) return TRUE;
            return FALSE;
        }
        case WM_TIMER: {
            if (wp == ZWB_TIMER_DEADLINE) {
                KillTimer(hwnd, ZWB_TIMER_DEADLINE);
                fire_trigger(ZWB_REASON_DEADLINE, 0);
                return 0;
            }
            if (wp == ZWB_TIMER_GRACE) {
                KillTimer(hwnd, ZWB_TIMER_GRACE);
                fire_trigger(ZWB_REASON_GRACE, 0);
                return 0;
            }
            if (wp == ZWB_TIMER_AFTER) {
                KillTimer(hwnd, ZWB_TIMER_AFTER);
                atomic_fetch_add_explicit(&g_wake_runs, 1, memory_order_relaxed);
                if (g_on_wake) g_on_wake(g_loop_user);
                return 0;
            }
            break;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int format_single_class(const uint8_t *name, size_t len, wchar_t out_cls[128], wchar_t out_mutex[192]) {
    if (!name || len == 0) return 0;
    wchar_t san[96];
    size_t k = 0;
    for (size_t i = 0; i < len && k < 95; i++) {
        unsigned char c = name[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
            san[k++] = (wchar_t)c;
        } else {
            san[k++] = L'_';
        }
    }
    san[k] = L'\0';
    if (k == 0) return 0;
    if (out_cls) swprintf(out_cls, 128, L"ZrowuiMsgWindow_%ls", san);
    if (out_mutex) swprintf(out_mutex, 192, L"Local\\ZrowuiSingle_%ls", san);
    return 1;
}

static LRESULT CALLBACK bcast_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_wm_taskbar_created != 0 && msg == g_wm_taskbar_created) {
        zwb_tray_taskbar_created();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// HWND_MESSAGE windows never receive HWND_BROADCAST messages like TaskbarCreated.
// Keep a hidden unowned top-level window on the main thread for Shell broadcasts.
static void ensure_bcast_window(void) {
    if (g_bcast_hwnd && IsWindow(g_bcast_hwnd)) return;
    if (g_wm_taskbar_created == 0) {
        g_wm_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    }
    if (g_wm_taskbar_created == 0) return;
    HINSTANCE hinst = GetModuleHandleW(NULL);
    if (!g_bcast_class_registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = bcast_wndproc;
        wc.hInstance = hinst;
        wc.lpszClassName = L"ZrowuiBroadcastWindow";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return;
        }
        g_bcast_class_registered = 1;
    }
    g_bcast_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW, L"ZrowuiBroadcastWindow", L"", WS_POPUP,
        0, 0, 0, 0, NULL, NULL, hinst, NULL);
    if (g_bcast_hwnd) {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (user32) {
            pfn_ChangeWindowMessageFilterEx allow_msg =
                (pfn_ChangeWindowMessageFilterEx)(void *)GetProcAddress(user32, "ChangeWindowMessageFilterEx");
            if (allow_msg) allow_msg(g_bcast_hwnd, g_wm_taskbar_created, 1 /* MSGFLT_ALLOW */, NULL);
        }
    }
}

static int ensure_msg_window(void) {
    const wchar_t *cls = g_single_class[0] ? g_single_class : L"ZrowuiMsgWindow";
    if (g_msg_hwnd && IsWindow(g_msg_hwnd)) {
        wchar_t cur_cls[128] = {0};
        if (GetClassNameW(g_msg_hwnd, cur_cls, 128) > 0 && wcscmp(cur_cls, cls) == 0) {
            ensure_bcast_window();
            return 1;
        }
        DestroyWindow(g_msg_hwnd);
        g_msg_hwnd = NULL;
        g_msg_class_registered = 0;
    }
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = msg_wndproc;
    wc.hInstance = hinst;
    wc.lpszClassName = cls;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 0;
    }
    g_msg_class_registered = 1;
    g_msg_hwnd = CreateWindowExW(
        0, cls, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, NULL, hinst, NULL);
    if (!g_msg_hwnd) return 0;
    ensure_bcast_window();
    return 1;
}

static BOOL WINAPI ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT ||
        ctrl_type == CTRL_CLOSE_EVENT || ctrl_type == CTRL_SHUTDOWN_EVENT) {
        HWND hwnd = g_msg_hwnd;
        if (hwnd) PostMessageW(hwnd, ZWB_WM_TRIGGER, ZWB_REASON_SIGNAL, (LPARAM)ctrl_type);
        else g_loop_stopping = 1;
        return TRUE;
    }
    return FALSE;
}

int32_t zwb_loop_pump_begin(
    uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake, uint64_t on_trigger,
    uint32_t handle_signals, uint32_t deadline_ms) {
    record_main_thread();
    if (!zwb_is_main_thread()) {
        atomic_fetch_add_explicit(&g_off_main_calls, 1, memory_order_relaxed);
        return ZWB_LOOP_NOT_MAIN;
    }
    if (g_loop_running) return ZWB_LOOP_RUNNING;
    if (!ensure_msg_window()) return ZWB_LOOP_UNAVAILABLE;

    g_loop_running = 1;
    g_loop_stopping = 0;
    g_loop_user = user;
    g_on_ready = (zwb_fn_ready)(uintptr_t)on_ready;
    g_on_stopped = (zwb_fn_stopped)(uintptr_t)on_stopped;
    g_on_wake = (zwb_fn_wake)(uintptr_t)on_wake;
    g_on_trigger = (zwb_fn_trigger)(uintptr_t)on_trigger;
    g_deadline_ms = deadline_ms;
    atomic_store_explicit(&g_wake_signals, 0, memory_order_relaxed);
    atomic_store_explicit(&g_wake_runs, 0, memory_order_relaxed);
    atomic_store_explicit(&g_off_main_calls, 0, memory_order_relaxed);
    atomic_store_explicit(&g_teardown_failed, 0, memory_order_relaxed);
    atomic_store_explicit(&g_wake_pending, 0, memory_order_relaxed);

    if (handle_signals) {
        SetConsoleCtrlHandler(ctrl_handler, TRUE);
    }
    if (deadline_ms > 0) {
        SetTimer(g_msg_hwnd, ZWB_TIMER_DEADLINE, deadline_ms, NULL);
    }
    zwb_guard_beat();
    if (g_on_ready) g_on_ready(g_loop_user);
    return ZWB_LOOP_OK;
}

static uint32_t drain_messages(uint32_t *out_woke) {
    MSG msg;
    uint32_t count = 0;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            g_loop_stopping = 1;
            break;
        }
        if (msg.message == ZWB_WM_WAKE && out_woke) {
            *out_woke = 1;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        count++;
        if (count >= 1024) break;
    }
    return count;
}

int32_t zwb_loop_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke) {
    if (!zwb_is_main_thread()) return ZWB_LOOP_NOT_MAIN;
    if (!g_loop_running) return ZWB_LOOP_UNAVAILABLE;

    zwb_guard_beat();
    zwb_win_attach_pending_dnd();
    uint32_t woke = 0;
    uint32_t events = drain_messages(&woke);

    if (events == 0 && !g_loop_stopping && timeout_ms > 0) {
        HANDLE handles[MAXIMUM_WAIT_OBJECTS - 1];
        uint32_t slot_map[MAXIMUM_WAIT_OBJECTS - 1];
        DWORD nhandles = 0;
        for (uint32_t k = 0; k < ZWB_WATCH_SLOTS && nhandles < (MAXIMUM_WAIT_OBJECTS - 1); k++) {
            uint32_t s = (g_watch_cursor + k) % ZWB_WATCH_SLOTS;
            if (g_watch[s].active && g_watch[s].handle != NULL && !g_watch[s].ready) {
                handles[nhandles] = g_watch[s].handle;
                slot_map[nhandles] = s;
                nhandles++;
            }
        }
        g_watch_cursor = (g_watch_cursor + 1) % ZWB_WATCH_SLOTS;

        zwb_guard_rest();
        DWORD wait_rc = MsgWaitForMultipleObjectsEx(
            nhandles,
            nhandles > 0 ? handles : NULL,
            timeout_ms,
            QS_ALLINPUT,
            MWMO_INPUTAVAILABLE);
        zwb_guard_beat();

        if (wait_rc >= WAIT_OBJECT_0 && wait_rc < WAIT_OBJECT_0 + nhandles) {
            uint32_t idx = (uint32_t)(wait_rc - WAIT_OBJECT_0);
            uint32_t s = slot_map[idx];
            g_watch[s].ready = 1;
            g_watch[s].active = 0;
            woke = 1;
            // Poll remaining signaled handles without blocking.
            for (DWORD i = idx + 1; i < nhandles; i++) {
                if (WaitForSingleObject(handles[i], 0) == WAIT_OBJECT_0) {
                    uint32_t rs = slot_map[i];
                    g_watch[rs].ready = 1;
                    g_watch[rs].active = 0;
                }
            }
        } else if (wait_rc == WAIT_OBJECT_0 + nhandles) {
            events += drain_messages(&woke);
        } else if (wait_rc == WAIT_ABANDONED_0 && nhandles > 0) {
            uint32_t s = slot_map[0];
            g_watch[s].ready = 1;
            g_watch[s].active = 0;
            woke = 1;
        }
    }

    zwb_guard_beat();
    if (out_events) *out_events = events;
    if (out_woke) *out_woke = woke;
    return g_loop_stopping ? 1 : ZWB_LOOP_OK;
}

int32_t zwb_loop_pump_end(
    uint32_t *out_wake_signals, uint32_t *out_wake_runs, uint32_t *out_off_main, uint32_t *out_teardown_failed) {
    if (!zwb_is_main_thread()) return ZWB_LOOP_NOT_MAIN;
    if (!g_loop_running) return ZWB_LOOP_UNAVAILABLE;

    if (g_msg_hwnd) {
        KillTimer(g_msg_hwnd, ZWB_TIMER_DEADLINE);
        KillTimer(g_msg_hwnd, ZWB_TIMER_GRACE);
        KillTimer(g_msg_hwnd, ZWB_TIMER_AFTER);
    }
    SetConsoleCtrlHandler(ctrl_handler, FALSE);
    if (g_on_stopped) g_on_stopped(g_loop_user);
    zwb_services_cleanup();

    for (uint32_t i = 0; i < ZWB_WATCH_SLOTS; i++) {
        if (g_watch[i].owns_handle && g_watch[i].handle) {
            CloseHandle(g_watch[i].handle);
        }
        memset(&g_watch[i], 0, sizeof(g_watch[i]));
    }

    g_loop_running = 0;
    g_loop_stopping = 0;
    g_on_ready = NULL;
    g_on_stopped = NULL;
    g_on_wake = NULL;
    g_on_trigger = NULL;

    if (out_wake_signals) *out_wake_signals = atomic_load(&g_wake_signals);
    if (out_wake_runs) *out_wake_runs = atomic_load(&g_wake_runs);
    if (out_off_main) *out_off_main = atomic_load(&g_off_main_calls);
    if (out_teardown_failed) *out_teardown_failed = atomic_load(&g_teardown_failed);
    return ZWB_LOOP_OK;
}

int32_t zwb_loop_run(
    uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake, uint64_t on_trigger,
    uint32_t handle_signals, uint32_t deadline_ms,
    uint32_t *out_wake_signals, uint32_t *out_wake_runs, uint32_t *out_off_main, uint32_t *out_teardown_failed) {
    int32_t rc = zwb_loop_pump_begin(user, on_ready, on_stopped, on_wake, on_trigger, handle_signals, deadline_ms);
    if (rc != ZWB_LOOP_OK) return rc;
    while (!g_loop_stopping) {
        uint32_t ev = 0, woke = 0;
        if (zwb_loop_pump_step(250, &ev, &woke) != ZWB_LOOP_OK) break;
    }
    return zwb_loop_pump_end(out_wake_signals, out_wake_runs, out_off_main, out_teardown_failed);
}

int32_t zwb_loop_wake(void) {
    HWND hwnd = g_msg_hwnd;
    if (!hwnd) return ZWB_LOOP_UNAVAILABLE;
    atomic_fetch_add_explicit(&g_wake_signals, 1, memory_order_relaxed);
    int32_t expected = 0;
    if (atomic_compare_exchange_strong(&g_wake_pending, &expected, 1)) {
        if (!PostMessageW(hwnd, ZWB_WM_WAKE, 0, 0)) {
            atomic_store_explicit(&g_wake_pending, 0, memory_order_release);
            return ZWB_LOOP_FAILED;
        }
    }
    return ZWB_LOOP_OK;
}

void zwb_loop_stop(void) {
    g_loop_stopping = 1;
    zwb_loop_wake();
}

int32_t zwb_loop_trigger(uint64_t user, uint32_t reason, uint32_t arg) {
    (void)user;
    HWND hwnd = g_msg_hwnd;
    if (!hwnd) return ZWB_LOOP_UNAVAILABLE;
    if (!PostMessageW(hwnd, ZWB_WM_TRIGGER, (WPARAM)reason, (LPARAM)arg)) return ZWB_LOOP_FAILED;
    return ZWB_LOOP_OK;
}

int32_t zwb_loop_trigger_any(uint32_t reason) {
    return zwb_loop_trigger(0, reason, 0);
}

void zwb_loop_arm_grace(uint32_t ms) {
    if (!zwb_is_main_thread() || !g_msg_hwnd) return;
    if (ms == 0) KillTimer(g_msg_hwnd, ZWB_TIMER_GRACE);
    else SetTimer(g_msg_hwnd, ZWB_TIMER_GRACE, ms, NULL);
}

int32_t zwb_loop_after(uint32_t ms) {
    if (!zwb_is_main_thread() || !g_msg_hwnd) return ZWB_LOOP_NOT_MAIN;
    if (!SetTimer(g_msg_hwnd, ZWB_TIMER_AFTER, ms > 0 ? ms : 1, NULL)) return ZWB_LOOP_FAILED;
    return ZWB_LOOP_OK;
}

void zwb_loop_after_cancel(void) {
    if (!zwb_is_main_thread() || !g_msg_hwnd) return;
    KillTimer(g_msg_hwnd, ZWB_TIMER_AFTER);
}

void zwb_loop_inspect_activity(int32_t active) {
    atomic_store_explicit(&g_inspect_activity, active != 0 ? 1 : 0, memory_order_release);
}

int32_t zwb_loop_inspect_activity_active(void) {
    return atomic_load_explicit(&g_inspect_activity, memory_order_acquire);
}

// ---- Waitable handle & process watchers ----

int32_t zwb_loop_watch_handle(uint32_t slot, uint64_t handle_val) {
    if (!zwb_is_main_thread()) return ZWB_WATCH_NOT_MAIN;
    if (!g_loop_running) return ZWB_WATCH_NO_LOOP;
    if (slot >= ZWB_WATCH_SLOTS || handle_val == 0) return ZWB_WATCH_BAD_TARGET;
    if (g_watch[slot].active) return ZWB_WATCH_BUSY;
    if (g_watch[slot].owns_handle && g_watch[slot].handle) {
        CloseHandle(g_watch[slot].handle);
    }
    g_watch[slot].handle = (HANDLE)(uintptr_t)handle_val;
    g_watch[slot].owns_handle = 0;
    g_watch[slot].active = 1;
    g_watch[slot].ready = 0;
    return ZWB_WATCH_OK;
}

int32_t zwb_loop_watch_proc(uint32_t slot, uint32_t pid) {
    if (!zwb_is_main_thread()) return ZWB_WATCH_NOT_MAIN;
    if (!g_loop_running) return ZWB_WATCH_NO_LOOP;
    if (slot >= ZWB_WATCH_SLOTS || pid == 0) return ZWB_WATCH_BAD_TARGET;
    if (g_watch[slot].active) return ZWB_WATCH_BUSY;
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return ZWB_WATCH_BAD_TARGET;
    if (g_watch[slot].owns_handle && g_watch[slot].handle) {
        CloseHandle(g_watch[slot].handle);
    }
    g_watch[slot].handle = h;
    g_watch[slot].owns_handle = 1;
    g_watch[slot].active = 1;
    g_watch[slot].ready = 0;
    return ZWB_WATCH_OK;
}

int32_t zwb_loop_watch_arm(uint32_t slot) {
    if (!zwb_is_main_thread()) return ZWB_WATCH_NOT_MAIN;
    if (slot >= ZWB_WATCH_SLOTS || !g_watch[slot].handle) return ZWB_WATCH_NOT_WATCHING;
    g_watch[slot].active = 1;
    g_watch[slot].ready = 0;
    return ZWB_WATCH_OK;
}

int32_t zwb_loop_watch_cancel_begin(uint32_t slot) {
    if (!zwb_is_main_thread()) return ZWB_WATCH_NOT_MAIN;
    if (slot >= ZWB_WATCH_SLOTS) return ZWB_WATCH_BAD_TARGET;
    g_watch[slot].active = 0;
    g_watch[slot].ready = 0;
    if (g_watch[slot].owns_handle && g_watch[slot].handle) {
        CloseHandle(g_watch[slot].handle);
    }
    g_watch[slot].handle = NULL;
    g_watch[slot].owns_handle = 0;
    return ZWB_WATCH_OK;
}

uint64_t zwb_loop_watch_cancel_wait(uint64_t slots) {
    if (!zwb_is_main_thread()) return 0;
    for (uint32_t i = 0; i < ZWB_WATCH_SLOTS; i++) {
        if ((slots & (1ULL << i)) != 0) {
            zwb_loop_watch_cancel_begin(i);
        }
    }
    return 0;
}

uint64_t zwb_loop_watch_ready_mask(void) {
    uint64_t mask = 0;
    for (uint32_t i = 0; i < ZWB_WATCH_SLOTS; i++) {
        if (g_watch[i].ready) mask |= (1ULL << i);
    }
    return mask;
}

int32_t zwb_loop_watch_take(uint32_t slot) {
    if (slot >= ZWB_WATCH_SLOTS) return 0;
    int r = g_watch[slot].ready;
    g_watch[slot].ready = 0;
    return r;
}

// ---- Main-thread dispatch ----

int32_t zwb_dispatch_async_main(uint64_t cb_fn, uint64_t user) {
    if (!cb_fn || !g_msg_hwnd) return ZWB_LOOP_FAILED;
    ZwbAsyncTask *t = (ZwbAsyncTask *)malloc(sizeof(*t));
    if (!t) return ZWB_LOOP_FAILED;
    t->fn = (zwb_fn_cb)(uintptr_t)cb_fn;
    t->user = (void *)(uintptr_t)user;
    t->done_event = NULL;
    atomic_init(&t->refs, 1);
    atomic_init(&t->canceled, 0);
    if (!PostMessageW(g_msg_hwnd, ZWB_WM_ASYNC_MAIN, 0, (LPARAM)t)) {
        free(t);
        return ZWB_LOOP_FAILED;
    }
    return ZWB_LOOP_OK;
}

int32_t zwb_run_on_main(uint64_t cb_fn, uint64_t user) {
    if (!cb_fn) return ZWB_LOOP_FAILED;
    if (zwb_is_main_thread()) {
        ((zwb_fn_cb)(uintptr_t)cb_fn)((void *)(uintptr_t)user);
        return ZWB_LOOP_OK;
    }
    if (!g_msg_hwnd) return ZWB_LOOP_UNAVAILABLE;
    HANDLE ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ev) return ZWB_LOOP_FAILED;
    // Heap-allocate refcounted task so timeout never causes stack or closed-HANDLE UAF.
    ZwbAsyncTask *t = (ZwbAsyncTask *)malloc(sizeof(*t));
    if (!t) {
        CloseHandle(ev);
        return ZWB_LOOP_FAILED;
    }
    t->fn = (zwb_fn_cb)(uintptr_t)cb_fn;
    t->user = (void *)(uintptr_t)user;
    t->done_event = ev;
    atomic_init(&t->refs, 2);
    atomic_init(&t->canceled, 0);
    if (!PostMessageW(g_msg_hwnd, ZWB_WM_ASYNC_MAIN, 0, (LPARAM)t)) {
        CloseHandle(ev);
        free(t);
        return ZWB_LOOP_FAILED;
    }
    DWORD rc = WaitForSingleObject(ev, g_main_wait_ms ? g_main_wait_ms : 5000);
    if (rc != WAIT_OBJECT_0) {
        atomic_store_explicit(&t->canceled, 1, memory_order_release);
    }
    async_task_release(t);
    return rc == WAIT_OBJECT_0 ? ZWB_LOOP_OK : ZW_TIMEOUT;
}

void zwb_main_wait_ms(uint32_t ms) {
    g_main_wait_ms = ms ? ms : 5000;
}

// ---- MainGuard watchdog thread ----

static void guard_ctx_release(ZwbGuardCtx *ctx) {
    if (!ctx) return;
    if (atomic_fetch_sub_explicit(&ctx->refs, 1, memory_order_acq_rel) == 1) {
        if (ctx->wake) CloseHandle(ctx->wake);
        free(ctx);
    }
}

static void guard_wake_watcher(ZwbGuardCtx *ctx) {
    if (!ctx) return;
    if (atomic_load_explicit(&ctx->sleeping, memory_order_seq_cst) && ctx->wake) {
        if (atomic_exchange_explicit(&ctx->sleeping, 0, memory_order_acq_rel) != 0) {
            SetEvent(ctx->wake);
        }
    }
}

static void guard_record_ended(uint64_t was, uint32_t elapsed_ms, int can_wake) {
    int wake = 0;
    uint32_t say = atomic_load_explicit(&g_guard_say, memory_order_relaxed);
    EnterCriticalSection(&g_guard_cs);
    int caught = (g_guard_pending_beat == was);
    if (caught) g_guard_pending_beat = 0;
    int n = snprintf(g_guard_last_text, sizeof(g_guard_last_text), "stall %u ms\nmain_thread_loop\n", elapsed_ms);
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof(g_guard_last_text)) n = (int)(sizeof(g_guard_last_text) - 1);
    g_guard_last_text[n] = '\0';
    g_guard_last_len = (size_t)n;
    if (!caught && say && can_wake) {
        g_guard_missed_ms = elapsed_ms;
        if (g_guard_missed_count < UINT32_MAX) g_guard_missed_count += 1u;
        atomic_store_explicit(&g_guard_has_unprinted, 1, memory_order_release);
        wake = 1;
    }
    uint32_t seq = atomic_load_explicit(&g_guard_stalls, memory_order_relaxed) + 1u;
    g_guard_last_seq = seq;
    g_guard_last_ms_val = elapsed_ms;
    atomic_store_explicit(&g_guard_last_ms, elapsed_ms, memory_order_release);
    atomic_store_explicit(&g_guard_stalls, seq, memory_order_release);
    LeaveCriticalSection(&g_guard_cs);
    if (wake && g_guard_ctx) {
        atomic_store_explicit(&g_guard_ctx->wake_once, 1, memory_order_seq_cst);
        guard_wake_watcher(g_guard_ctx);
    }
}

static void guard_ended(uint64_t was, uint64_t now, int can_wake) {
    uint32_t thresh = atomic_load_explicit(&g_guard_thresh_ms, memory_order_relaxed);
    if (!was || thresh == 0 || now <= was) return;
    uint32_t elapsed_ms = (uint32_t)((now - was) / 1000000ULL);
    if (elapsed_ms > atomic_load_explicit(&g_guard_longest_ms, memory_order_relaxed)) {
        atomic_store_explicit(&g_guard_longest_ms, elapsed_ms, memory_order_relaxed);
    }
    if (elapsed_ms >= thresh) guard_record_ended(was, elapsed_ms, can_wake);
}

void zwb_guard_beat(void) {
    if (atomic_load_explicit(&g_guard_thresh_ms, memory_order_relaxed) == 0) return;
    // Retire the previous stretch before reading the clock so a preemption cannot let the watcher report
    // a turn that main later records as short, nor count the same pause again inside the next turn.
    uint64_t was = atomic_exchange_explicit(&g_guard_beat_ns, 0, memory_order_seq_cst);
    uint64_t now = zwb_now_ns();
    atomic_store_explicit(&g_guard_beat_ns, now, memory_order_seq_cst);
    if (was) guard_ended(was, now, 1);
    guard_wake_watcher(g_guard_ctx);
}

void zwb_guard_rest(void) {
    if (atomic_load_explicit(&g_guard_thresh_ms, memory_order_relaxed) == 0) return;
    uint64_t was = atomic_exchange_explicit(&g_guard_beat_ns, 0, memory_order_seq_cst);
    if (was) guard_ended(was, zwb_now_ns(), 1);
}

static size_t guard_format_missed(char *buf, size_t cap, uint32_t ms, uint32_t count) {
    int n;
    if (count > 1u) {
        n = snprintf(buf, cap, "[zrowui main_guard] %u ms stall on main thread, and %u more before it\n",
                     ms, count - 1u);
    } else {
        n = snprintf(buf, cap, "[zrowui main_guard] %u ms stall on main thread\n", ms);
    }
    if (n < 0) return 0;
    if ((size_t)n >= cap) n = (int)(cap - 1);
    return (size_t)n;
}

static int guard_take_missed_locked(uint64_t gen, uint32_t *out_ms, uint32_t *out_count) {
    if (gen != g_guard_gen || g_guard_missed_count == 0u) return 0;
    *out_ms = g_guard_missed_ms;
    *out_count = g_guard_missed_count;
    g_guard_missed_ms = 0;
    g_guard_missed_count = 0;
    atomic_store_explicit(&g_guard_has_unprinted, 0, memory_order_release);
    return 1;
}

static void guard_flush_missed_stderr(ZwbGuardCtx *ctx) {
    if (!atomic_load_explicit(&g_guard_has_unprinted, memory_order_acquire)) return;
    uint32_t missed_ms = 0;
    uint32_t missed_count = 0;
    int got = 0;
    EnterCriticalSection(&g_guard_cs);
    if (atomic_load_explicit(&ctx->run, memory_order_acquire)) {
        got = guard_take_missed_locked(ctx->gen, &missed_ms, &missed_count);
    }
    LeaveCriticalSection(&g_guard_cs);
    if (got && ctx->say) {
        char buf[128];
        size_t n = guard_format_missed(buf, sizeof(buf), missed_ms, missed_count);
        if (n > 0) fputs(buf, stderr);
    }
}

static DWORD WINAPI guard_thread_proc(LPVOID param) {
    ZwbGuardCtx *ctx = (ZwbGuardCtx *)param;
    HANDLE wake = ctx->wake;
    int idle_ticks = 0;
    while (atomic_load_explicit(&ctx->run, memory_order_acquire)) {
        guard_flush_missed_stderr(ctx);
        if (!atomic_load_explicit(&ctx->run, memory_order_acquire)) break;
        uint32_t thresh = atomic_load_explicit(&g_guard_thresh_ms, memory_order_acquire);
        uint64_t beat = atomic_load_explicit(&g_guard_beat_ns, memory_order_acquire);
        if (thresh == 0 || beat == 0) {
            // Require two consecutive idle polls (~32ms) before entering deep INFINITE sleep
            // so 60-240Hz animated frames never trigger SetEvent syscalls on every frame wake.
            if (thresh == 0 || ++idle_ticks >= 2) {
                atomic_store_explicit(&ctx->sleeping, 1, memory_order_seq_cst);
                if (!atomic_load_explicit(&ctx->run, memory_order_acquire)) {
                    atomic_store_explicit(&ctx->sleeping, 0, memory_order_relaxed);
                    break;
                }
                if ((thresh != 0 && atomic_load_explicit(&g_guard_beat_ns, memory_order_seq_cst) != 0) ||
                    atomic_load_explicit(&ctx->wake_once, memory_order_seq_cst) != 0) {
                    atomic_store_explicit(&ctx->sleeping, 0, memory_order_relaxed);
                    atomic_store_explicit(&ctx->wake_once, 0, memory_order_relaxed);
                    idle_ticks = 0;
                    continue;
                }
                WaitForSingleObject(wake, INFINITE);
                atomic_store_explicit(&ctx->sleeping, 0, memory_order_release);
                atomic_store_explicit(&ctx->wake_once, 0, memory_order_relaxed);
                idle_ticks = 0;
                continue;
            }
            WaitForSingleObject(wake, 16);
            continue;
        }
        idle_ticks = 0;
        WaitForSingleObject(wake, 16);
        if (!atomic_load_explicit(&ctx->run, memory_order_acquire)) break;
        guard_flush_missed_stderr(ctx);
        if (!atomic_load_explicit(&ctx->run, memory_order_acquire)) break;
        thresh = atomic_load_explicit(&g_guard_thresh_ms, memory_order_acquire);
        if (thresh == 0) continue;
        beat = atomic_load_explicit(&g_guard_beat_ns, memory_order_acquire);
        if (beat == 0) continue;
        uint64_t now = zwb_now_ns();
        if (now <= beat) continue;
        uint32_t elapsed_ms = (uint32_t)((now - beat) / 1000000ULL);
        if (elapsed_ms >= thresh) {
            uint32_t missed_ms = 0;
            uint32_t missed_count = 0;
            int got_missed = 0;
            int live_print = 0;
            EnterCriticalSection(&g_guard_cs);
            if (ctx->gen == g_guard_gen && atomic_load_explicit(&ctx->run, memory_order_acquire)) {
                got_missed = guard_take_missed_locked(ctx->gen, &missed_ms, &missed_count);
                if (atomic_load_explicit(&g_guard_beat_ns, memory_order_acquire) == beat &&
                    g_guard_pending_beat != beat) {
                    g_guard_pending_beat = beat;
                    live_print = ctx->say != 0;
                }
            }
            LeaveCriticalSection(&g_guard_cs);
            if (got_missed && ctx->say) {
                char missed_buf[128];
                size_t missed_n = guard_format_missed(missed_buf, sizeof(missed_buf), missed_ms, missed_count);
                if (missed_n > 0 && fputs(missed_buf, stderr) == EOF) live_print = 0;
            }
            if (live_print && atomic_load_explicit(&ctx->run, memory_order_acquire)) {
                fprintf(stderr, "[zrowui main_guard] %u ms stall on main thread\n", elapsed_ms);
            }
        }
    }
    guard_ctx_release(ctx);
    return 0;
}

int32_t zwb_guard_start(uint32_t threshold_ms, uint32_t say) {
    if (!g_guard_cs_init) {
        InitializeCriticalSection(&g_guard_cs);
        g_guard_cs_init = 1;
    }
    if (g_guard_thread) return ZWB_LOOP_OK;
    ZwbGuardCtx *ctx = (ZwbGuardCtx *)calloc(1, sizeof(*ctx));
    if (!ctx) return ZWB_LOOP_FAILED;
    ctx->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ctx->wake) {
        free(ctx);
        return ZWB_LOOP_FAILED;
    }
    ctx->say = say;
    atomic_store_explicit(&ctx->run, 1, memory_order_relaxed);
    atomic_store_explicit(&ctx->sleeping, 0, memory_order_relaxed);
    atomic_store_explicit(&ctx->wake_once, 0, memory_order_relaxed);
    atomic_store_explicit(&ctx->refs, 2, memory_order_relaxed);
    EnterCriticalSection(&g_guard_cs);
    g_guard_gen += 1;
    ctx->gen = g_guard_gen;
    g_guard_pending_beat = 0;
    g_guard_last_seq = 0;
    g_guard_last_ms_val = 0;
    g_guard_last_text[0] = '\0';
    g_guard_last_len = 0;
    g_guard_missed_ms = 0;
    g_guard_missed_count = 0;
    LeaveCriticalSection(&g_guard_cs);
    g_guard_ctx = ctx;
    atomic_store_explicit(&g_guard_beat_ns, 0, memory_order_relaxed);
    atomic_store_explicit(&g_guard_say, say, memory_order_release);
    atomic_store_explicit(&g_guard_stalls, 0, memory_order_relaxed);
    atomic_store_explicit(&g_guard_longest_ms, 0, memory_order_relaxed);
    atomic_store_explicit(&g_guard_last_ms, 0, memory_order_relaxed);
    atomic_store_explicit(&g_guard_has_unprinted, 0, memory_order_relaxed);
    atomic_store_explicit(&g_guard_thresh_ms, threshold_ms > 0 ? threshold_ms : 100, memory_order_release);
    zwb_guard_beat();
    g_guard_thread = CreateThread(NULL, 0, guard_thread_proc, ctx, 0, NULL);
    if (!g_guard_thread) {
        g_guard_ctx = NULL;
        atomic_store_explicit(&g_guard_beat_ns, 0, memory_order_relaxed);
        atomic_store_explicit(&g_guard_thresh_ms, 0, memory_order_release);
        CloseHandle(ctx->wake);
        free(ctx);
        return ZWB_LOOP_FAILED;
    }
    return ZWB_LOOP_OK;
}

// With a stderr pipe that stays full, each restart after a timed-out stop leaves one blocked watcher thread behind until something reads the pipe.
int32_t zwb_guard_stop(void) {
    if (!g_guard_thread) return ZWB_LOOP_OK;
    // Close any running turn before waiting for the watcher so stopping wait time is never counted as a hang.
    uint64_t was = atomic_exchange_explicit(&g_guard_beat_ns, 0, memory_order_seq_cst);
    if (was) guard_ended(was, zwb_now_ns(), 0);
    atomic_store_explicit(&g_guard_thresh_ms, 0, memory_order_release);
    HANDLE th = g_guard_thread;
    ZwbGuardCtx *ctx = g_guard_ctx;
    g_guard_thread = NULL;
    g_guard_ctx = NULL;
    atomic_store_explicit(&ctx->run, 0, memory_order_release);
    if (ctx->wake) SetEvent(ctx->wake);
    DWORD wr = WaitForSingleObject(th, 2000);
    CloseHandle(th);
    guard_ctx_release(ctx);
    return wr == WAIT_OBJECT_0 ? ZWB_LOOP_OK : ZW_TIMEOUT;
}

void zwb_guard_seen(uint32_t *stalls, uint32_t *longest_ms) {
    if (stalls) *stalls = atomic_load_explicit(&g_guard_stalls, memory_order_acquire);
    if (longest_ms) *longest_ms = atomic_load_explicit(&g_guard_longest_ms, memory_order_acquire);
}

uint32_t zwb_guard_last_ms(void) {
    return atomic_load_explicit(&g_guard_last_ms, memory_order_acquire);
}

uint64_t zwb_guard_last(uint8_t *out, size_t cap) {
    if (!g_guard_cs_init || !out || cap == 0) return 0;
    EnterCriticalSection(&g_guard_cs);
    size_t n = g_guard_last_len < cap ? g_guard_last_len : cap;
    if (n > 0) memcpy(out, g_guard_last_text, n);
    LeaveCriticalSection(&g_guard_cs);
    return (uint64_t)n;
}

int32_t zwb_guard_take_last(uint32_t after_seq, uint32_t *out_seq, uint32_t *out_ms, uint8_t *out, size_t cap, uint64_t *out_len) {
    if (!g_guard_cs_init) return 0;
    if (atomic_load_explicit(&g_guard_stalls, memory_order_acquire) == after_seq) return 0;
    EnterCriticalSection(&g_guard_cs);
    if (g_guard_last_seq == after_seq) {
        LeaveCriticalSection(&g_guard_cs);
        return 0;
    }
    uint32_t seq = g_guard_last_seq;
    uint32_t ms = g_guard_last_ms_val;
    size_t n = g_guard_last_len < cap ? g_guard_last_len : cap;
    if (out && n > 0) memcpy(out, g_guard_last_text, n);
    LeaveCriticalSection(&g_guard_cs);
    if (out_seq) *out_seq = seq;
    if (out_ms) *out_ms = ms;
    if (out_len) *out_len = (uint64_t)n;
    return 1;
}

// ---- App lifecycle & single-instance ----

int32_t zwb_app_delegate_install(void) {
    record_main_thread();
    ensure_msg_window();
    g_delegate_installed = 1;
    return 0;
}

void zwb_app_delegate_uninstall(void) {
    g_delegate_installed = 0;
    g_term_pending = 0;
    g_quit_repeat = 0;
    while (g_life_count > 0) {
        free(g_life_ev[g_life_head].bytes);
        g_life_ev[g_life_head].bytes = NULL;
        g_life_head = (g_life_head + 1) % ZWB_LIFE_CAP;
        g_life_count--;
    }
}

int32_t zwb_app_lifecycle_poll(uint32_t *out_words, size_t words_len, uint8_t *out_bytes, size_t bytes_cap, uint32_t *out_bytes_len) {
    if (g_life_count == 0 || !out_words || words_len < 4) return 0;
    ZwbLifeEv ev = g_life_ev[g_life_head];
    g_life_ev[g_life_head].bytes = NULL;
    g_life_head = (g_life_head + 1) % ZWB_LIFE_CAP;
    g_life_count--;
    out_words[0] = ev.kind;
    out_words[1] = ev.a;
    out_words[2] = ev.b;
    out_words[3] = ev.c;
    if (out_bytes_len) *out_bytes_len = ev.len;
    if (ev.bytes && ev.len > 0 && out_bytes && bytes_cap > 0) {
        size_t n = ev.len < bytes_cap ? ev.len : bytes_cap;
        memcpy(out_bytes, ev.bytes, n);
    }
    free(ev.bytes);
    return 1;
}

int32_t zwb_app_event_poll(uint32_t *out_words, size_t words_len) {
    if (g_app_ev_count == 0 || !out_words || words_len < 3) return 0;
    ZwbAppEv ev = g_app_ev[g_app_ev_head];
    g_app_ev_head = (g_app_ev_head + 1) % ZWB_EV_CAP;
    g_app_ev_count--;
    out_words[0] = ev.kind;
    out_words[1] = ev.a;
    out_words[2] = ev.b;
    return 1;
}

void zwb_app_activate_front(void) {
    HWND hwnd = zwb_win_primary_hwnd();
    if (!hwnd) return;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
}

int32_t zwb_app_termination_pending(void) {
    return g_term_pending;
}

int32_t zwb_app_reply_terminate(int32_t accept) {
    g_term_pending = 0;
    if (accept) {
        g_loop_stopping = 1;
        zwb_loop_wake();
    } else {
        g_quit_repeat = 0;
    }
    return 0;
}

int32_t zwb_app_finalize_termination(void) {
    g_term_pending = 0;
    g_loop_stopping = 1;
    zwb_loop_wake();
    return 0;
}

int32_t zwb_app_quit_is_repeat(void) {
    return g_quit_repeat;
}

int32_t zwb_single_instance_claim(const uint8_t *name, size_t len) {
    wchar_t cls[128];
    wchar_t mutex_name[192];
    if (!format_single_class(name, len, cls, mutex_name)) return -1;
    wcsncpy(g_single_class, cls, 127);
    g_single_class[127] = L'\0';
    HANDLE m = CreateMutexW(NULL, TRUE, mutex_name);
    if (!m) return -1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(m);
        return 1; // Another instance owns it.
    }
    if (g_single_mutex) CloseHandle(g_single_mutex);
    g_single_mutex = m;
    ensure_msg_window();
    return 0;
}

int32_t zwb_single_instance_send(const uint8_t *name, size_t name_len, const uint8_t *payload, size_t payload_len) {
    wchar_t cls[128];
    if (!format_single_class(name, name_len, cls, NULL)) return -1;
    if (!payload || payload_len == 0) return -1;
    HWND target = FindWindowW(cls, NULL);
    if (!target) return ZWB_ZOS_NOT_FOUND;
    COPYDATASTRUCT cds;
    cds.dwData = 4; // OpenUrls / deep-link
    cds.cbData = (DWORD)payload_len;
    cds.lpData = (PVOID)payload;
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(target, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 2000, &result)) {
        return -1;
    }
    return 0;
}
