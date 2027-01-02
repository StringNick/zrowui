#include "win_internal.h"
#include "win_bridge.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <math.h>

// Safe DWM attribute constants across Win10/Win11 SDK versions.
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#define ZWB_DWMWA_DARK_MODE_OLD 19
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_CAPTION_BUTTON_BOUNDS
#define DWMWA_CAPTION_BUTTON_BOUNDS 5
#endif

enum {
    ZWB_DWMWCP_DONOTROUND = 1,
    ZWB_DWMWCP_ROUND = 2,
    ZWB_DWMSBT_NONE = 1,
    ZWB_DWMSBT_MAINWINDOW = 2,     // Mica
    ZWB_DWMSBT_TRANSIENTWINDOW = 3,// Acrylic
    ZWB_DWMSBT_TABBEDWINDOW = 4,   // Tabbed Mica
};

typedef BOOL (WINAPI *pfn_SetProcessDpiAwarenessContext)(HANDLE);
typedef UINT (WINAPI *pfn_GetDpiForWindow)(HWND);
typedef int  (WINAPI *pfn_GetSystemMetricsForDpi)(int, UINT);
typedef BOOL (WINAPI *pfn_AdjustWindowRectExForDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);
typedef HRESULT (WINAPI *pfn_GetDpiForMonitor)(HMONITOR, int, UINT *, UINT *);
typedef HRESULT (WINAPI *pfn_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
typedef HRESULT (WINAPI *pfn_DwmGetWindowAttribute)(HWND, DWORD, PVOID, DWORD);
typedef HRESULT (WINAPI *pfn_DwmExtendFrameIntoClientArea)(HWND, const MARGINS *);
typedef HRESULT (WINAPI *pfn_DwmFlush)(void);
typedef LONG (WINAPI *pfn_RtlGetVersion)(OSVERSIONINFOW *);

static pfn_SetProcessDpiAwarenessContext g_set_dpi_ctx = NULL;
static pfn_GetDpiForWindow g_get_dpi_win = NULL;
static pfn_GetSystemMetricsForDpi g_get_metrics_dpi = NULL;
static pfn_AdjustWindowRectExForDpi g_adjust_dpi = NULL;
static pfn_GetDpiForMonitor g_get_dpi_mon = NULL;
static pfn_DwmSetWindowAttribute g_dwm_set_attr = NULL;
static pfn_DwmGetWindowAttribute g_dwm_get_attr = NULL;
static pfn_DwmExtendFrameIntoClientArea g_dwm_extend = NULL;
static pfn_DwmFlush g_dwm_flush = NULL;
static int g_is_win11 = 0;
static INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;
static INIT_ONCE g_shcore_once = INIT_ONCE_STATIC_INIT;
static int g_dnd_pending = 0;

static ZwbWin g_wins[ZW_MAX_WINDOWS];
static uint32_t g_gens[ZW_MAX_WINDOWS];
static _Atomic uint64_t g_live_ids[ZW_MAX_WINDOWS];
static int g_win_class_reg = 0;
static const wchar_t *kWinClassName = L"ZrowuiWindowClass";

static HANDLE g_vsync_thread = NULL;
static HANDLE g_vsync_wake = NULL;
static _Atomic int32_t g_vsync_run = 0;

static BOOL CALLBACK win_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        g_set_dpi_ctx = (pfn_SetProcessDpiAwarenessContext)(void *)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        g_get_dpi_win = (pfn_GetDpiForWindow)(void *)GetProcAddress(user32, "GetDpiForWindow");
        g_get_metrics_dpi = (pfn_GetSystemMetricsForDpi)(void *)GetProcAddress(user32, "GetSystemMetricsForDpi");
        g_adjust_dpi = (pfn_AdjustWindowRectExForDpi)(void *)GetProcAddress(user32, "AdjustWindowRectExForDpi");
        if (g_set_dpi_ctx) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (DPI_AWARENESS_CONTEXT)-4
            g_set_dpi_ctx((HANDLE)(intptr_t)-4);
        }
    }
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm) {
        g_dwm_set_attr = (pfn_DwmSetWindowAttribute)(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
        g_dwm_get_attr = (pfn_DwmGetWindowAttribute)(void *)GetProcAddress(dwm, "DwmGetWindowAttribute");
        g_dwm_extend = (pfn_DwmExtendFrameIntoClientArea)(void *)GetProcAddress(dwm, "DwmExtendFrameIntoClientArea");
        g_dwm_flush = (pfn_DwmFlush)(void *)GetProcAddress(dwm, "DwmFlush");
    }
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        pfn_RtlGetVersion rtl_ver = (pfn_RtlGetVersion)(void *)GetProcAddress(ntdll, "RtlGetVersion");
        if (rtl_ver) {
            OSVERSIONINFOW vi;
            memset(&vi, 0, sizeof(vi));
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (rtl_ver(&vi) == 0 && (vi.dwMajorVersion > 10 || (vi.dwMajorVersion == 10 && vi.dwBuildNumber >= 22000))) {
                g_is_win11 = 1;
            }
        }
    }
    return TRUE;
}

static BOOL CALLBACK shcore_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        g_get_dpi_mon = (pfn_GetDpiForMonitor)(void *)GetProcAddress(shcore, "GetDpiForMonitor");
    }
    return TRUE;
}

static void ensure_shcore(void) {
    InitOnceExecuteOnce(&g_shcore_once, shcore_init_cb, NULL, NULL);
}

static void ensure_init(void) {
    InitOnceExecuteOnce(&g_init_once, win_init_cb, NULL, NULL);
}

int zwb_win_is_win11(void) {
    ensure_init();
    return g_is_win11;
}

void zwb_win_get_dpi_and_scale(HWND hwnd, UINT *out_dpi, float *out_scale) {
    ensure_init();
    UINT dpi = 96;
    if (hwnd && g_get_dpi_win) {
        UINT d = g_get_dpi_win(hwnd);
        if (d > 0) dpi = d;
    } else if (hwnd) {
        ensure_shcore();
        if (g_get_dpi_mon) {
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
            UINT dx = 96, dy = 96;
            if (mon && SUCCEEDED(g_get_dpi_mon(mon, 0, &dx, &dy)) && dx > 0) dpi = dx;
        }
    } else {
        HDC dc = GetDC(NULL);
        if (dc) {
            int dx = GetDeviceCaps(dc, LOGPIXELSX);
            if (dx > 0) dpi = (UINT)dx;
            ReleaseDC(NULL, dc);
        }
    }
    if (out_dpi) *out_dpi = dpi;
    if (out_scale) *out_scale = (float)dpi / 96.0f;
}

static int metric_for_dpi(int index, UINT dpi) {
    if (g_get_metrics_dpi) return g_get_metrics_dpi(index, dpi);
    return GetSystemMetrics(index);
}

// From the content to the whole window, with the frame as wide as it is at `scale`.
static void add_frame(RECT *r, DWORD ws, DWORD ex, float scale) {
    if (!g_adjust_dpi || !g_adjust_dpi(r, ws, FALSE, ex, (UINT)lroundf(scale * 96.0f))) AdjustWindowRectEx(r, ws, FALSE, ex);
}

static uint64_t make_id(uint32_t gen, uint32_t slot) {
    return ((uint64_t)gen << 32) | (uint64_t)slot;
}

int32_t zwb_win_slot_acquire(uint64_t *out_id) {
    if (!out_id) return ZW_FAILED;
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (atomic_load_explicit(&g_live_ids[i], memory_order_acquire) == 0) {
            uint32_t gen = g_gens[i] + 1;
            if (gen == 0) gen = 1;
            g_gens[i] = gen;
            uint64_t id = make_id(gen, i);
            atomic_store_explicit(&g_live_ids[i], id, memory_order_release);
            *out_id = id;
            return ZW_OK;
        }
    }
    return ZW_FULL;
}

