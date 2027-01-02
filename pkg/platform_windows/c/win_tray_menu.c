#include "win_internal.h"
#include "win_bridge.h"

#include <shellapi.h>
#include <shobjidl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

enum {
    ZWB_TRAY_MAX = 16,
    ZWB_TRAY_EV_CAP = 64,
    ZWB_MI_ITEM = 1,
    ZWB_MI_SEPARATOR = 2,
    ZWB_MI_SUBMENU = 3,
    ZWB_FLAG_DISABLED = 1,
    ZWB_FLAG_CHECKABLE = 4,
    ZWB_FLAG_CHECKED = 8,
};

static const GUID ZWB_CLSID_TaskbarList = {
    0x56FDF344, 0xFD6D, 0x11D0, {0x95, 0x8A, 0x00, 0x60, 0x97, 0xC9, 0xA0, 0x90}
};
static const GUID ZWB_IID_ITaskbarList3 = {
    0xEA1AFB91, 0x9E28, 0x4B86, {0x90, 0xE9, 0x9E, 0x9F, 0x8A, 0x5E, 0xEF, 0xAF}
};

typedef struct ZwbTrayEv {
    uint32_t kind;
    uint32_t arg;
    uint64_t tray_id;
    float bounds[4];
    uint32_t dark;
    uint32_t visible;
} ZwbTrayEv;

enum { ZWB_MAX_MENU_DEPTH = 16 };

typedef struct ZwbTray {
    int alive;
    int popup_open;
    int pending_close;
    UINT uid;
    uint64_t tray_id;
    HICON icon;
    HMENU menu;
    int manual_click;
    int added;
    wchar_t tip[128];
} ZwbTray;

typedef struct ZwbAccel {
    uint32_t mods;
    uint32_t vk;
    uint32_t cmd_id;
} ZwbAccel;

typedef struct ZwbMenu {
    HMENU hmenu;
    int is_bar;
    ZwbAccel accels[128];
    uint32_t accel_count;
} ZwbMenu;

typedef struct ZwbCmdState {
    uint32_t id;
    uint32_t flags;
} ZwbCmdState;

static ZwbTray g_trays[ZWB_TRAY_MAX];
static uint64_t g_next_tray_id = 1;
static UINT g_next_tray_uid = 100;
static ZwbTrayEv g_tray_ev[ZWB_TRAY_EV_CAP];
static uint32_t g_tray_ev_head = 0, g_tray_ev_count = 0;

static ZwbMenu *g_active_bar = NULL;
static int g_menu_listening = 0;
static ZwbCmdState *g_cmd_states = NULL;
static uint32_t g_cmd_state_count = 0;
static ITaskbarList3 *g_taskbar = NULL;
static int g_notify_tray_added = 0;
static UINT g_notify_uid = 9999;

HICON zwb_program_icon(void) {
    HICON own = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
    return own ? own : LoadIconW(NULL, IDI_APPLICATION);
}

HICON zwb_icon_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (!rgba || w == 0 || h == 0 || w > 512 || h > 512) return NULL;
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = (LONG)w;
    bi.bV5Height = -(LONG)h;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask  = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;

    void *bits = NULL;
    HDC hdc = GetDC(NULL);
    HBITMAP color_bmp = CreateDIBSection(hdc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!color_bmp || !bits) {
        if (color_bmp) DeleteObject(color_bmp);
        return NULL;
    }
    uint8_t *dst = (uint8_t *)bits;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        dst[i * 4 + 0] = rgba[i * 4 + 2]; // B
        dst[i * 4 + 1] = rgba[i * 4 + 1]; // G
        dst[i * 4 + 2] = rgba[i * 4 + 0]; // R
        dst[i * 4 + 3] = rgba[i * 4 + 3]; // A
    }
    HBITMAP mask_bmp = CreateBitmap((int)w, (int)h, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE;
    ii.hbmColor = color_bmp;
    ii.hbmMask = mask_bmp;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color_bmp);
    if (mask_bmp) DeleteObject(mask_bmp);
    return icon;
}

