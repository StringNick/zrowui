#include "win_internal.h"
#include "win_bridge.h"

#include <windowsx.h>
#include <imm.h>
#include <string.h>
#include <stdlib.h>

#ifndef WM_POINTERDOWN
#define WM_POINTERDOWN 0x0246
#define WM_POINTERUP 0x0247
#define WM_POINTERUPDATE 0x0245
#define WM_POINTERCAPTURECHANGED 0x024C
#endif
#ifndef WM_GESTURE
#define WM_GESTURE 0x0119
#define GID_ZOOM 3
#define GF_BEGIN 0x00000001
#define GF_END 0x00000004
#endif
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x020E
#endif
#ifndef WM_UNICHAR
#define WM_UNICHAR 0x0109
#endif
#ifndef UNICODE_NOCHAR
#define UNICODE_NOCHAR 0xFFFF
#endif

// Portable ABI mirrors for dynamic pointer/gesture APIs across MinGW WINVER levels.
typedef struct zwb_ptr_info {
    DWORD pointerType;
    UINT32 pointerId;
    UINT32 frameId;
    DWORD pointerFlags;
    HANDLE sourceDevice;
    HWND hwndTarget;
    POINT ptPixelLocation;
    POINT ptHimetricLocation;
    POINT ptPixelLocationRaw;
    POINT ptHimetricLocationRaw;
    DWORD dwTime;
    UINT32 historyCount;
    INT32 InputData;
    DWORD dwKeyStates;
    UINT64 PerformanceCount;
    DWORD ButtonChangeType;
} zwb_ptr_info;

typedef struct zwb_gesture_info {
    UINT cbSize;
    DWORD dwFlags;
    DWORD dwID;
    HWND hwndTarget;
    POINTS ptsLocation;
    DWORD dwInstanceID;
    DWORD dwSequenceID;
    ULONGLONG ullArguments;
    UINT cbExtraArgs;
} zwb_gesture_info;

typedef BOOL (WINAPI *pfn_GetPointerInfo)(UINT32, zwb_ptr_info *);
typedef BOOL (WINAPI *pfn_GetGestureInfo)(HANDLE, zwb_gesture_info *);
typedef BOOL (WINAPI *pfn_CloseGestureInfoHandle)(HANDLE);

static pfn_GetPointerInfo g_get_ptr_info = NULL;
static pfn_GetGestureInfo g_get_gesture_info = NULL;
static pfn_CloseGestureInfoHandle g_close_gesture = NULL;
static INIT_ONCE g_in_init = INIT_ONCE_STATIC_INIT;
static uint64_t g_last_zoom_arg = 0;

static BOOL CALLBACK init_input_apis(PINIT_ONCE once, PVOID p, PVOID *ctx) {
    (void)once; (void)p; (void)ctx;
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        g_get_ptr_info = (pfn_GetPointerInfo)(void *)GetProcAddress(u32, "GetPointerInfo");
        g_get_gesture_info = (pfn_GetGestureInfo)(void *)GetProcAddress(u32, "GetGestureInfo");
        g_close_gesture = (pfn_CloseGestureInfoHandle)(void *)GetProcAddress(u32, "CloseGestureInfoHandle");
    }
    return TRUE;
}

uint32_t zwb_input_current_mods(void) {
    uint32_t mods = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= 1u;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= 2u;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= 4u;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= 8u;
    return mods;
}

static void codepoint_to_utf8(uint32_t cp, char out[16]) {
    memset(out, 0, 16);
    if (cp < 0x80u) {
        out[0] = (char)cp;
    } else if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp <= 0x10FFFFu) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
    }
}