void zwb_win_slot_release(uint64_t id) {
    uint32_t slot = (uint32_t)(id & 0xFFFFFFFFu);
    if (slot >= ZW_MAX_WINDOWS || id == 0) return;
    uint64_t expected = id;
    atomic_compare_exchange_strong(&g_live_ids[slot], &expected, 0);
}

int32_t zwb_win_slot_live(uint64_t id) {
    uint32_t slot = (uint32_t)(id & 0xFFFFFFFFu);
    if (slot >= ZW_MAX_WINDOWS || id == 0) return 0;
    return atomic_load_explicit(&g_live_ids[slot], memory_order_acquire) == id;
}

ZwbWin *zwb_win_lookup(zw_id id) {
    uint32_t slot = (uint32_t)(id & 0xFFFFFFFFu);
    if (slot >= ZW_MAX_WINDOWS || id == 0) return NULL;
    if (atomic_load_explicit(&g_live_ids[slot], memory_order_acquire) != id) return NULL;
    return g_wins[slot].alive && g_wins[slot].id == id ? &g_wins[slot] : NULL;
}

ZwbWin *zwb_win_from_hwnd(HWND hwnd) {
    if (!hwnd) return NULL;
    ZwbWin *w = (ZwbWin *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (w && w->alive && w->hwnd == hwnd) return w;
    return NULL;
}

HWND zwb_win_primary_hwnd(void) {
    HWND fg = GetForegroundWindow();
    if (fg && zwb_win_from_hwnd(fg)) return fg;
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (g_wins[i].alive && g_wins[i].shown && !g_wins[i].hidden && g_wins[i].hwnd) {
            return g_wins[i].hwnd;
        }
    }
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (g_wins[i].alive && g_wins[i].hwnd) return g_wins[i].hwnd;
    }
    return NULL;
}

static _Atomic int32_t g_vsync_pending = 0;

void zwb_win_vsync_clear(void) {
    atomic_store_explicit(&g_vsync_pending, 0, memory_order_release);
}

int zwb_win_any_unpaused(void) {
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (atomic_load_explicit(&g_live_ids[i], memory_order_acquire) != 0 &&
            g_wins[i].alive && g_wins[i].shown && !g_wins[i].hidden && !g_wins[i].paused) return 1;
    }
    return 0;
}

static DWORD WINAPI vsync_thread_proc(LPVOID param) {
    (void)param;
    while (atomic_load_explicit(&g_vsync_run, memory_order_acquire)) {
        if (!zwb_win_any_unpaused()) {
            WaitForSingleObject(g_vsync_wake, INFINITE);
            continue;
        }
        if (g_dwm_flush) {
            if (FAILED(g_dwm_flush())) Sleep(16);
        } else {
            Sleep(16);
        }
        HWND msg = zwb_msg_window();
        if (msg && zwb_win_any_unpaused()) {
            // Coalesce pending vsync messages so stalls cannot overflow the Win32 message queue.
            if (atomic_exchange_explicit(&g_vsync_pending, 1, memory_order_acq_rel) == 0) {
                if (!PostMessageW(msg, ZWB_WM_VSYNC, 0, 0)) {
                    atomic_store_explicit(&g_vsync_pending, 0, memory_order_release);
                }
            }
        }
    }
    return 0;
}

void zwb_win_refresh_vsync_thread(void) {
    ensure_init();
    if (zwb_win_any_unpaused()) {
        if (!g_vsync_wake) g_vsync_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!g_vsync_thread && g_vsync_wake) {
            atomic_store_explicit(&g_vsync_run, 1, memory_order_release);
            g_vsync_thread = CreateThread(NULL, 0, vsync_thread_proc, NULL, 0, NULL);
        } else if (g_vsync_wake) {
            SetEvent(g_vsync_wake);
        }
    }
}

static void apply_dwm_attrs(ZwbWin *w) {
    ensure_init();
    if (!w || !w->hwnd) return;
    if (g_dwm_set_attr) {
        BOOL dark = FALSE;
        if (w->appearance == 2u) dark = TRUE;
        else if (w->appearance == 0u) {
            DWORD light = 1, sz = sizeof(light);
            if (RegGetValueW(HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                    L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &sz) == ERROR_SUCCESS) {
                dark = (light == 0);
            }
        }
        if (FAILED(g_dwm_set_attr(w->hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark)))) {
            g_dwm_set_attr(w->hwnd, ZWB_DWMWA_DARK_MODE_OLD, &dark, sizeof(dark));
        }

        int round_pref = ((w->style & ZWB_STYLE_TITLED) && !w->fullscreen)
            ? ZWB_DWMWCP_ROUND : ZWB_DWMWCP_DONOTROUND;
        g_dwm_set_attr(w->hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &round_pref, sizeof(round_pref));

        int backdrop = ZWB_DWMSBT_NONE;
        if (w->style & ZWB_STYLE_VIBRANCY) {
            switch (w->vibrancy) {
                case 0: backdrop = ZWB_DWMSBT_MAINWINDOW; break;
                case 1:
                case 2:
                case 4: backdrop = ZWB_DWMSBT_TRANSIENTWINDOW; break;
                case 3: backdrop = ZWB_DWMSBT_TABBEDWINDOW; break;
                default: backdrop = ZWB_DWMSBT_MAINWINDOW; break;
            }
        }
        if ((w->style & ZWB_STYLE_VIBRANCY) != 0 || w->dwm_has_backdrop) {
            g_dwm_set_attr(w->hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
            w->dwm_has_backdrop = (backdrop != ZWB_DWMSBT_NONE);
        }
    }

    if (g_dwm_extend) {
        MARGINS m = {0, 0, 0, 0};
        if ((w->style & (ZWB_STYLE_VIBRANCY | ZWB_STYLE_TRANSPARENT)) != 0) {
            m.cxLeftWidth = -1;
            m.cxRightWidth = -1;
            m.cyTopHeight = -1;
            m.cyBottomHeight = -1;
        } else if ((w->style & ZWB_STYLE_FULLSIZE) || (w->style & ZWB_STYLE_SHADOW)) {
            m.cyBottomHeight = 1;
        }
        int want_ext = (m.cxLeftWidth | m.cxRightWidth | m.cyTopHeight | m.cyBottomHeight) != 0;
        if (want_ext || w->dwm_extended) {
            g_dwm_extend(w->hwnd, &m);
            w->dwm_extended = want_ext;
        }
    }

    w->corner_radius = (g_is_win11 && (w->style & ZWB_STYLE_TITLED) && !w->fullscreen) ? 8.0f : 0.0f;
}

static void compute_styles(uint32_t style, DWORD *out_ws, DWORD *out_ex) {
    DWORD ws = WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    DWORD ex = WS_EX_APPWINDOW;
    if (style & ZWB_STYLE_PANEL) {
        ws |= WS_POPUP;
        ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        if (!(style & ZWB_STYLE_FOCUSABLE)) ex |= WS_EX_NOACTIVATE;
    } else if (style == 0 || !(style & ZWB_STYLE_TITLED)) {
        ws |= WS_POPUP;
        if (style & ZWB_STYLE_RESIZABLE) ws |= WS_THICKFRAME;
    } else {
        ws |= WS_OVERLAPPED;
        if (style & ZWB_STYLE_TITLED) ws |= WS_CAPTION;
        if (style & ZWB_STYLE_CLOSABLE) ws |= WS_SYSMENU;
        if (style & ZWB_STYLE_MINI) ws |= WS_MINIMIZEBOX;
        if (style & ZWB_STYLE_RESIZABLE) ws |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
    }
    if (style & ZWB_STYLE_TRANSPARENT) ex |= WS_EX_NOREDIRECTIONBITMAP;
    *out_ws = ws;
    *out_ex = ex;
}