static int system_is_dark(void) {
    DWORD light = 1, sz = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"SystemUsesLightTheme", RRF_RT_REG_DWORD, NULL, &light, &sz) == ERROR_SUCCESS) {
        return light == 0;
    }
    return 0;
}

static void tray_push_ev(ZwbTray *t, uint32_t kind, uint32_t arg, uint32_t dark_override) {
    if (g_tray_ev_count >= ZWB_TRAY_EV_CAP) return;
    uint32_t idx = (g_tray_ev_head + g_tray_ev_count++) % ZWB_TRAY_EV_CAP;
    ZwbTrayEv *ev = &g_tray_ev[idx];
    ev->kind = kind;
    ev->arg = arg;
    ev->tray_id = t ? t->tray_id : 0;
    ev->dark = (kind == 3u) ? dark_override : (uint32_t)system_is_dark();
    ev->visible = (t && t->added) ? 1u : 0u;
    memset(ev->bounds, 0, sizeof(ev->bounds));
    if (t && t->added && zwb_msg_window()) {
        NOTIFYICONIDENTIFIER nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = zwb_msg_window();
        nid.uID = t->uid;
        RECT rc;
        if (SUCCEEDED(Shell_NotifyIconGetRect(&nid, &rc))) {
            ev->bounds[0] = (float)rc.left;
            ev->bounds[1] = (float)rc.top;
            ev->bounds[2] = (float)(rc.right - rc.left);
            ev->bounds[3] = (float)(rc.bottom - rc.top);
        } else {
            POINT pt;
            GetCursorPos(&pt);
            ev->bounds[0] = (float)(pt.x - 8);
            ev->bounds[1] = (float)(pt.y - 8);
            ev->bounds[2] = 16.0f;
            ev->bounds[3] = 16.0f;
        }
    }
    zwb_loop_wake();
}

static int tray_sync_nid(ZwbTray *t, DWORD msg) {
    HWND hwnd = zwb_msg_window();
    if (!hwnd || !t) return 0;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = t->uid;
    nid.uCallbackMessage = ZWB_WM_TRAY_CALLBACK;
    nid.hIcon = t->icon ? t->icon : zwb_program_icon();
    nid.uFlags = NIF_MESSAGE | NIF_TIP | (nid.hIcon ? NIF_ICON : 0);
    wcsncpy(nid.szTip, t->tip, 127);
    if (Shell_NotifyIconW(msg, &nid)) {
        if (msg == NIM_ADD) t->added = 1;
        return 1;
    }
    if (msg == NIM_MODIFY) {
        Shell_NotifyIconW(NIM_DELETE, &nid);
        t->added = 0;
    }
    return 0;
}

static ZwbTray *tray_by_uid(UINT uid) {
    for (int i = 0; i < ZWB_TRAY_MAX; i++) {
        if (g_trays[i].alive && g_trays[i].uid == uid) return &g_trays[i];
    }
    return NULL;
}

int zwb_tray_notify_balloon(const wchar_t *title, const wchar_t *body) {
    HWND hwnd = zwb_msg_window();
    if (!hwnd) return 0;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = g_notify_uid;
    if (!g_notify_tray_added) {
        nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid.hIcon = zwb_program_icon();
        nid.uCallbackMessage = ZWB_WM_TRAY_CALLBACK;
        wcsncpy(nid.szTip, title ? title : L"zrowui", 127);
        if (!Shell_NotifyIconW(NIM_ADD, &nid)) return 0;
        g_notify_tray_added = 1;
    }
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    if (title) wcsncpy(nid.szInfoTitle, title, 63);
    if (body) wcsncpy(nid.szInfo, body, 255);
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        NOTIFYICONDATAW del;
        memset(&del, 0, sizeof(del));
        del.cbSize = sizeof(del);
        del.hWnd = hwnd;
        del.uID = g_notify_uid;
        Shell_NotifyIconW(NIM_DELETE, &del);
        g_notify_tray_added = 0;
        return 0;
    }
    return 1;
}