static void fill_vk_chars(uint32_t vk, uint32_t scan, uint32_t mods, char chars[16], char plain[16]) {
    memset(chars, 0, 16);
    memset(plain, 0, 16);
    BYTE ks[256];
    if (!GetKeyboardState(ks)) return;
    WCHAR buf[8];
    // Flag 0x04 preserves the keyboard dead-key state across diagnostic lookups.
    int n = ToUnicode(vk, scan, ks, buf, 8, 0x04);
    if (n > 0) {
        size_t len = 0;
        char *u8 = zwb_wide_to_utf8(buf, n, &len);
        if (u8) { zwb_copy_str_clamp(u8, len, chars, 16); free(u8); }
    }
    BYTE plain_ks[256];
    memset(plain_ks, 0, sizeof(plain_ks));
    if (mods & 1u) plain_ks[VK_SHIFT] = 0x80;
    n = ToUnicode(vk, scan, plain_ks, buf, 8, 0x04);
    if (n > 0) {
        size_t len = 0;
        char *u8 = zwb_wide_to_utf8(buf, n, &len);
        if (u8) { zwb_copy_str_clamp(u8, len, plain, 16); free(u8); }
    }
}

static uint32_t update_click_count(ZwbWin *w, uint32_t btn, POINT pt) {
    DWORD now = GetMessageTime();
    DWORD dbl_ms = GetDoubleClickTime();
    int cx = GetSystemMetrics(SM_CXDOUBLECLK);
    int cy = GetSystemMetrics(SM_CYDOUBLECLK);
    if (btn == w->last_click_btn &&
        (DWORD)(now - w->last_click_time) <= dbl_ms &&
        abs(pt.x - w->last_click_pt.x) <= cx &&
        abs(pt.y - w->last_click_pt.y) <= cy) {
        w->click_count = (w->click_count >= 3) ? 1 : (w->click_count + 1);
    } else {
        w->click_count = 1;
    }
    w->last_click_btn = btn;
    w->last_click_time = now;
    w->last_click_pt = pt;
    return w->click_count;
}

static void emit_input(ZwbWin *w, zw_input *in) {
    if (!w || !w->alive) return;
    if (w->host.on_input) w->host.on_input(w->host.user, in);
}

static int type_char(ZwbWin *w, uint32_t ch) {
    if (ch >= 0xD800u && ch <= 0xDBFFu) {
        w->high_surrogate = ch;
        return 0;
    }
    uint32_t cp = ch;
    if (ch >= 0xDC00u && ch <= 0xDFFFu && w->high_surrogate != 0) cp = 0x10000u + (((w->high_surrogate - 0xD800u) << 10) | (ch - 0xDC00u));
    w->high_surrogate = 0;
    if (cp < 0x20u || cp == 0x7Fu || w->in_ime_comp || !w->host.text_insert) return 0;
    if (w->host.text_state && !(w->host.text_state(w->host.user) & ZW_TS_ACTIVE)) return 0;
    char u8[16];
    codepoint_to_utf8(cp, u8);
    return w->host.text_insert(w->host.user, u8, (uint32_t)strlen(u8), ZW_NO_RANGE, 0);
}

// The text of a key waits in the queue behind it. Taken here, the app knows which key it belongs to and can take the key and drop the text.
static int take_typed(void *user, const zw_input *in) {
    (void)in;
    ZwbWin *w = (ZwbWin *)user;
    int typed = 0;
    MSG m;
    while (PeekMessageW(&m, w->hwnd, WM_CHAR, WM_CHAR, PM_REMOVE)) typed |= type_char(w, (uint32_t)m.wParam);
    return typed != 0;
}

static void dispatch_key_event(ZwbWin *w, uint32_t kind, uint32_t vk, uint32_t scan, uint32_t repeat, uint32_t provenance) {
    zw_input in;
    memset(&in, 0, sizeof(in));
    in.kind = kind;
    in.modifiers = zwb_input_current_mods();
    in.keycode = vk;
    in.repeat = repeat;
    in.timestamp_ns = zwb_now_ns();
    in.provenance = provenance;
    in.x = w->last_x;
    in.y = w->last_y;
    fill_vk_chars(vk, scan, in.modifiers, in.chars, in.plain);
    // AltGr is Control and Alt for Windows, and only a way to type for a person.
    if ((in.modifiers & 6u) == 6u && (unsigned char)in.chars[0] >= 0x20u) in.modifiers &= ~6u;
    if (kind == ZW_IN_KEY_DOWN && zwb_menu_dispatch_accel(&in)) return;
    if (w->host.key_route) {
        zw_key_platform kp = { w, NULL, take_typed };
        uint32_t phase = (kind == ZW_IN_KEY_DOWN) ? ZW_KEY_PHASE_DOWN : ZW_KEY_PHASE_UP;
        w->host.key_route(w->host.user, phase, &in, &kp, &w->host);
    } else {
        emit_input(w, &in);
    }
}