void zwb_win_compute_chrome(ZwbWin *w, zw_chrome *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!w || !w->hwnd || !w->alive) return;
    UINT dpi = 96;
    float scale = 1.0f;
    zwb_win_get_dpi_and_scale(w->hwnd, &dpi, &scale);

    int titled = (w->style & ZWB_STYLE_TITLED) != 0;
    int fullsize = (w->style & ZWB_STYLE_FULLSIZE) != 0;
    if (!titled || w->fullscreen) {
        w->titlebar_h = 0.0f;
        return;
    }
    int cap_px = metric_for_dpi(SM_CYCAPTION, dpi) + metric_for_dpi(SM_CYFRAME, dpi) + metric_for_dpi(SM_CXPADDEDBORDER, dpi);
    float tb_h = fullsize ? 32.0f : ((float)cap_px / scale);
    w->titlebar_h = tb_h;
    out->titlebar = tb_h;

    RECT wr, cr;
    GetWindowRect(w->hwnd, &wr);
    GetClientRect(w->hwnd, &cr);
    float win_w = (float)(wr.right - wr.left) / scale;
    RECT btn;
    if (g_dwm_get_attr && SUCCEEDED(g_dwm_get_attr(w->hwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &btn, sizeof(btn))) &&
        btn.right > btn.left && btn.bottom > btn.top) {
        out->x = (float)btn.left / scale;
        out->y = (float)btn.top / scale;
        out->w = (float)(btn.right - btn.left) / scale;
        out->h = (float)(btn.bottom - btn.top) / scale;
        out->flags = ZW_CHROME_BUTTONS_VISIBLE;
    } else if ((w->style & (ZWB_STYLE_CLOSABLE | ZWB_STYLE_MINI | ZWB_STYLE_RESIZABLE)) != 0) {
        float bw = 46.0f * 3.0f;
        out->x = win_w > bw ? (win_w - bw) : 0.0f;
        out->y = 0.0f;
        out->w = bw;
        out->h = tb_h;
        out->flags = ZW_CHROME_BUTTONS_VISIBLE;
    }
}

void zwb_win_apply_cursor(ZwbWin *w) {
    LPCTSTR idc = IDC_ARROW;
    int kind = w ? w->cursor_kind : 0;
    switch (kind) {
        case 1: idc = IDC_IBEAM; break;
        case 2: idc = IDC_HAND; break;
        case 3: idc = IDC_CROSS; break;
        case 4: idc = IDC_NO; break;
        case 5: idc = IDC_HAND; break;
        case 6: idc = IDC_SIZEALL; break;
        case 7: idc = IDC_SIZEWE; break;
        case 8: idc = IDC_SIZENS; break;
        case 9: idc = IDC_SIZEWE; break;
        case 10: idc = IDC_SIZEWE; break;
        case 11: idc = IDC_SIZENS; break;
        case 12: idc = IDC_SIZENS; break;
        default: idc = IDC_ARROW; break;
    }
    SetCursor(LoadCursorW(NULL, idc));
}

void zwb_win_emit_frame(ZwbWin *w, int is_timer) {
    if (!w || !w->alive || !w->ready || w->hidden || w->paused || !w->host.on_frame) return;
    uint64_t now = zwb_now_ns();
    w->tick_enter_ns = now;
    w->tick_period_ns = 16666667ULL;
    w->tick_target_ns = now + w->tick_period_ns;
    w->tick_is_timer = is_timer;
    w->last_frame_ns = now;
    w->host.on_frame(w->host.user);
    w->tick_enter_ns = 0;
    w->tick_target_ns = 0;
    w->tick_is_timer = 0;
}

void zwb_win_dispatch_vsync(void) {
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        ZwbWin *w = &g_wins[i];
        if (w->alive && w->shown && !w->hidden && !w->paused && w->ready) {
            zwb_win_emit_frame(w, 0);
        }
    }
}

void zwb_win_emit_state(ZwbWin *w) {
    if (!w || !w->alive || !w->host.on_state) return;
    w->host.on_state(w->host.user);
}

int zwb_win_is_key_internal(ZwbWin *w) {
    if (!w || !w->alive || !w->hwnd) return 0;
    return GetActiveWindow() == w->hwnd || GetForegroundWindow() == w->hwnd;
}

void zwb_win_request_close_internal(ZwbWin *w) {
    if (!w || !w->alive || w->hidden || !w->ready) return;
    if (w->host.on_close) w->host.on_close(w->host.user);
}

void zwb_win_bring_all_front(void) {
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (g_wins[i].alive && g_wins[i].shown && !g_wins[i].hidden && g_wins[i].hwnd) {
            SetWindowPos(g_wins[i].hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
}

void zwb_win_get_monitor_work_area(HWND hwnd, RECT *out_work, float *out_scale, uint32_t *out_id) {
    HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY)
                        : MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, (MONITORINFO *)&mi)) {
        if (out_work) *out_work = mi.rcWork;
    } else if (out_work) {
        out_work->left = 0; out_work->top = 0;
        out_work->right = GetSystemMetrics(SM_CXSCREEN);
        out_work->bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    UINT dpi = 96;
    float scale = 1.0f;
    if (mon && g_get_dpi_mon) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(g_get_dpi_mon(mon, 0, &dx, &dy)) && dx > 0) dpi = dx;
        scale = (float)dpi / 96.0f;
    } else {
        zwb_win_get_dpi_and_scale(hwnd, &dpi, &scale);
    }
    if (out_scale) *out_scale = scale;
    if (out_id) *out_id = (uint32_t)(uintptr_t)mon;
}

void zwb_win_set_fullscreen_internal(ZwbWin *w, int enter) {
    if (!w || !w->alive || !w->hwnd) return;
    if (enter == w->fullscreen) return;
    if (enter) {
        w->saved_style = (DWORD)GetWindowLongPtrW(w->hwnd, GWL_STYLE);
        w->saved_ex_style = (DWORD)GetWindowLongPtrW(w->hwnd, GWL_EXSTYLE);
        w->saved_placement.length = sizeof(WINDOWPLACEMENT);
        w->has_saved_placement = GetWindowPlacement(w->hwnd, &w->saved_placement);
        HMONITOR mon = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            SetWindowLongPtrW(w->hwnd, GWL_STYLE, (LONG_PTR)(w->saved_style & ~(WS_OVERLAPPEDWINDOW | WS_CAPTION | WS_THICKFRAME)));
            w->fullscreen = 1;
            apply_dwm_attrs(w);
            SetWindowPos(w->hwnd, HWND_TOP,
                mi.rcMonitor.left, mi.rcMonitor.top,
                mi.rcMonitor.right - mi.rcMonitor.left,
                mi.rcMonitor.bottom - mi.rcMonitor.top,
                SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        w->fullscreen = 0;
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, (LONG_PTR)w->saved_style);
        SetWindowLongPtrW(w->hwnd, GWL_EXSTYLE, (LONG_PTR)w->saved_ex_style);
        apply_dwm_attrs(w);
        if (w->has_saved_placement) SetWindowPlacement(w->hwnd, &w->saved_placement);
        SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    zwb_win_emit_state(w);
}

static void blit_boot_dib_dc(HWND hwnd, HDC dc, const uint8_t *bgra, uint32_t w, uint32_t h) {
    if (!dc || !bgra || w == 0u || h == 0u) return;
    RECT cr;
    if (!GetClientRect(hwnd, &cr)) return;
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    if (cw <= 0 || ch <= 0) return;
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = (LONG)w;
    bmi.bmiHeader.biHeight = -(LONG)h; // top-down 32bpp BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    if ((uint32_t)cw == w && (uint32_t)ch == h) {
        SetDIBitsToDevice(dc, 0, 0, w, h, 0, 0, 0, h, bgra, &bmi, DIB_RGB_COLORS);
    } else {
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, 0, 0, cw, ch, 0, 0, (int)w, (int)h, bgra, &bmi, DIB_RGB_COLORS, SRCCOPY);
    }
}