int zwb_tray_handle_msg(UINT msg, WPARAM wp, LPARAM lp, LRESULT *out) {
    (void)msg;
    UINT uid = (UINT)wp;
    ZwbTray *t = tray_by_uid(uid);
    if (!t) return 0;
    UINT ev = LOWORD(lp);
    if (ev == WM_LBUTTONUP) {
        if (!t->manual_click && t->menu) {
            zwb_tray_popup_owned((uint64_t)(uintptr_t)t, 0);
        } else {
            tray_push_ev(t, 1u, 0u, 0u);
        }
        if (out) *out = 0;
        return 1;
    }
    if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
        tray_push_ev(t, 2u, 0u, 0u);
        if (t->menu && !t->manual_click) zwb_tray_popup_owned((uint64_t)(uintptr_t)t, 0);
        if (out) *out = 0;
        return 1;
    }
    if (ev == WM_LBUTTONDBLCLK) {
        tray_push_ev(t, 4u, 0u, 0u);
        if (out) *out = 0;
        return 1;
    }
    return 0;
}

int32_t zwb_tray_shell_available(void) {
    return FindWindowW(L"Shell_TrayWnd", NULL) != NULL ? 1 : 0;
}

void zwb_tray_taskbar_created(void) {
    HWND hwnd = zwb_msg_window();
    if (g_notify_tray_added) {
        if (hwnd) {
            NOTIFYICONDATAW del;
            memset(&del, 0, sizeof(del));
            del.cbSize = sizeof(del);
            del.hWnd = hwnd;
            del.uID = g_notify_uid;
            Shell_NotifyIconW(NIM_DELETE, &del);
        }
        g_notify_tray_added = 0;
    }
    for (int i = 0; i < ZWB_TRAY_MAX; i++) {
        ZwbTray *t = &g_trays[i];
        if (!t->alive) continue;
        int was_added = t->added;
        t->added = 0;
        if (!tray_sync_nid(t, NIM_ADD) && was_added) {
            if (tray_sync_nid(t, NIM_MODIFY)) {
                t->added = 1;
            }
        }
    }
}

int32_t zwb_tray_create(
    const uint8_t *id, size_t id_len,
    const uint8_t *title, size_t title_len,
    const uint8_t *tip, size_t tip_len,
    uint64_t *out_raw, uint64_t *out_tray_id) {
    (void)id; (void)id_len;
    if (!zwb_msg_window()) return -1;
    ZwbTray *slot = NULL;
    for (int i = 0; i < ZWB_TRAY_MAX; i++) {
        if (!g_trays[i].alive) { slot = &g_trays[i]; break; }
    }
    if (!slot) return -1;
    memset(slot, 0, sizeof(*slot));
    slot->alive = 1;
    slot->uid = g_next_tray_uid++;
    slot->tray_id = g_next_tray_id++;
    const uint8_t *tstr = (tip && tip_len > 0) ? tip : title;
    size_t tlen = (tip && tip_len > 0) ? tip_len : title_len;
    if (tstr && tlen > 0) {
        wchar_t *wt = zwb_utf8_to_wide(tstr, tlen, NULL);
        if (wt) { wcsncpy(slot->tip, wt, 127); free(wt); }
    }
    if (!tray_sync_nid(slot, NIM_ADD)) {
        memset(slot, 0, sizeof(*slot));
        return -1;
    }
    if (out_raw) *out_raw = (uint64_t)(uintptr_t)slot;
    if (out_tray_id) *out_tray_id = slot->tray_id;
    return 0;
}