void zwb_input_set_caret(ZwbWin *w, float x, float y, float width, float height) {
    if (!w || !w->hwnd) return;
    w->caret_x = x;
    w->caret_y = y;
    w->caret_w = width;
    w->caret_h = height;
    w->active_caret = (height > 0.0f);
    // The windows of a thread share one input context, and it follows the one with the keys.
    if (!w->active_caret || GetFocus() != w->hwnd) return;
    HIMC himc = ImmGetContext(w->hwnd);
    if (!himc) return;
    float s = w->scale > 0.0f ? w->scale : 1.0f;
    POINT pt = { (LONG)(x * s), (LONG)((y + height) * s) };
    COMPOSITIONFORM cf;
    memset(&cf, 0, sizeof(cf));
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos = pt;
    ImmSetCompositionWindow(himc, &cf);
    CANDIDATEFORM cdf;
    memset(&cdf, 0, sizeof(cdf));
    cdf.dwStyle = CFS_EXCLUDE;
    cdf.ptCurrentPos = pt;
    cdf.rcArea.left = (LONG)(x * s);
    cdf.rcArea.top = (LONG)(y * s);
    cdf.rcArea.right = (LONG)((x + width) * s);
    cdf.rcArea.bottom = (LONG)((y + height) * s);
    ImmSetCandidateWindow(himc, &cdf);
    ImmReleaseContext(w->hwnd, himc);
}

void zwb_input_discard_marked(ZwbWin *w) {
    if (!w || !w->hwnd) return;
    HIMC himc = ImmGetContext(w->hwnd);
    if (himc) {
        ImmNotifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
        ImmReleaseContext(w->hwnd, himc);
    }
    w->in_ime_comp = 0;
}

static void emit_cancel(ZwbWin *w) {
    zw_input in;
    memset(&in, 0, sizeof(in));
    in.kind = ZW_IN_CANCEL;
    in.timestamp_ns = zwb_now_ns();
    emit_input(w, &in);
}

static void emit_pointer_cancel(ZwbWin *w) {
    zw_input in;
    memset(&in, 0, sizeof(in));
    in.kind = ZW_IN_POINTER_CANCEL;
    in.x = w->last_x;
    in.y = w->last_y;
    in.timestamp_ns = zwb_now_ns();
    emit_input(w, &in);
}

void zwb_input_pointer_cancel(ZwbWin *w) {
    if (!w || !w->alive) return;
    w->mouse_buttons_down = 0u;
    if (GetCapture() == w->hwnd) ReleaseCapture();
    zw_input in;
    memset(&in, 0, sizeof(in));
    in.kind = ZW_IN_POINTER_INTERRUPT;
    in.x = w->last_x;
    in.y = w->last_y;
    in.timestamp_ns = zwb_now_ns();
    emit_input(w, &in);
}