static LRESULT CALLBACK win_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        ZwbWin *w = (ZwbWin *)cs->lpCreateParams;
        if (w) {
            w->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);  // it keeps the title
    }
    ZwbWin *w = zwb_win_from_hwnd(hwnd);
    if (!w) return DefWindowProcW(hwnd, msg, wp, lp);

    LRESULT sub_out = 0;
    if (msg == WM_GETOBJECT && zwb_ax_handle_getobject(w, wp, lp, &sub_out)) return sub_out;
    if (zwb_input_handle_msg(w, msg, wp, lp, &sub_out)) return sub_out;

    switch (msg) {
        case WM_NCCALCSIZE: {
            if (wp && (w->style & ZWB_STYLE_FULLSIZE) && !w->fullscreen) {
                NCCALCSIZE_PARAMS *ncp = (NCCALCSIZE_PARAMS *)lp;
                if (IsZoomed(hwnd)) {
                    UINT dpi = 96;
                    zwb_win_get_dpi_and_scale(hwnd, &dpi, NULL);
                    int pad = metric_for_dpi(SM_CXSIZEFRAME, dpi) + metric_for_dpi(SM_CXPADDEDBORDER, dpi);
                    ncp->rgrc[0].left += pad;
                    ncp->rgrc[0].top += pad;
                    ncp->rgrc[0].right -= pad;
                    ncp->rgrc[0].bottom -= pad;
                }
                return 0;
            }
            break;
        }
        case WM_NCHITTEST: {
            if ((w->style & ZWB_STYLE_FULLSIZE) && !w->fullscreen) {
                POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                RECT wr;
                GetWindowRect(hwnd, &wr);
                UINT dpi = 96;
                float scale = 1.0f;
                zwb_win_get_dpi_and_scale(hwnd, &dpi, &scale);
                int border = metric_for_dpi(SM_CXSIZEFRAME, dpi) + metric_for_dpi(SM_CXPADDEDBORDER, dpi);
                if (!IsZoomed(hwnd) && (w->style & ZWB_STYLE_RESIZABLE)) {
                    int on_l = pt.x < wr.left + border;
                    int on_r = pt.x >= wr.right - border;
                    int on_t = pt.y < wr.top + border;
                    int on_b = pt.y >= wr.bottom - border;
                    if (on_t && on_l) return HTTOPLEFT;
                    if (on_t && on_r) return HTTOPRIGHT;
                    if (on_b && on_l) return HTBOTTOMLEFT;
                    if (on_b && on_r) return HTBOTTOMRIGHT;
                    if (on_l) return HTLEFT;
                    if (on_r) return HTRIGHT;
                    if (on_t) return HTTOP;
                    if (on_b) return HTBOTTOM;
                }
                float lx = (float)(pt.x - wr.left) / scale;
                float ly = (float)(pt.y - wr.top) / scale;
                zw_chrome ch;
                zwb_win_compute_chrome(w, &ch);
                if (ly >= 0.0f && ly < ch.titlebar) {
                    if ((ch.flags & ZW_CHROME_BUTTONS_VISIBLE) &&
                        lx >= ch.x && lx < ch.x + ch.w && ly >= ch.y && ly < ch.y + ch.h) {
                        return HTCLIENT;
                    }
                    // What is up there is the app's: it hands over the presses on empty ground itself (zwb_win_drag_event).
                    if (w->host.window_drag && w->host.window_drag(w->host.user, lx, ly)) {
                        return HTCAPTION;
                    }
                }
                return HTCLIENT;
            }
            break;
        }
        // From here on Windows waits in a loop of its own.
        case WM_ENTERSIZEMOVE:
        case WM_ENTERMENULOOP:
            zwb_loop_wake();  // that loop does not know how long the app wants to sleep: the app says it again
            // fallthrough
        case WM_NCLBUTTONDOWN:
            zwb_guard_rest();
            break;
        case WM_QUERYENDSESSION:
        case WM_ENDSESSION:
            return zwb_session(hwnd, msg, wp);
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            if (w->boot_bgra && w->boot_w > 0u && w->boot_h > 0u && dc) {
                blit_boot_dib_dc(hwnd, dc, w->boot_bgra, w->boot_w, w->boot_h);
            } else if (!w->ready && dc) {
                uint32_t rgb = w->bg_rgb;
                COLORREF cr = RGB(rgb & 0xFFu, (rgb >> 8) & 0xFFu, (rgb >> 16) & 0xFFu);
                HBRUSH br = CreateSolidBrush(cr);
                FillRect(dc, &ps.rcPaint, br);
                DeleteObject(br);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE: {
            RECT cr;
            GetClientRect(hwnd, &cr);
            uint32_t wpx = (uint32_t)(cr.right > cr.left ? cr.right - cr.left : 1);
            uint32_t hpx = (uint32_t)(cr.bottom > cr.top ? cr.bottom - cr.top : 1);
            UINT dpi = 96;
            float scale = 1.0f;
            zwb_win_get_dpi_and_scale(hwnd, &dpi, &scale);
            w->scale = scale;
            if (w->host.on_resize) w->host.on_resize(w->host.user, wpx, hpx, scale, 0);
            zwb_win_emit_state(w);
            return 0;
        }
        case WM_MOVE:
        case WM_ACTIVATEAPP:
        case WM_DISPLAYCHANGE: {
            if (msg == WM_ACTIVATEAPP && w->style & ZWB_STYLE_PANEL) {
                // Panel flyout stays independent.
            }
            zwb_win_emit_state(w);
            return 0;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wp) == WA_INACTIVE && (w->style & ZWB_STYLE_PANEL)) {
                zwb_win_request_close_internal(w);
            }
            zwb_win_emit_state(w);
            return 0;
        }
        case WM_DPICHANGED: {
            UINT new_dpi = HIWORD(wp);
            w->scale = (float)(new_dpi ? new_dpi : 96) / 96.0f;
            RECT *suggested = (RECT *)lp;
            if (suggested) {
                SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                    suggested->right - suggested->left, suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            RECT cr;
            GetClientRect(hwnd, &cr);
            if (w->host.on_resize) {
                w->host.on_resize(w->host.user,
                    (uint32_t)(cr.right - cr.left), (uint32_t)(cr.bottom - cr.top), w->scale, 0);
            }
            zwb_win_emit_state(w);
            return 0;
        }
        case WM_SETTINGCHANGE: {
            apply_dwm_attrs(w);
            zwb_win_emit_state(w);
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lp) == HTCLIENT) {
                zwb_win_apply_cursor(w);
                return TRUE;
            }
            break;
        }
        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lp;
            float s = w->scale > 0.0f ? w->scale : 1.0f;
            float minw = w->params.min_w > (float)ZW_MIN_SIDE ? w->params.min_w : (float)ZW_MIN_SIDE;
            float minh = w->params.min_h > (float)ZW_MIN_SIDE ? w->params.min_h : (float)ZW_MIN_SIDE;
            DWORD ws = 0, ex = 0;
            compute_styles(w->style, &ws, &ex);
            RECT min_r = { 0, 0, (LONG)ceilf(minw * s), (LONG)ceilf(minh * s) };
            if (!(w->style & ZWB_STYLE_FULLSIZE)) add_frame(&min_r, ws, ex, s);
            mmi->ptMinTrackSize.x = min_r.right - min_r.left;
            mmi->ptMinTrackSize.y = min_r.bottom - min_r.top;
            if (w->params.max_w > 0.0f || w->params.max_h > 0.0f) {
                RECT max_r = {
                    0, 0,
                    w->params.max_w > 0.0f ? (LONG)ceilf(w->params.max_w * s) : 0,
                    w->params.max_h > 0.0f ? (LONG)ceilf(w->params.max_h * s) : 0,
                };
                if (!(w->style & ZWB_STYLE_FULLSIZE)) add_frame(&max_r, ws, ex, s);
                if (w->params.max_w > 0.0f) mmi->ptMaxTrackSize.x = max_r.right - max_r.left;
                if (w->params.max_h > 0.0f) mmi->ptMaxTrackSize.y = max_r.bottom - max_r.top;
            }
            return 0;
        }
        case WM_CLOSE: {
            zwb_win_request_close_internal(w);
            return 0;
        }
        case WM_COMMAND: {
            if (zwb_menu_handle_command(LOWORD(wp))) return 0;
            break;
        }
        case WM_TIMER: {
            if (wp == ZWB_TIMER_KEEP || wp == ZWB_TIMER_FRAME) {
                uint64_t now = zwb_now_ns();
                if (now - w->last_frame_ns >= 14000000ULL) {
                    zwb_win_emit_frame(w, wp == ZWB_TIMER_KEEP ? 1 : 0);
                }
                return 0;
            }
            break;
        }
        case ZWB_WM_CLOSE_ASYNC: {
            zwb_win_request_close_internal(w);
            return 0;
        }
        case ZWB_WM_RESIZE_ASYNC: {
            float rw = (float)(int32_t)wp;
            float rh = (float)(int32_t)lp;
            if (!w->hidden && rw > 0.0f && rh > 0.0f) {
                SetWindowPos(hwnd, NULL, 0, 0, (int)(rw * w->scale), (int)(rh * w->scale), SWP_NOMOVE | SWP_NOZORDER);
            }
            return 0;
        }
        case ZWB_WM_STATE_ASYNC: {
            zwb_win_emit_state(w);
            return 0;
        }
        case WM_DESTROY: {
            zwb_dnd_detach(w);
            zwb_ax_detach(w);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int ensure_win_class(void) {
    if (g_win_class_reg) return 1;
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc = win_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = kWinClassName;
    wc.hIcon = zwb_program_icon();
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 0;
    g_win_class_reg = 1;
    return 1;
}

// In the middle of what the taskbar leaves free. A window that is larger than that gets smaller: its title bar would be above the screen, where no hand reaches it.
static void center_in_work(const RECT *work, int *x, int *y, int *w, int *h) {
    int room_w = work->right - work->left, room_h = work->bottom - work->top;
    if (*w > room_w) *w = room_w;
    if (*h > room_h) *h = room_h;
    *x = work->left + (room_w - *w) / 2;
    *y = work->top + (room_h - *h) / 2;
}

int32_t zwb_win_open(
    zw_params params, const uint8_t *title, size_t title_len,
    uint64_t host_ptr, uint64_t gpu_device,
    uint64_t *out_id, uint64_t *out_hwnd) {
    (void)gpu_device;
    ensure_init();
    if (!ensure_win_class()) return ZW_UNAVAILABLE;

    uint64_t id = 0;
    int32_t acq = zwb_win_slot_acquire(&id);
    if (acq != ZW_OK) return acq;
    uint32_t slot = (uint32_t)(id & 0xFFFFFFFFu);
    ZwbWin *w = &g_wins[slot];
    memset(w, 0, sizeof(*w));
    w->id = id;
    w->alive = 1;
    w->paused = 1;
    w->scale = 1.0f;
    w->params = params;
    w->style = params.style;
    w->bg_rgb = params.bg_rgb;
    w->appearance = params.appearance;
    w->vibrancy = params.vibrancy_material;
    w->test_input = params.test_input;
    w->automation = (int)params.automation;
    if (host_ptr) {
        w->host = *(const zw_host *)(uintptr_t)host_ptr;
    }

    DWORD ws = 0, ex = 0;
    compute_styles(params.style, &ws, &ex);
    wchar_t *wtitle = zwb_utf8_to_wide(title, title_len, NULL);
    float req_w = params.width > (float)ZW_MIN_SIDE ? params.width : 800.0f;
    float req_h = params.height > (float)ZW_MIN_SIDE ? params.height : 600.0f;

    float mon_scale = 1.0f;
    RECT work;
    zwb_win_get_monitor_work_area(NULL, &work, &mon_scale, NULL);
    w->scale = mon_scale;
    int px_w = (int)ceilf(req_w * mon_scale);
    int px_h = (int)ceilf(req_h * mon_scale);
    RECT adj = {0, 0, px_w, px_h};
    if (!(params.style & ZWB_STYLE_FULLSIZE)) {
        add_frame(&adj, ws, ex, mon_scale);
    }
    int win_w = adj.right - adj.left;
    int win_h = adj.bottom - adj.top;
    int win_x = CW_USEDEFAULT, win_y = CW_USEDEFAULT;
    if (params.has_position) {
        win_x = (int)(params.x * mon_scale);
        win_y = (int)(params.y * mon_scale);
    } else {
        center_in_work(&work, &win_x, &win_y, &win_w, &win_h);
    }

    HWND hwnd = CreateWindowExW(
        ex, kWinClassName, wtitle ? wtitle : L"", ws,
        win_x, win_y, win_w, win_h, NULL, NULL, GetModuleHandleW(NULL), w);
    free(wtitle);
    if (!hwnd) {
        w->alive = 0;
        zwb_win_slot_release(id);
        return ZW_FAILED;
    }
    w->hwnd = hwnd;
    zwb_win_get_dpi_and_scale(hwnd, NULL, &w->scale);
    if (fabsf(w->scale - mon_scale) > 0.001f) {
        int new_px_w = (int)ceilf(req_w * w->scale);
        int new_px_h = (int)ceilf(req_h * w->scale);
        RECT new_adj = {0, 0, new_px_w, new_px_h};
        if (!(params.style & ZWB_STYLE_FULLSIZE)) {
            add_frame(&new_adj, ws, ex, w->scale);
        }
        int new_w = new_adj.right - new_adj.left;
        int new_h = new_adj.bottom - new_adj.top;
        int new_x = win_x, new_y = win_y;
        if (params.has_position) {
            new_x = (int)(params.x * w->scale);
            new_y = (int)(params.y * w->scale);
        } else {
            center_in_work(&work, &new_x, &new_y, &new_w, &new_h);
        }
        SetWindowPos(hwnd, NULL, new_x, new_y, new_w, new_h, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    apply_dwm_attrs(w);
    // Defer OleInitialize + RegisterDragDrop until the first event-loop pump step
    // so Frame 0 displays before OLE/COM apartment startup.
    g_dnd_pending = 1;
    w->ready = 1;
    if (out_id) *out_id = id;
    if (out_hwnd) *out_hwnd = (uint64_t)(uintptr_t)hwnd;
    return ZW_OK;
}

void zwb_win_attach_pending_dnd(void) {
    if (!g_dnd_pending) return;
    g_dnd_pending = 0;
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (atomic_load_explicit(&g_live_ids[i], memory_order_acquire) != 0 &&
            g_wins[i].alive && g_wins[i].hwnd && !g_wins[i].drop_registered) {
            zwb_dnd_attach(&g_wins[i]);
        }
    }
}

int32_t zwb_win_open_plain(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t capture, uint32_t titlebar_flags, const void *host, uint64_t *out_id, void **out_hwnd) {
    zw_params p = {
        .width = (float)w, .height = (float)h, .min_w = 200.0f, .min_h = 120.0f, .bg_rgb = bg_rgb, .capture = capture,
        .style = ZWB_STYLE_TITLED | ZWB_STYLE_CLOSABLE | ZWB_STYLE_MINI | ZWB_STYLE_RESIZABLE | ((titlebar_flags & 1u) ? ZWB_STYLE_FULLSIZE : 0u),
    };
    uint64_t hwnd = 0;
    int32_t rc = zwb_win_open(p, (const uint8_t *)title, strlen(title), (uint64_t)(uintptr_t)host, 0, out_id, &hwnd);
    *out_hwnd = (void *)(uintptr_t)hwnd;
    return rc;
}

void zwb_win_show(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return;
    w->hidden = 0;
    w->shown = 1;
    if (w->params.initial_state == ZW_INITIAL_MINIMIZED) {
        ShowWindow(w->hwnd, SW_SHOWMINIMIZED);
    } else if (w->params.initial_state == ZW_INITIAL_ZOOMED) {
        ShowWindow(w->hwnd, SW_SHOWMAXIMIZED);
    } else if (w->params.initial_state == ZW_INITIAL_FULLSCREEN) {
        ShowWindow(w->hwnd, SW_SHOW);
        zwb_win_set_fullscreen_internal(w, 1);
    } else {
        ShowWindow(w->hwnd, (w->style & ZWB_STYLE_PANEL) && !(w->style & ZWB_STYLE_FOCUSABLE) ? SW_SHOWNOACTIVATE : SW_SHOW);
    }
    UpdateWindow(w->hwnd);
    if (!(w->style & ZWB_STYLE_PANEL) || (w->style & ZWB_STYLE_FOCUSABLE)) {
        SetForegroundWindow(w->hwnd);
    }
    zwb_win_refresh_vsync_thread();
    zwb_win_emit_state(w);
}

void zwb_win_set_boot_dib(uint64_t id, const uint8_t *bgra, uint32_t w_px, uint32_t h_px) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w) return;
    w->boot_bgra = bgra;
    w->boot_w = bgra ? w_px : 0u;
    w->boot_h = bgra ? h_px : 0u;
    if (bgra && w_px > 0u && h_px > 0u && w->hwnd && IsWindowVisible(w->hwnd)) {
        HDC dc = GetDC(w->hwnd);
        if (dc) {
            blit_boot_dib_dc(w->hwnd, dc, bgra, w_px, h_px);
            ReleaseDC(w->hwnd, dc);
            ValidateRect(w->hwnd, NULL);
        }
    }
}