static void tray_finalize_close(ZwbTray *t) {
    if (t->added && zwb_msg_window()) {
        NOTIFYICONDATAW nid;
        memset(&nid, 0, sizeof(nid));
        nid.cbSize = sizeof(nid);
        nid.hWnd = zwb_msg_window();
        nid.uID = t->uid;
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
    if (t->icon) DestroyIcon(t->icon);
    if (t->menu) DestroyMenu(t->menu);
    memset(t, 0, sizeof(*t));
}

void zwb_tray_close(uint64_t handle) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return;
    t->alive = 0;
    if (t->popup_open) {
        t->pending_close = 1;
        EndMenu();
        HWND hwnd = zwb_msg_window();
        if (hwnd) PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
        return;
    }
    tray_finalize_close(t);
}

int32_t zwb_tray_icon(uint64_t handle, const uint8_t *png, size_t len, uint32_t templ) {
    (void)templ;
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    HICON next = NULL;
    if (png && len > 0) {
        next = CreateIconFromResourceEx((PBYTE)png, (DWORD)len, TRUE, 0x00030000u, 0, 0, LR_DEFAULTCOLOR);
        if (!next) return -1;
    }
    HICON prev = t->icon;
    t->icon = next;
    if (!tray_sync_nid(t, t->added ? NIM_MODIFY : NIM_ADD)) {
        t->icon = prev;
        if (next) DestroyIcon(next);
        return -1;
    }
    if (prev) DestroyIcon(prev);
    return 0;
}

int32_t zwb_tray_icon_rgba(uint64_t handle, const uint8_t *rgba, size_t len, uint32_t w, uint32_t h) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    if (len < (size_t)w * h * 4) return -1;
    HICON next = zwb_icon_from_rgba(rgba, w, h);
    if (!next) return -1;
    HICON prev = t->icon;
    t->icon = next;
    if (!tray_sync_nid(t, t->added ? NIM_MODIFY : NIM_ADD)) {
        t->icon = prev;
        DestroyIcon(next);
        return -1;
    }
    if (prev) DestroyIcon(prev);
    return 0;
}

int32_t zwb_tray_text(uint64_t handle, const uint8_t *text, size_t len, uint32_t tooltip) {
    (void)tooltip;
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    memset(t->tip, 0, sizeof(t->tip));
    if (text && len > 0) {
        wchar_t *wt = zwb_utf8_to_wide(text, len, NULL);
        if (wt) { wcsncpy(t->tip, wt, 127); free(wt); }
    }
    return tray_sync_nid(t, t->added ? NIM_MODIFY : NIM_ADD) ? 0 : -1;
}

typedef struct ZwbPackReader {
    const uint8_t *at;
    const uint8_t *end;
    int bad;
} ZwbPackReader;

static uint32_t pr_u32(ZwbPackReader *r) {
    if (r->end - r->at < 4) { r->bad = 1; return 0; }
    uint32_t v = 0;
    memcpy(&v, r->at, 4);
    r->at += 4;
    return v;
}

static wchar_t *pr_wstr(ZwbPackReader *r) {
    uint32_t n = pr_u32(r);
    if (r->bad || (size_t)(r->end - r->at) < n) { r->bad = 1; return NULL; }
    wchar_t *w = zwb_utf8_to_wide(r->at, n, NULL);
    r->at += n;
    return w;
}

static HMENU build_tray_hmenu(ZwbPackReader *r, uint32_t count, uint32_t depth) {
    if (depth >= ZWB_MAX_MENU_DEPTH) { r->bad = 1; return NULL; }
    HMENU h = CreatePopupMenu();
    if (!h) { r->bad = 1; return NULL; }
    for (uint32_t i = 0; i < count && !r->bad; i++) {
        uint32_t kind = pr_u32(r);
        uint32_t id = pr_u32(r);
        uint32_t flags = pr_u32(r);
        uint32_t children = pr_u32(r);
        wchar_t *label = pr_wstr(r);
        if (r->bad) { free(label); break; }
        if (kind == ZWB_MI_SEPARATOR) {
            AppendMenuW(h, MF_SEPARATOR, 0, NULL);
        } else if (kind == ZWB_MI_SUBMENU) {
            HMENU sub = build_tray_hmenu(r, children, depth + 1);
            if (!sub || !AppendMenuW(h, MF_POPUP, (UINT_PTR)sub, label ? label : L"")) {
                if (sub) DestroyMenu(sub);
                free(label);
                r->bad = 1;
                break;
            }
        } else if (kind == ZWB_MI_ITEM) {
            UINT mf = MF_STRING;
            if (flags & ZWB_FLAG_DISABLED) mf |= MF_GRAYED;
            if ((flags & ZWB_FLAG_CHECKABLE) && (flags & ZWB_FLAG_CHECKED)) mf |= MF_CHECKED;
            AppendMenuW(h, mf, (UINT_PTR)id, label ? label : L"");
        }
        free(label);
    }
    if (r->bad) {
        DestroyMenu(h);
        return NULL;
    }
    return h;
}