static void handle_ime_comp(ZwbWin *w, LPARAM lp) {
    HIMC himc = ImmGetContext(w->hwnd);
    if (!himc) return;
    if (lp & GCS_COMPSTR) {
        LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, NULL, 0);
        if (bytes > 0) {
            wchar_t *buf = (wchar_t *)malloc((size_t)bytes + sizeof(wchar_t));
            if (buf) {
                ImmGetCompositionStringW(himc, GCS_COMPSTR, buf, (DWORD)bytes);
                int wlen = (int)(bytes / (LONG)sizeof(wchar_t));
                buf[wlen] = L'\0';
                size_t ulen = 0;
                char *u8 = zwb_wide_to_utf8(buf, wlen, &ulen);
                LONG cursor = ImmGetCompositionStringW(himc, GCS_CURSORPOS, NULL, 0);
                uint32_t sloc = (cursor >= 0 && cursor <= wlen) ? (uint32_t)cursor : (uint32_t)wlen;
                if (u8 && w->host.text_mark) {
                    w->host.text_mark(w->host.user, u8, (uint32_t)ulen, sloc, 0, ZW_NO_RANGE, 0);
                }
                free(u8);
                free(buf);
            }
        }
    }
    if (lp & GCS_RESULTSTR) {
        LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, NULL, 0);
        if (bytes > 0) {
            wchar_t *buf = (wchar_t *)malloc((size_t)bytes + sizeof(wchar_t));
            if (buf) {
                ImmGetCompositionStringW(himc, GCS_RESULTSTR, buf, (DWORD)bytes);
                int wlen = (int)(bytes / (LONG)sizeof(wchar_t));
                buf[wlen] = L'\0';
                size_t ulen = 0;
                char *u8 = zwb_wide_to_utf8(buf, wlen, &ulen);
                if (u8 && w->host.text_insert) {
                    w->host.text_insert(w->host.user, u8, (uint32_t)ulen, ZW_NO_RANGE, 0);
                }
                free(u8);
                free(buf);
            }
        }
    }
    ImmReleaseContext(w->hwnd, himc);
}

static void handle_mouse_btn(ZwbWin *w, UINT msg, WPARAM wp, LPARAM lp, uint32_t btn, int is_down) {
    float s = w->scale > 0.0f ? w->scale : 1.0f;
    POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    float x = (float)pt.x / s;
    float y = (float)pt.y / s;
    w->last_x = x;
    w->last_y = y;
    (void)msg; (void)wp;
    if (is_down) {
        if (btn < 32u) w->mouse_buttons_down |= (1u << btn);
        SetCapture(w->hwnd);
    } else {
        if (btn < 32u) w->mouse_buttons_down &= ~(1u << btn);
        if (w->mouse_buttons_down == 0u && GetCapture() == w->hwnd) {
            ReleaseCapture();
        }
    }
    zw_input in;
    memset(&in, 0, sizeof(in));
    in.kind = is_down ? ZW_IN_DOWN : ZW_IN_UP;
    in.button = btn;
    in.x = x;
    in.y = y;
    in.modifiers = zwb_input_current_mods();
    in.click_count = is_down ? update_click_count(w, btn, pt) : w->click_count;
    in.timestamp_ns = zwb_now_ns();
    in.pointer_type = ZW_POINTER_MOUSE;
    emit_input(w, &in);
}