void zwb_win_hide(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return;
    w->hidden = 1;
    w->shown = 0;
    ShowWindow(w->hwnd, SW_HIDE);
    zwb_win_emit_state(w);
}

int32_t zwb_win_focus(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return ZW_STALE;
    if (w->hidden) return ZW_UNAVAILABLE;
    if (IsIconic(w->hwnd)) ShowWindow(w->hwnd, SW_RESTORE);
    SetForegroundWindow(w->hwnd);
    SetFocus(w->hwnd);
    return ZW_OK;
}

int32_t zwb_win_focus_in_app(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return ZW_STALE;
    if (w->hidden) return ZW_UNAVAILABLE;
    SetActiveWindow(w->hwnd);
    SetFocus(w->hwnd);
    return ZW_OK;
}

void zwb_win_order_front(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd || w->hidden) return;
    SetWindowPos(w->hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
}

int32_t zwb_win_command(uint64_t id, uint32_t cmd, uint32_t arg, float rx, float ry, float rw, float rh) {
    if (cmd == 6) { zwb_win_bring_all_front(); return ZW_OK; }
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return ZW_STALE;
    if (w->hidden) return ZW_UNAVAILABLE;
    switch (cmd) {
        case 1: ShowWindow(w->hwnd, arg ? SW_MINIMIZE : SW_RESTORE); return ZW_OK;
        case 2: ShowWindow(w->hwnd, arg ? SW_MAXIMIZE : SW_RESTORE); return ZW_OK;
        case 3: zwb_win_set_fullscreen_internal(w, arg != 0); return ZW_OK;
        case 4: {
            RECT work, wr;
            zwb_win_get_monitor_work_area(w->hwnd, &work, NULL, NULL);
            GetWindowRect(w->hwnd, &wr);
            int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
            int nx = work.left + ((work.right - work.left) - ww) / 2;
            int ny = work.top + ((work.bottom - work.top) - wh) / 2;
            SetWindowPos(w->hwnd, NULL, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            return ZW_OK;
        }
        case 5: {
            float s = w->scale > 0.0f ? w->scale : 1.0f;
            SetWindowPos(w->hwnd, NULL, (int)(rx * s), (int)(ry * s), (int)(rw * s), (int)(rh * s), SWP_NOZORDER);
            return ZW_OK;
        }
        default: return ZW_FAILED;
    }
}

void zwb_win_set_title(uint64_t id, const uint8_t *title, size_t title_len) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return;
    wchar_t *wt = zwb_utf8_to_wide(title, title_len, NULL);
    if (wt) { SetWindowTextW(w->hwnd, wt); free(wt); }
}