int32_t zwb_tray_set_menu(uint64_t handle, const uint8_t *packed, size_t len, uint32_t top) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive || t->popup_open) return -1;
    if (t->menu) { DestroyMenu(t->menu); t->menu = NULL; }
    if (!packed || top == 0) return 0;
    ZwbPackReader r = { packed, packed + len, 0 };
    t->menu = build_tray_hmenu(&r, top, 0);
    return r.bad ? -1 : 0;
}

int32_t zwb_tray_set_manual_click(uint64_t handle, int32_t manual) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    t->manual_click = manual != 0;
    return 0;
}

int32_t zwb_tray_popup_owned(uint64_t handle, uint64_t token) {
    (void)token;
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive || !t->menu || t->popup_open) return -1;
    HWND hwnd = zwb_msg_window();
    if (!hwnd) return -1;
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    t->popup_open = 1;
    UINT cmd = (UINT)TrackPopupMenuEx(t->menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, hwnd, NULL);
    t->popup_open = 0;
    PostMessageW(hwnd, WM_NULL, 0, 0);
    if (t->pending_close) {
        tray_finalize_close(t);
        return 0;
    }
    if (cmd != 0 && t->alive) tray_push_ev(t, 5u, cmd, 0u);
    return 0;
}

int32_t zwb_tray_info(uint64_t handle, float *out_bounds, size_t bounds_len, uint32_t *out_dark, uint32_t *out_visible) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    if (out_bounds && bounds_len >= 4) {
        out_bounds[0] = 0; out_bounds[1] = 0; out_bounds[2] = 0; out_bounds[3] = 0;
        if (t->added && zwb_msg_window()) {
            NOTIFYICONIDENTIFIER nid;
            memset(&nid, 0, sizeof(nid));
            nid.cbSize = sizeof(nid);
            nid.hWnd = zwb_msg_window();
            nid.uID = t->uid;
            RECT rc;
            if (SUCCEEDED(Shell_NotifyIconGetRect(&nid, &rc))) {
                out_bounds[0] = (float)rc.left;
                out_bounds[1] = (float)rc.top;
                out_bounds[2] = (float)(rc.right - rc.left);
                out_bounds[3] = (float)(rc.bottom - rc.top);
            }
        }
    }
    if (out_dark) *out_dark = (uint32_t)system_is_dark();
    if (out_visible) *out_visible = (uint32_t)(t->added != 0);
    return 0;
}

int32_t zwb_tray_poll_event(uint32_t *out_u32, size_t u32_len, uint64_t *out_tray_id, float *out_bounds, size_t bounds_len) {
    if (g_tray_ev_count == 0 || !out_u32 || u32_len < 4) return 0;
    ZwbTrayEv ev = g_tray_ev[g_tray_ev_head];
    g_tray_ev_head = (g_tray_ev_head + 1) % ZWB_TRAY_EV_CAP;
    g_tray_ev_count--;
    out_u32[0] = ev.kind;
    out_u32[1] = ev.arg;
    out_u32[2] = ev.dark;
    out_u32[3] = ev.visible;
    if (out_tray_id) *out_tray_id = ev.tray_id;
    if (out_bounds && bounds_len >= 4) memcpy(out_bounds, ev.bounds, 16);
    return 1;
}