int zwb_input_handle_msg(ZwbWin *w, UINT msg, WPARAM wp, LPARAM lp, LRESULT *out) {
    InitOnceExecuteOnce(&g_in_init, init_input_apis, NULL, NULL);
    float s = w->scale > 0.0f ? w->scale : 1.0f;
    switch (msg) {
        case WM_LBUTTONDOWN: handle_mouse_btn(w, msg, wp, lp, 0u, 1); *out = 0; return 1;
        case WM_LBUTTONUP:   handle_mouse_btn(w, msg, wp, lp, 0u, 0); *out = 0; return 1;
        case WM_RBUTTONDOWN: handle_mouse_btn(w, msg, wp, lp, 1u, 1); *out = 0; return 1;
        case WM_RBUTTONUP:   handle_mouse_btn(w, msg, wp, lp, 1u, 0); *out = 0; return 1;
        case WM_MBUTTONDOWN: handle_mouse_btn(w, msg, wp, lp, 2u, 1); *out = 0; return 1;
        case WM_MBUTTONUP:   handle_mouse_btn(w, msg, wp, lp, 2u, 0); *out = 0; return 1;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP: {
            uint32_t btn = (HIWORD(wp) == XBUTTON1) ? 3u : 4u;
            handle_mouse_btn(w, msg, wp, lp, btn, msg == WM_XBUTTONDOWN);
            *out = TRUE;
            return 1;
        }
        case WM_MOUSEMOVE: {
            if (!w->tracking_mouse) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, w->hwnd, 0 };
                TrackMouseEvent(&tme);
                w->tracking_mouse = 1;
            }
            float x = (float)GET_X_LPARAM(lp) / s;
            float y = (float)GET_Y_LPARAM(lp) / s;
            w->last_x = x;
            w->last_y = y;
            zw_input in;
            memset(&in, 0, sizeof(in));
            in.kind = ZW_IN_MOVE;
            in.x = x;
            in.y = y;
            in.modifiers = zwb_input_current_mods();
            in.timestamp_ns = zwb_now_ns();
            in.move_kind = (wp & MK_LBUTTON) ? ZW_MOVE_PRIMARY_DRAG : ((wp & (MK_RBUTTON | MK_MBUTTON)) ? ZW_MOVE_OTHER_DRAG : ZW_MOVE_ORDINARY);
            emit_input(w, &in);
            *out = 0;
            return 1;
        }
        case WM_MOUSELEAVE: {
            w->tracking_mouse = 0;
            zw_input in;
            memset(&in, 0, sizeof(in));
            in.kind = ZW_IN_EXIT;
            in.x = w->last_x;
            in.y = w->last_y;
            in.timestamp_ns = zwb_now_ns();
            emit_input(w, &in);
            *out = 0;
            return 1;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(w->hwnd, &pt);
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            float units = (float)delta / (float)WHEEL_DELTA;
            UINT lines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            float step_px = (lines == WHEEL_PAGESCROLL ? 6.0f : (float)lines) * 20.0f;
            zw_wheel wh;
            memset(&wh, 0, sizeof(wh));
            wh.x = (float)pt.x / s;
            wh.y = (float)pt.y / s;
            if (msg == WM_MOUSEWHEEL) wh.dy = -units * step_px;
            else wh.dx = units * step_px;
            wh.modifiers = zwb_input_current_mods();
            wh.flags = (abs(delta) < WHEEL_DELTA) ? ZW_WHEEL_PRECISE : 0u;
            wh.timestamp_ns = zwb_now_ns();
            if (w->host.on_wheel) w->host.on_wheel(w->host.user, &wh);
            *out = 0;
            return 1;
        }
        case WM_POINTERDOWN:
        case WM_POINTERUPDATE:
        case WM_POINTERUP: {
            if (g_get_ptr_info) {
                zwb_ptr_info pi;
                memset(&pi, 0, sizeof(pi));
                if (g_get_ptr_info(LOWORD(wp), &pi) && (pi.pointerType == 2 || pi.pointerType == 3)) {
                    POINT pt = pi.ptPixelLocation;
                    ScreenToClient(w->hwnd, &pt);
                    uint32_t act = (msg == WM_POINTERDOWN) ? ZW_TOUCH_START : ((msg == WM_POINTERUP) ? ZW_TOUCH_END : ZW_TOUCH_MOVE);
                    if (w->host.on_touch) {
                        zw_touch t;
                        memset(&t, 0, sizeof(t));
                        t.os_id = pi.pointerId;
                        t.timestamp_ns = zwb_now_ns();
                        t.x = (float)pt.x / s;
                        t.y = (float)pt.y / s;
                        t.action = act;
                        t.modifiers = zwb_input_current_mods();
                        t.synth_pointer = 1;
                        w->host.on_touch(w->host.user, &t);
                    }
                    zw_input in;
                    memset(&in, 0, sizeof(in));
                    in.kind = (msg == WM_POINTERDOWN) ? ZW_IN_DOWN : ((msg == WM_POINTERUP) ? ZW_IN_UP : ZW_IN_MOVE);
                    in.x = (float)pt.x / s;
                    in.y = (float)pt.y / s;
                    in.modifiers = zwb_input_current_mods();
                    in.timestamp_ns = zwb_now_ns();
                    in.pointer_type = (pi.pointerType == 3) ? ZW_POINTER_PEN : ZW_POINTER_TOUCH;
                    emit_input(w, &in);
                    *out = 0;
                    return 1;
                }
            }
            break;
        }
        case WM_GESTURE: {
            if (g_get_gesture_info && g_close_gesture) {
                zwb_gesture_info gi;
                memset(&gi, 0, sizeof(gi));
                gi.cbSize = sizeof(gi);
                if (g_get_gesture_info((HANDLE)lp, &gi)) {
                    if (gi.dwID == GID_ZOOM && w->host.on_magnify) {
                        POINT pt = { gi.ptsLocation.x, gi.ptsLocation.y };
                        ScreenToClient(w->hwnd, &pt);
                        float mag = 0.0f;
                        uint32_t phase = ZW_WHEEL_CHANGED;
                        if (gi.dwFlags & GF_BEGIN) {
                            g_last_zoom_arg = gi.ullArguments;
                            phase = ZW_WHEEL_BEGAN;
                        } else if (gi.dwFlags & GF_END) {
                            phase = ZW_WHEEL_ENDED;
                        } else if (g_last_zoom_arg > 0 && gi.ullArguments > 0) {
                            mag = (float)((double)gi.ullArguments / (double)g_last_zoom_arg - 1.0);
                            g_last_zoom_arg = gi.ullArguments;
                        }
                        zw_magnify ev;
                        memset(&ev, 0, sizeof(ev));
                        ev.x = (float)pt.x / s;
                        ev.y = (float)pt.y / s;
                        ev.magnification = mag;
                        ev.modifiers = zwb_input_current_mods();
                        ev.timestamp_ns = zwb_now_ns();
                        ev.phase = phase;
                        w->host.on_magnify(w->host.user, &ev);
                    }
                    g_close_gesture((HANDLE)lp);
                    *out = 0;
                    return 1;
                }
            }
            break;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            uint32_t vk = (uint32_t)wp;
            uint32_t scan = ((uint32_t)lp >> 16) & 0xFFu;
            uint32_t repeat = ((uint32_t)lp & (1u << 30)) ? 1u : 0u;
            // The input method has it.
            if (vk == VK_PROCESSKEY) { *out = 0; return 1; }
            dispatch_key_event(w, ZW_IN_KEY_DOWN, vk, scan, repeat, ZW_INPUT_UNKNOWN);
            *out = 0;
            // Alt+F4 closes the window, which is the work of the system.
            return !(msg == WM_SYSKEYDOWN && vk == VK_F4);
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            uint32_t vk = (uint32_t)wp;
            uint32_t scan = ((uint32_t)lp >> 16) & 0xFFu;
            dispatch_key_event(w, ZW_IN_KEY_UP, vk, scan, 0u, ZW_INPUT_UNKNOWN);
            *out = 0;
            return 1;
        }
        case WM_CHAR: {
            type_char(w, (uint32_t)wp);
            *out = 0;
            return 1;
        }
        case WM_UNICHAR: {
            if (wp == UNICODE_NOCHAR) { *out = TRUE; return 1; }
            if (wp >= 0x20u && wp != 0x7Fu && w->host.text_insert) {
                char u8[16];
                codepoint_to_utf8((uint32_t)wp, u8);
                w->host.text_insert(w->host.user, u8, (uint32_t)strlen(u8), ZW_NO_RANGE, 0);
            }
            *out = FALSE;
            return 1;
        }
        case WM_IME_SETCONTEXT: {
            if (w->active_caret) lp &= ~ISC_SHOWUICOMPOSITIONWINDOW;
            *out = DefWindowProcW(w->hwnd, msg, wp, lp);
            return 1;
        }
        case WM_IME_STARTCOMPOSITION: {
            w->in_ime_comp = 1;
            zwb_input_set_caret(w, w->caret_x, w->caret_y, w->caret_w, w->caret_h);
            *out = 0;
            return 1;
        }
        case WM_IME_COMPOSITION: {
            handle_ime_comp(w, lp);
            *out = 0;
            return 1;
        }
        case WM_IME_ENDCOMPOSITION: {
            w->in_ime_comp = 0;
            if (w->host.text_unmark) w->host.text_unmark(w->host.user);
            *out = 0;
            return 1;
        }
        case WM_SETFOCUS:
            zwb_input_set_caret(w, w->caret_x, w->caret_y, w->caret_w, w->caret_h);
            return 0;
        case WM_CANCELMODE: {
            int had_buttons = w->mouse_buttons_down != 0u;
            w->mouse_buttons_down = 0u;
            if (GetCapture() == w->hwnd) ReleaseCapture();
            if (had_buttons) emit_pointer_cancel(w);
            return 0;
        }
        case WM_CAPTURECHANGED: {
            if ((HWND)lp != w->hwnd && w->mouse_buttons_down != 0u) {
                w->mouse_buttons_down = 0u;
                emit_pointer_cancel(w);
            }
            return 0;
        }
        case WM_KILLFOCUS: {
            if (w->in_ime_comp) zwb_input_discard_marked(w);
            w->mouse_buttons_down = 0u;
            if (GetCapture() == w->hwnd) ReleaseCapture();
            emit_cancel(w);
            return 0;
        }
        default:
            break;
    }
    return 0;
}