void zwb_win_apply(uint64_t id, zw_params params, const uint8_t *title, size_t title_len, uint32_t mask) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return;
    if (mask & ZW_CHG_TITLE) zwb_win_set_title(id, title, title_len);
    if (mask & ZW_CHG_LIMITS) {
        w->params.min_w = params.min_w;
        w->params.min_h = params.min_h;
        w->params.max_w = params.max_w;
        w->params.max_h = params.max_h;
    }
    if (mask & (ZW_CHG_SIZE | ZW_CHG_POSITION)) {
        float s = w->scale > 0.0f ? w->scale : 1.0f;
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
        if (!(mask & ZW_CHG_SIZE)) flags |= SWP_NOSIZE;
        if (!(mask & ZW_CHG_POSITION)) flags |= SWP_NOMOVE;
        SetWindowPos(w->hwnd, NULL,
            (int)(params.x * s), (int)(params.y * s),
            (int)(params.width * s), (int)(params.height * s), flags);
    }
    if (mask & ZW_CHG_BACKGROUND) w->bg_rgb = params.bg_rgb;
    if (mask & ZW_CHG_APPEARANCE) { w->appearance = params.appearance; apply_dwm_attrs(w); }
    if (mask & ZW_CHG_VIBRANCY_MATERIAL) { w->vibrancy = params.vibrancy_material; apply_dwm_attrs(w); }
    if (mask & ZW_CHG_STYLE) {
        w->style = params.style;
        DWORD ws = 0, ex = 0;
        compute_styles(params.style, &ws, &ex);
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, (LONG_PTR)ws | (w->shown && !w->hidden ? WS_VISIBLE : 0));
        SetWindowLongPtrW(w->hwnd, GWL_EXSTYLE, (LONG_PTR)ex);
        apply_dwm_attrs(w);
        SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    zwb_win_emit_state(w);
}

void zwb_win_frame_state(uint64_t id, zw_state *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return;
    RECT cr, wr;
    POINT tl = {0, 0};
    GetClientRect(w->hwnd, &cr);
    ClientToScreen(w->hwnd, &tl);
    GetWindowRect(w->hwnd, &wr);
    UINT dpi = 96;
    float s = 1.0f;
    zwb_win_get_dpi_and_scale(w->hwnd, &dpi, &s);
    w->scale = s;
    out->x = (float)tl.x / s;
    out->y = (float)tl.y / s;
    out->w = (float)(cr.right - cr.left) / s;
    out->h = (float)(cr.bottom - cr.top) / s;
    out->fx = (float)wr.left / s;
    out->fy = (float)wr.top / s;
    out->fw = (float)(wr.right - wr.left) / s;
    out->fh = (float)(wr.bottom - wr.top) / s;
    out->scale = s;
    uint32_t flags = 0;
    if (zwb_win_is_key_internal(w)) flags |= 3u;
    if (w->fullscreen) flags |= 4u;
    if (IsIconic(w->hwnd)) flags |= 8u;
    if (IsZoomed(w->hwnd)) flags |= 16u;
    if (!IsWindowVisible(w->hwnd) || IsIconic(w->hwnd)) flags |= 32u;
    out->flags = flags;
    uint32_t mon_id = 0;
    zwb_win_get_monitor_work_area(w->hwnd, NULL, NULL, &mon_id);
    out->display = mon_id;
    zw_chrome ch;
    zwb_win_compute_chrome(w, &ch);
    out->titlebar = ch.titlebar;
}

int32_t zwb_win_is_key(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    return zwb_win_is_key_internal(w);
}

void zwb_win_chrome_state(uint64_t id, zw_chrome *out) {
    ZwbWin *w = zwb_win_lookup(id);
    zwb_win_compute_chrome(w, out);
}

float zwb_win_corner_radius(uint64_t id, uint32_t as_os) {
    (void)as_os;
    ZwbWin *w = zwb_win_lookup(id);
    if (!w) return 0.0f;
    return w->corner_radius;
}

int32_t zwb_win_request_state(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return ZW_STALE;
    PostMessageW(w->hwnd, ZWB_WM_STATE_ASYNC, 0, 0);
    return ZW_OK;
}