int32_t zwb_tray_test_click(uint64_t handle, uint32_t kind) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    tray_push_ev(t, kind, 0u, 0u);
    return 0;
}

int32_t zwb_tray_test_theme(uint64_t handle, uint32_t mode) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    tray_push_ev(t, 3u, 0u, mode);
    return 0;
}

int32_t zwb_tray_test_menu(uint64_t handle, uint32_t command_id) {
    ZwbTray *t = (ZwbTray *)(uintptr_t)handle;
    if (!t || !t->alive) return -1;
    tray_push_ev(t, 5u, command_id, 0u);
    return 0;
}

// ---- Taskbar overlay badge (ITaskbarList3::SetOverlayIcon) ----

static HICON make_badge_icon(uint32_t kind, uint32_t count, const uint8_t *label, size_t label_len) {
    (void)label; (void)label_len;
    if (kind == 0) return NULL;
    const uint32_t sz = 16;
    uint8_t px[16 * 16 * 4];
    memset(px, 0, sizeof(px));
    float cx = 7.5f, cy = 7.5f, r = (kind == 1) ? 5.0f : 7.0f;
    for (uint32_t y = 0; y < sz; y++) {
        for (uint32_t x = 0; x < sz; x++) {
            float dx = (float)x - cx, dy = (float)y - cy;
            if (dx * dx + dy * dy <= r * r) {
                size_t i = (y * sz + x) * 4;
                px[i + 0] = 229; px[i + 1] = 57; px[i + 2] = 53; px[i + 3] = 255;
            }
        }
    }
    HICON icon = zwb_icon_from_rgba(px, sz, sz);
    if (kind == 2 && count > 0 && icon) {
        // Basic colored circle overlay conveys attention; label text used for accessible description.
    }
    return icon;
}

int32_t zwb_app_badge_set(uint32_t kind, uint32_t count, const uint8_t *label, size_t label_len) {
    HWND hwnd = zwb_win_primary_hwnd();
    if (!hwnd) return -1;
    if (!g_taskbar) {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        if (FAILED(CoCreateInstance(&ZWB_CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER,
                &ZWB_IID_ITaskbarList3, (void **)&g_taskbar)) || !g_taskbar) {
            return -1;
        }
        g_taskbar->lpVtbl->HrInit(g_taskbar);
    }
    HICON icon = make_badge_icon(kind, count, label, label_len);
    wchar_t *desc = (label && label_len > 0) ? zwb_utf8_to_wide(label, label_len, NULL) : NULL;
    HRESULT hr = g_taskbar->lpVtbl->SetOverlayIcon(g_taskbar, hwnd, icon, desc ? desc : L"");
    free(desc);
    if (icon) DestroyIcon(icon);
    return SUCCEEDED(hr) ? 0 : -1;
}

// ---- Native menu bar & command state ----

static int lookup_cmd_state(uint32_t id, int *enabled, int *checked) {
    for (uint32_t i = 0; i < g_cmd_state_count; i++) {
        if (g_cmd_states[i].id == id) {
            *enabled = (g_cmd_states[i].flags & 1u) != 0;
            *checked = (g_cmd_states[i].flags & 2u) != 0;
            return 1;
        }
    }
    *enabled = 0; *checked = 0;
    return 0;
}

static void apply_states_recursive(HMENU hmenu) {
    if (!hmenu) return;
    int n = GetMenuItemCount(hmenu);
    for (int i = 0; i < n; i++) {
        MENUITEMINFOW mii;
        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_SUBMENU | MIIM_STATE;
        if (!GetMenuItemInfoW(hmenu, (UINT)i, TRUE, &mii)) continue;
        if (mii.hSubMenu) {
            apply_states_recursive(mii.hSubMenu);
        } else if (mii.wID != 0) {
            int en = 0, ch = 0;
            lookup_cmd_state(mii.wID, &en, &ch);
            mii.fState = (en ? MFS_ENABLED : MFS_GRAYED) | (ch ? MFS_CHECKED : MFS_UNCHECKED);
            SetMenuItemInfoW(hmenu, (UINT)i, TRUE, &mii);
        }
    }
}