int zwb_input_synth_dispatch(ZwbWin *w, const zw_synth *ev) {
    if (!w || !ev) return ZW_FAILED;
    if (ev->kind >= ZW_SYNTH_DOWN && ev->kind <= ZW_SYNTH_EXIT) {
        zw_input in;
        memset(&in, 0, sizeof(in));
        in.kind = ev->kind;
        in.button = ev->button;
        in.modifiers = ev->modifiers;
        in.x = ev->x;
        in.y = ev->y;
        in.click_count = (ev->kind == ZW_SYNTH_DOWN) ? (ev->repeat ? ev->repeat : 1u) : 0u;
        in.timestamp_ns = zwb_now_ns();
        in.provenance = ZW_INPUT_SCRIPTED;
        w->last_x = ev->x;
        w->last_y = ev->y;
        emit_input(w, &in);
        return ZW_OK;
    }
    if (ev->kind == ZW_SYNTH_KEY_DOWN || ev->kind == ZW_SYNTH_KEY_UP) {
        zw_input in;
        memset(&in, 0, sizeof(in));
        in.kind = ev->kind;
        in.modifiers = ev->modifiers;
        in.keycode = (ev->keycode == ZW_SYNTH_NO_KEY) ? 0u : ev->keycode;
        in.repeat = ev->repeat;
        in.timestamp_ns = zwb_now_ns();
        in.provenance = ZW_INPUT_SCRIPTED;
        if (ev->keycode == ZW_SYNTH_NO_KEY) in.flags |= ZW_INF_NO_KEY;
        zwb_copy_str_clamp(ev->chars, strnlen(ev->chars, 20), in.chars, 16);
        zwb_copy_str_clamp(ev->chars, strnlen(ev->chars, 20), in.plain, 16);
        if (w->host.key_route) {
            zw_key_platform kp = { w, NULL, NULL };
            w->host.key_route(w->host.user, ev->kind == ZW_SYNTH_KEY_DOWN ? ZW_KEY_PHASE_DOWN : ZW_KEY_PHASE_UP, &in, &kp, &w->host);
        } else {
            emit_input(w, &in);
            if (ev->kind == ZW_SYNTH_KEY_DOWN && in.chars[0] != '\0' && w->host.text_insert) {
                w->host.text_insert(w->host.user, in.chars, (uint32_t)strlen(in.chars), ZW_NO_RANGE, 0);
            }
        }
        return ZW_OK;
    }
    return ZW_FAILED;
}