void zwb_win_destroy(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w) return;
    HWND hwnd = w->hwnd;
    // While the window is still found by its handle.
    zwb_dnd_detach(w);
    zwb_ax_detach(w);
    w->alive = 0;
    w->ready = 0;
    w->paused = 1;
    w->boot_bgra = NULL;
    w->boot_w = 0u;
    w->boot_h = 0u;
    if (hwnd) {
        KillTimer(hwnd, ZWB_TIMER_KEEP);
        KillTimer(hwnd, ZWB_TIMER_FRAME);
        DestroyWindow(hwnd);
    }
    w->hwnd = NULL;
    zwb_win_slot_release(id);
    if (!zwb_win_any_unpaused() && g_vsync_thread) {
        atomic_store_explicit(&g_vsync_run, 0, memory_order_release);
        if (g_vsync_wake) SetEvent(g_vsync_wake);
        // Only close handle once the thread has exited; never risk teardown while running.
        if (WaitForSingleObject(g_vsync_thread, 2000) == WAIT_OBJECT_0) {
            CloseHandle(g_vsync_thread);
            g_vsync_thread = NULL;
        }
    }
}

void zwb_win_size(uint64_t id, uint32_t *w_px, uint32_t *h_px, float *scale) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) {
        if (w_px) *w_px = 1;
        if (h_px) *h_px = 1;
        if (scale) *scale = 1.0f;
        return;
    }
    RECT cr;
    GetClientRect(w->hwnd, &cr);
    UINT dpi = 96;
    float s = 1.0f;
    zwb_win_get_dpi_and_scale(w->hwnd, &dpi, &s);
    if (w_px) *w_px = (uint32_t)(cr.right > cr.left ? cr.right - cr.left : 1);
    if (h_px) *h_px = (uint32_t)(cr.bottom > cr.top ? cr.bottom - cr.top : 1);
    if (scale) *scale = s;
}

typedef struct DispEnumCtx {
    zw_display *out;
    uint32_t cap;
    uint32_t count;
    int pass_primary;
} DispEnumCtx;

static BOOL CALLBACK enum_disp_cb(HMONITOR mon, HDC dc, LPRECT rc, LPARAM lp) {
    (void)dc; (void)rc;
    DispEnumCtx *ctx = (DispEnumCtx *)lp;
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return TRUE;
    int is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    if ((ctx->pass_primary && !is_primary) || (!ctx->pass_primary && is_primary)) return TRUE;
    UINT dpi = 96;
    ensure_shcore();
    if (g_get_dpi_mon) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(g_get_dpi_mon(mon, 0, &dx, &dy)) && dx > 0) dpi = dx;
    }
    float s = (float)dpi / 96.0f;
    if (ctx->count < ctx->cap && ctx->out) {
        zw_display *d = &ctx->out[ctx->count];
        d->id = (uint32_t)(uintptr_t)mon;
        d->x = (float)mi.rcWork.left / s;
        d->y = (float)mi.rcWork.top / s;
        d->w = (float)(mi.rcWork.right - mi.rcWork.left) / s;
        d->h = (float)(mi.rcWork.bottom - mi.rcWork.top) / s;
        d->scale = s;
    }
    ctx->count++;
    return TRUE;
}

uint32_t zwb_win_displays(zw_display *out, size_t out_len, uint32_t cap) {
    ensure_init();
    uint32_t eff_cap = (cap < (uint32_t)out_len) ? cap : (uint32_t)out_len;
    DispEnumCtx ctx = { out, eff_cap, 0, 1 };
    EnumDisplayMonitors(NULL, NULL, enum_disp_cb, (LPARAM)&ctx);
    ctx.pass_primary = 0;
    EnumDisplayMonitors(NULL, NULL, enum_disp_cb, (LPARAM)&ctx);
    return ctx.count;
}

// ---- Where windows stand, for the host ----

// A display. In points its corner is where it is in pixels, so that displays of different scales never overlap and a place says which one it is on.
typedef struct Room {
    RECT all, work;
    float scale;
} Room;

typedef struct Rooms {
    Room at[32];
    uint32_t count;
} Rooms;

static Room room_of(HMONITOR mon) {
    ensure_shcore();
    MONITORINFO mi = { .cbSize = sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    if (g_get_dpi_mon && FAILED(g_get_dpi_mon(mon, 0, &dx, &dy))) dx = 96;
    return (Room){ mi.rcMonitor, mi.rcWork, (float)dx / 96.0f };
}

static BOOL CALLBACK add_room(HMONITOR mon, HDC dc, LPRECT rc, LPARAM lp) {
    (void)dc; (void)rc;
    Rooms *r = (Rooms *)lp;
    if (r->count == 32u) return FALSE;
    Room now = room_of(mon);
    // The first display is the one whose corner is 0, 0.
    if (!now.all.left && !now.all.top) { r->at[r->count++] = r->at[0]; r->at[0] = now; }
    else r->at[r->count++] = now;
    return TRUE;
}

static float points(LONG px, LONG corner, float scale) { return (float)corner + (float)(px - corner) / scale; }
static LONG pixels(float pt, LONG corner, float scale) { return corner + (LONG)lroundf((pt - (float)corner) * scale); }

uint32_t zwb_win_rooms(float *rows, uint32_t cap) {
    ensure_init();
    Rooms r = { .count = 0 };
    EnumDisplayMonitors(NULL, NULL, add_room, (LPARAM)&r);
    for (uint32_t i = 0; i < r.count && i < cap; i++) {
        const Room *m = &r.at[i];
        rows[i * 4u] = points(m->work.left, m->all.left, m->scale);
        rows[i * 4u + 1u] = points(m->work.top, m->all.top, m->scale);
        rows[i * 4u + 2u] = (float)(m->work.right - m->work.left) / m->scale;
        rows[i * 4u + 3u] = (float)(m->work.bottom - m->work.top) / m->scale;
    }
    return r.count;
}

uint32_t zwb_win_stand(uint64_t id, float place[4]) {
    ZwbWin *w = zwb_win_lookup(id);
    RECT size;
    POINT at = { 0, 0 };
    if (!w || !w->hwnd) return 0;
    if (IsIconic(w->hwnd)) return 2u;
    if (!GetClientRect(w->hwnd, &size) || !ClientToScreen(w->hwnd, &at)) return 1u;
    Room m = room_of(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST));
    place[0] = points(at.x, m.all.left, m.scale);
    place[1] = points(at.y, m.all.top, m.scale);
    place[2] = (float)size.right / w->scale;
    place[3] = (float)size.bottom / w->scale;
    return 1u | (IsZoomed(w->hwnd) ? 2u : 0u);
}

void zwb_win_set_place(uint64_t id, const float place[4]) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return;
    Rooms r = { .count = 0 };
    EnumDisplayMonitors(NULL, NULL, add_room, (LPARAM)&r);
    if (!r.count) return;
    const Room *m = &r.at[0];
    float x = place[0] + place[2] / 2.0f, y = place[1] + place[3] / 2.0f;
    for (uint32_t i = 0; i < r.count; i++) {
        const Room *o = &r.at[i];
        if (x >= (float)o->all.left && x < points(o->all.right, o->all.left, o->scale) &&
            y >= (float)o->all.top && y < points(o->all.bottom, o->all.top, o->scale)) m = o;
    }
    RECT to = { pixels(place[0], m->all.left, m->scale), pixels(place[1], m->all.top, m->scale), 0, 0 };
    to.right = to.left + (LONG)lroundf(place[2] * m->scale);
    to.bottom = to.top + (LONG)lroundf(place[3] * m->scale);
    add_frame(&to, (DWORD)GetWindowLongPtrW(w->hwnd, GWL_STYLE), (DWORD)GetWindowLongPtrW(w->hwnd, GWL_EXSTYLE), m->scale);
    // On the way to a display of another scale Windows changes the size, so it is said again there.
    for (int i = 0; i < 2; i++) SetWindowPos(w->hwnd, NULL, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

int32_t zwb_win_wide_capable(uint64_t id) { (void)id; return 0; }

void zwb_win_state(uint64_t id, int32_t *visible, int32_t *active_space) {
    ZwbWin *w = zwb_win_lookup(id);
    int vis = (w && w->hwnd && w->shown && !w->hidden && IsWindowVisible(w->hwnd) && !IsIconic(w->hwnd)) ? 1 : 0;
    if (visible) *visible = vis;
    if (active_space) *active_space = vis;
}

void zwb_win_set_paused(uint64_t id, int32_t paused) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w) return;
    w->paused = paused != 0;
    if (!w->paused) zwb_win_refresh_vsync_thread();
}