int zwb_menu_handle_command(uint32_t cmd_id) {
    if (!cmd_id) return 0;
    if (g_menu_listening) {
        zwb_app_event_push(1u, cmd_id, 0u);
    }
    return 1;
}

static uint32_t vk_from_dom_key(const uint8_t *k, uint32_t len) {
    if (!k || len == 0) return 0;
    if (len == 1) {
        uint8_t c = k[0];
        if (c >= 'a' && c <= 'z') return (uint32_t)(c - 32);
        if (c >= 'A' && c <= 'Z') return (uint32_t)c;
        if (c >= '0' && c <= '9') return (uint32_t)c;
    }
    if (len == 5 && memcmp(k, "Enter", 5) == 0) return VK_RETURN;
    if (len == 6 && memcmp(k, "Escape", 6) == 0) return VK_ESCAPE;
    if (len == 3 && memcmp(k, "Tab", 3) == 0) return VK_TAB;
    return 0;
}

int zwb_menu_dispatch_accel(const zw_input *in) {
    if (!g_active_bar || !in || in->modifiers == 0) return 0;
    for (uint32_t i = 0; i < g_active_bar->accel_count; i++) {
        ZwbAccel *a = &g_active_bar->accels[i];
        if (a->vk == in->keycode && a->mods == in->modifiers) {
            int en = 1, ch = 0;
            if (g_cmd_state_count > 0) lookup_cmd_state(a->cmd_id, &en, &ch);
            if (en) return zwb_menu_handle_command(a->cmd_id);
        }
    }
    return 0;
}

int32_t zwb_menu_new(uint64_t *out_menu) {
    if (!out_menu) return -1;
    ZwbMenu *m = (ZwbMenu *)calloc(1, sizeof(*m));
    if (!m) return -1;
    m->hmenu = CreateMenu();
    if (!m->hmenu) { free(m); return -1; }
    *out_menu = (uint64_t)(uintptr_t)m;
    return 0;
}

int32_t zwb_menu_install_bar(uint64_t handle) {
    ZwbMenu *m = (ZwbMenu *)(uintptr_t)handle;
    if (!m) return -1;
    m->is_bar = 1;
    g_active_bar = m;
    HWND hwnd = zwb_win_primary_hwnd();
    if (hwnd) SetMenu(hwnd, m->hmenu);
    return 0;
}

void zwb_menu_free(uint64_t handle) {
    ZwbMenu *m = (ZwbMenu *)(uintptr_t)handle;
    if (!m) return;
    if (g_active_bar == m) g_active_bar = NULL;
    if (m->hmenu) DestroyMenu(m->hmenu);
    free(m);
}

static void populate_menu(ZwbMenu *root, HMENU target, ZwbPackReader *r, uint32_t n, uint32_t *changes, uint32_t depth) {
    if (depth >= ZWB_MAX_MENU_DEPTH) { r->bad = 1; return; }
    for (uint32_t i = 0; i < n && !r->bad; i++) {
        uint32_t kind = pr_u32(r);
        (void)pr_u32(r); // role
        uint32_t cmd = pr_u32(r);
        uint32_t flags = pr_u32(r);
        uint32_t mods = pr_u32(r);
        uint32_t children = pr_u32(r);
        uint32_t lbytes = pr_u32(r);
        if (r->bad || (size_t)(r->end - r->at) < lbytes) { r->bad = 1; return; }
        wchar_t *label = zwb_utf8_to_wide(r->at, lbytes, NULL);
        r->at += lbytes;
        uint32_t kbytes = pr_u32(r);
        if (r->bad || (size_t)(r->end - r->at) < kbytes) { free(label); r->bad = 1; return; }
        const uint8_t *kptr = r->at;
        r->at += kbytes;

        if (kind == ZWB_MI_SEPARATOR) {
            AppendMenuW(target, MF_SEPARATOR, 0, NULL);
        } else if (kind == ZWB_MI_SUBMENU) {
            HMENU sub = CreatePopupMenu();
            if (!sub) { free(label); r->bad = 1; return; }
            populate_menu(root, sub, r, children, changes, depth + 1);
            if (r->bad || !AppendMenuW(target, MF_POPUP, (UINT_PTR)sub, label ? label : L"")) {
                DestroyMenu(sub);
                free(label);
                r->bad = 1;
                return;
            }
        } else {
            UINT mf = MF_STRING;
            int en = 1, ch = 0;
            if (g_cmd_state_count > 0 && cmd) lookup_cmd_state(cmd, &en, &ch);
            if (!en) mf |= MF_GRAYED;
            if ((flags & ZWB_FLAG_CHECKABLE) && ch) mf |= MF_CHECKED;
            AppendMenuW(target, mf, (UINT_PTR)cmd, label ? label : L"");
            if (cmd && kbytes > 0 && root->accel_count < 128) {
                uint32_t vk = vk_from_dom_key(kptr, kbytes);
                if (vk) {
                    root->accels[root->accel_count].mods = mods;
                    root->accels[root->accel_count].vk = vk;
                    root->accels[root->accel_count].cmd_id = cmd;
                    root->accel_count++;
                }
            }
        }
        (*changes)++;
        free(label);
    }
}

int32_t zwb_menu_update(uint64_t handle, const uint8_t *packed, size_t len, uint32_t top, uint32_t *changes) {
    ZwbMenu *m = (ZwbMenu *)(uintptr_t)handle;
    if (!m) return -1;
    while (GetMenuItemCount(m->hmenu) > 0) DeleteMenu(m->hmenu, 0, MF_BYPOSITION);
    m->accel_count = 0;
    uint32_t cnt = 0;
    if (packed && top > 0) {
        ZwbPackReader r = { packed, packed + len, 0 };
        populate_menu(m, m->hmenu, &r, top, &cnt, 0);
        if (r.bad) return -1;
    }
    if (changes) *changes = cnt;
    HWND hwnd = zwb_win_primary_hwnd();
    if (m->is_bar && hwnd) DrawMenuBar(hwnd);
    return 0;
}

int32_t zwb_menu_set_states(const uint32_t *pairs, size_t words) {
    uint32_t n = (uint32_t)(words / 2);
    ZwbCmdState *next = (ZwbCmdState *)calloc(n ? n : 1, sizeof(*next));
    if (!next) return -1;
    if (n && pairs) memcpy(next, pairs, n * sizeof(*next));
    free(g_cmd_states);
    g_cmd_states = next;
    g_cmd_state_count = n;
    if (g_active_bar) apply_states_recursive(g_active_bar->hmenu);
    return 0;
}

void zwb_menu_listen(void) { g_menu_listening = 1; }
void zwb_menu_cancel_tracking(void) { EndMenu(); }

int32_t zwb_menu_popup(uint64_t handle, uint64_t hwnd_val, float x, float y, uint32_t flags, uint64_t token) {
    (void)flags; (void)token;
    ZwbMenu *m = (ZwbMenu *)(uintptr_t)handle;
    if (!m || !m->hmenu) return -1;
    HWND hwnd = hwnd_val ? (HWND)(uintptr_t)hwnd_val : zwb_win_primary_hwnd();
    if (!hwnd) return -1;
    POINT pt = { (LONG)x, (LONG)y };
    ClientToScreen(hwnd, &pt);
    UINT cmd = (UINT)TrackPopupMenuEx(m->hmenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, hwnd, NULL);
    if (cmd != 0 && g_menu_listening) zwb_app_event_push(1u, cmd, 0u);
    return 0;
}

int32_t zwb_popup_cancel(uint64_t token) {
    (void)token;
    EndMenu();
    return 0;
}