void zwb_win_note_gpu_ns(uint64_t id, uint64_t gpu_ns) {
    ZwbWin *w = zwb_win_lookup(id);
    if (w) w->last_gpu_ns = gpu_ns;
}

void zwb_win_set_keep_drawing(uint64_t id, int32_t on) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return;
    w->keep_drawing = on != 0;
    if (w->keep_drawing) SetTimer(w->hwnd, ZWB_TIMER_KEEP, 16, NULL);
    else KillTimer(w->hwnd, ZWB_TIMER_KEEP);
}

int32_t zwb_win_request_resize(uint64_t id, float width, float height) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return ZW_STALE;
    PostMessageW(w->hwnd, ZWB_WM_RESIZE_ASYNC, (WPARAM)(int32_t)width, (LPARAM)(int32_t)height);
    return ZW_OK;
}

int32_t zwb_win_request_close(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return ZW_STALE;
    PostMessageW(w->hwnd, ZWB_WM_CLOSE_ASYNC, 0, 0);
    return ZW_OK;
}

int32_t zwb_win_request_close_now(uint64_t id) {
    if (!zwb_is_main_thread()) return ZW_FAILED;
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return ZW_STALE;
    if (w->hidden || !w->ready) return ZW_UNAVAILABLE;
    zwb_win_request_close_internal(w);
    return ZW_OK;
}

uint32_t zwb_win_inspect_key_flags(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    return zwb_win_is_key_internal(w) ? 3u : 0u;
}

int32_t zwb_win_inspect_app_key(uint64_t *out_id, int32_t *out_active) {
    if (!zwb_is_main_thread()) return ZW_FAILED;
    HWND fg = GetForegroundWindow();
    ZwbWin *w = zwb_win_from_hwnd(fg);
    if (out_id) *out_id = w ? w->id : 0;
    if (out_active) *out_active = (w != NULL) ? 1 : 0;
    return ZW_OK;
}

void zwb_win_tick_times(uint64_t id, double *ts, double *target, double *dur) {
    ZwbWin *w = zwb_win_lookup(id);
    if (ts) *ts = w ? (double)w->tick_enter_ns / 1e9 : 0.0;
    if (target) *target = w ? (double)w->tick_target_ns / 1e9 : 0.0;
    if (dur) *dur = w ? (double)w->tick_period_ns / 1e9 : 0.0;
}

uint64_t zwb_win_tick_target_ns(uint64_t id) { ZwbWin *w = zwb_win_lookup(id); return w ? w->tick_target_ns : 0; }
uint64_t zwb_win_tick_enter_ns(uint64_t id) { ZwbWin *w = zwb_win_lookup(id); return w ? w->tick_enter_ns : 0; }
uint64_t zwb_win_tick_period_ns(uint64_t id) { ZwbWin *w = zwb_win_lookup(id); return w ? w->tick_period_ns : 0; }
int32_t zwb_win_tick_is_timer(uint64_t id) { ZwbWin *w = zwb_win_lookup(id); return w ? w->tick_is_timer : 0; }
int32_t zwb_win_visible(uint64_t id) { int32_t v = 0; zwb_win_state(id, &v, NULL); return v; }

int32_t zwb_win_reduced_motion(void) {
    BOOL anim = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0)) return anim ? 0 : 1;
    return 0;
}

int32_t zwb_win_scrollbars_always(void) { return 1; }

int32_t zwb_win_any_shown(void) {
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (g_wins[i].alive && g_wins[i].shown && !g_wins[i].hidden) return 1;
    }
    return 0;
}

int32_t zwb_win_drop_available(void) { return 1; }
void zwb_win_pointer_cancel(uint64_t id) { ZwbWin *w = zwb_win_lookup(id); if (w) zwb_input_pointer_cancel(w); }
uint64_t zwb_win_native_window(uint64_t id) { ZwbWin *w = zwb_win_lookup(id); return w ? (uint64_t)(uintptr_t)w->hwnd : 0; }
uint64_t zwb_win_content_view(uint64_t id) { return zwb_win_native_window(id); }

uint64_t zwb_win_drag_event(uint64_t id) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w || !w->hwnd) return 0;
    // The window has no title bar the system knows of, so the second click of two is told apart here.
    static HWND last;
    static DWORD last_ms;
    static POINT last_at;
    POINT at;
    GetCursorPos(&at);
    DWORD now = (DWORD)GetMessageTime();
    bool twice = last == w->hwnd && now - last_ms <= GetDoubleClickTime() && abs(at.x - last_at.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
                 abs(at.y - last_at.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
    last = twice ? NULL : w->hwnd;
    last_ms = now;
    last_at = at;
    ReleaseCapture();
    if (twice && (w->style & ZWB_STYLE_RESIZABLE)) {
        ShowWindow(w->hwnd, IsZoomed(w->hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        return 2;
    }
    SendMessageW(w->hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    return 1;
}

void zwb_win_set_automation(uint64_t id, int32_t on) {
    ZwbWin *w = zwb_win_lookup(id);
    if (w) w->automation = on != 0;
}

void zwb_win_set_cursor(uint64_t id, int32_t kind) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w) return;
    w->cursor_kind = kind;
    POINT at;
    // The pointer has one shape, that of the window it is over.
    if (zwb_is_main_thread() && GetCursorPos(&at) && WindowFromPoint(at) == w->hwnd) zwb_win_apply_cursor(w);
}

int32_t zwb_win_text_secure(uint64_t id, int32_t on) {
    ZwbWin *w = zwb_win_lookup(id);
    if (!w) return ZW_STALE;
    w->secure_input = on != 0;
    return ZW_OK;
}

void zwb_win_text_discard_marked(uint64_t id) { ZwbWin *w = zwb_win_lookup(id); if (w) zwb_input_discard_marked(w); }
void zwb_win_set_caret(uint64_t id, float x, float y, float width, float h) { ZwbWin *w = zwb_win_lookup(id); if (w) zwb_input_set_caret(w, x, y, width, h); }
int32_t zwb_win_input_responder(uint64_t id, int32_t focused) { (void)focused; return zwb_win_lookup(id) ? ZW_OK : ZW_STALE; }
void zwb_win_input_ax_changed(uint64_t id, int32_t focus_changed) { (void)id; (void)focus_changed; }
void zwb_win_links_changed(uint64_t id) { (void)id; }

int32_t zwb_win_synth_now(uint64_t id, zw_synth synth) {
    if (!zwb_is_main_thread()) return ZW_FAILED;
    ZwbWin *w = zwb_win_lookup(id);
    if (!w) return ZW_STALE;
    if (!w->test_input && !w->automation) return ZW_UNAVAILABLE;
    if (w->hidden || !w->ready || w->modal_blocked) return ZW_UNAVAILABLE;
    return zwb_input_synth_dispatch(w, &synth);
}

int32_t zwb_win_request_synth(uint64_t id, zw_synth synth) {
    return zwb_win_synth_now(id, synth);
}

void zwb_win_ax_changed(uint64_t id, int32_t layout, uint32_t focus_index, uint32_t focus_gen) {
    ZwbWin *w = zwb_win_lookup(id);
    if (w) zwb_ax_notify_changed(w, layout, focus_index, focus_gen);
}

int32_t zwb_win_ax_announce(uint64_t id, const uint8_t *text, size_t len, int32_t assertive) {
    ZwbWin *w = id ? zwb_win_lookup(id) : zwb_win_from_hwnd(zwb_win_primary_hwnd());
    if (!w) return ZW_STALE;
    return zwb_ax_notify_announce(w, text, len, assertive);
}
