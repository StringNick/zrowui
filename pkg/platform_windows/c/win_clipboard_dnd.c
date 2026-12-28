#include "win_internal.h"
#include "win_bridge.h"

#include <ole2.h>
#include <shellapi.h>
#include <stdlib.h>
#include <string.h>

enum {
    ZWB_PB_OK = 0,
    ZWB_PB_INVALID = -1,
    ZWB_PB_LIMIT = -3,
    ZWB_PB_CHANGED = -4,
    ZWB_PB_UNAVAILABLE = -5,
    ZWB_PB_KIND_GENERAL = 1,
    ZWB_PB_KIND_NAMED = 2,
    ZWB_PB_KIND_UNIQUE = 3,
    ZWB_PB_REP_TEXT = 1,
    ZWB_PB_REP_IMAGE = 4,
    ZWB_PB_REP_FILE_URLS = 5,
    ZWB_PB_MAX_BYTES = 16u << 20,
};

typedef struct ZwbPasteboard {
    uint32_t kind;
    int64_t change_count;
    char *name;
    char *text;
    size_t text_len;
    uint8_t *image_png;
    size_t image_len;
    uint8_t *files_packed;
    size_t files_len;
} ZwbPasteboard;

static uint8_t *g_held = NULL;
static size_t g_held_len = 0;
static UINT g_cf_png = 0;
static int g_ole_inited = 0;

static UINT cf_png(void) {
    if (!g_cf_png) g_cf_png = RegisterClipboardFormatW(L"PNG");
    return g_cf_png;
}

// ---- Minimal pure-C stored-deflate PNG encoder (RGBA -> PNG, zero external libs) ----
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

static uint32_t adler32_update(const uint8_t *data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; i++) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static void put_be32(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v >> 24);
    dst[1] = (uint8_t)(v >> 16);
    dst[2] = (uint8_t)(v >> 8);
    dst[3] = (uint8_t)(v);
}

static size_t write_chunk(uint8_t *dst, const char tag[4], const uint8_t *data, uint32_t len) {
    put_be32(dst, len);
    memcpy(dst + 4, tag, 4);
    if (len && data) memcpy(dst + 8, data, len);
    uint32_t crc = crc32_update(0, dst + 4, 4 + len);
    put_be32(dst + 8 + len, crc);
    return 12 + (size_t)len;
}

uint8_t *zwb_encode_png_rgba(const uint8_t *rgba, uint32_t w, uint32_t h, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!rgba || w == 0 || h == 0) return NULL;
    size_t row = (size_t)w * 4;
    size_t raw_len = (row + 1) * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    if (!raw) return NULL;
    for (uint32_t y = 0; y < h; y++) {
        raw[y * (row + 1)] = 0; // filter byte None
        memcpy(raw + y * (row + 1) + 1, rgba + y * row, row);
    }
    size_t blocks = (raw_len + 65534) / 65535;
    size_t zlen = 2 + blocks * 5 + raw_len + 4;
    uint8_t *zbuf = (uint8_t *)malloc(zlen);
    if (!zbuf) { free(raw); return NULL; }
    size_t zp = 0;
    zbuf[zp++] = 0x78; zbuf[zp++] = 0x01; // zlib header
    size_t rem = raw_len, off = 0;
    while (rem > 0) {
        uint16_t chunk = (uint16_t)(rem > 65535 ? 65535 : rem);
        int last = (chunk == rem);
        zbuf[zp++] = last ? 0x01 : 0x00;
        zbuf[zp++] = (uint8_t)(chunk & 0xFF);
        zbuf[zp++] = (uint8_t)(chunk >> 8);
        uint16_t nlen = (uint16_t)~chunk;
        zbuf[zp++] = (uint8_t)(nlen & 0xFF);
        zbuf[zp++] = (uint8_t)(nlen >> 8);
        memcpy(zbuf + zp, raw + off, chunk);
        zp += chunk; off += chunk; rem -= chunk;
    }
    put_be32(zbuf + zp, adler32_update(raw, raw_len));
    zp += 4;
    free(raw);

    size_t total = 8 + 25 + (12 + zp) + 12;
    uint8_t *png = (uint8_t *)malloc(total);
    if (!png) { free(zbuf); return NULL; }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    memcpy(png, sig, 8);
    size_t pos = 8;
    uint8_t ihdr[13];
    put_be32(ihdr, w); put_be32(ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    pos += write_chunk(png + pos, "IHDR", ihdr, 13);
    pos += write_chunk(png + pos, "IDAT", zbuf, (uint32_t)zp);
    pos += write_chunk(png + pos, "IEND", NULL, 0);
    free(zbuf);
    if (out_len) *out_len = pos;
    return png;
}

uint8_t *zwb_dib_to_png(const void *dib, size_t dib_size, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!dib || dib_size < sizeof(BITMAPINFOHEADER)) return NULL;
    const BITMAPINFOHEADER *bi = (const BITMAPINFOHEADER *)dib;
    if (bi->biSize < sizeof(BITMAPINFOHEADER) || bi->biWidth <= 0 || bi->biHeight == 0) return NULL;
    if (bi->biCompression != BI_RGB && bi->biCompression != BI_BITFIELDS) return NULL;
    if (bi->biBitCount != 24 && bi->biBitCount != 32) return NULL;
    uint32_t w = (uint32_t)bi->biWidth;
    int top_down = bi->biHeight < 0;
    uint32_t h = (uint32_t)(top_down ? -bi->biHeight : bi->biHeight);
    if (w > 16384 || h > 16384) return NULL;
    size_t palette_bytes = (bi->biCompression == BI_BITFIELDS && bi->biSize == sizeof(BITMAPINFOHEADER)) ? 12 : (size_t)bi->biClrUsed * 4;
    size_t hdr_bytes = (size_t)bi->biSize + palette_bytes;
    size_t bpp = bi->biBitCount / 8;
    size_t stride = ((size_t)w * bpp + 3) & ~(size_t)3;
    if (hdr_bytes + stride * h > dib_size) return NULL;
    const uint8_t *pixels = (const uint8_t *)dib + hdr_bytes;
    uint8_t *rgba = (uint8_t *)malloc((size_t)w * h * 4);
    if (!rgba) return NULL;
    for (uint32_t y = 0; y < h; y++) {
        uint32_t src_y = top_down ? y : (h - 1 - y);
        const uint8_t *src = pixels + src_y * stride;
        uint8_t *dst = rgba + (size_t)y * w * 4;
        for (uint32_t x = 0; x < w; x++) {
            dst[x * 4 + 0] = src[x * bpp + 2];
            dst[x * 4 + 1] = src[x * bpp + 1];
            dst[x * 4 + 2] = src[x * bpp + 0];
            dst[x * 4 + 3] = (bpp == 4) ? src[x * bpp + 3] : 255;
        }
    }
    uint8_t *png = zwb_encode_png_rgba(rgba, w, h, out_len);
    free(rgba);
    return png;
}

static int open_sys_clipboard(HWND owner) {
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(owner)) return 1;
        Sleep(2);
    }
    return 0;
}

static uint8_t *pack_hdrop_files(HDROP drop, size_t *out_len) {
    UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, NULL, 0);
    size_t cap = 4 + (size_t)count * 64;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return NULL;
    size_t pos = 4;
    uint32_t packed_count = 0;
    for (UINT i = 0; i < count; i++) {
        UINT wlen = DragQueryFileW(drop, i, NULL, 0);
        wchar_t *wp = (wchar_t *)malloc(((size_t)wlen + 1) * sizeof(wchar_t));
        if (!wp) continue;
        DragQueryFileW(drop, i, wp, wlen + 1);
        size_t ulen = 0;
        char *u8 = zwb_wide_to_utf8(wp, (int)wlen, &ulen);
        free(wp);
        if (!u8) continue;
        while (pos + 4 + ulen > cap) {
            cap *= 2;
            uint8_t *nb = (uint8_t *)realloc(buf, cap);
            if (!nb) { free(u8); free(buf); return NULL; }
            buf = nb;
        }
        uint32_t n32 = (uint32_t)ulen;
        memcpy(buf + pos, &n32, 4); pos += 4;
        memcpy(buf + pos, u8, ulen); pos += ulen;
        free(u8);
        packed_count++;
    }
    memcpy(buf, &packed_count, 4);
    if (out_len) *out_len = pos;
    return buf;
}

// ---- Clipboard public API ----

int32_t zwb_pb_open(uint32_t kind, const uint8_t *name, size_t name_len, uint64_t *out_pb) {
    if (!out_pb) return ZWB_PB_INVALID;
    ZwbPasteboard *pb = (ZwbPasteboard *)calloc(1, sizeof(*pb));
    if (!pb) return ZWB_PB_INVALID;
    pb->kind = kind ? kind : ZWB_PB_KIND_GENERAL;
    pb->change_count = 1;
    if (name && name_len > 0) {
        pb->name = (char *)malloc(name_len + 1);
        if (pb->name) { memcpy(pb->name, name, name_len); pb->name[name_len] = '\0'; }
    }
    *out_pb = (uint64_t)(uintptr_t)pb;
    return ZWB_PB_OK;
}

void zwb_pb_close(uint64_t handle) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb) return;
    free(pb->name);
    free(pb->text);
    free(pb->image_png);
    free(pb->files_packed);
    free(pb);
}

int32_t zwb_pb_change_count(uint64_t handle, int64_t *out_change) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb || !out_change) return ZWB_PB_INVALID;
    *out_change = (pb->kind == ZWB_PB_KIND_GENERAL) ? (int64_t)GetClipboardSequenceNumber() : pb->change_count;
    return ZWB_PB_OK;
}

int32_t zwb_pb_types(uint64_t handle, uint32_t *out_mask, int64_t *out_change) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb || !out_mask) return ZWB_PB_INVALID;
    uint32_t mask = 0;
    if (pb->kind == ZWB_PB_KIND_GENERAL) {
        if (IsClipboardFormatAvailable(CF_UNICODETEXT)) mask |= (1u << 0);
        if (IsClipboardFormatAvailable(cf_png()) || IsClipboardFormatAvailable(CF_DIB) || IsClipboardFormatAvailable(CF_DIBV5)) mask |= (1u << 3);
        if (IsClipboardFormatAvailable(CF_HDROP)) mask |= (1u << 4);
        if (out_change) *out_change = (int64_t)GetClipboardSequenceNumber();
    } else {
        if (pb->text_len > 0) mask |= (1u << 0);
        if (pb->image_len > 0) mask |= (1u << 3);
        if (pb->files_len > 0) mask |= (1u << 4);
        if (out_change) *out_change = pb->change_count;
    }
    *out_mask = mask;
    return ZWB_PB_OK;
}

int32_t zwb_pb_clear(uint64_t handle, int64_t expect_change, int64_t *out_change) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb) return ZWB_PB_INVALID;
    int64_t cur = 0;
    zwb_pb_change_count(handle, &cur);
    if (expect_change >= 0 && cur != expect_change) return ZWB_PB_CHANGED;
    if (pb->kind == ZWB_PB_KIND_GENERAL) {
        if (!open_sys_clipboard(zwb_msg_window())) return ZWB_PB_INVALID;
        EmptyClipboard();
        CloseClipboard();
        if (out_change) *out_change = (int64_t)GetClipboardSequenceNumber();
    } else {
        free(pb->text); pb->text = NULL; pb->text_len = 0;
        free(pb->image_png); pb->image_png = NULL; pb->image_len = 0;
        free(pb->files_packed); pb->files_packed = NULL; pb->files_len = 0;
        pb->change_count++;
        if (out_change) *out_change = pb->change_count;
    }
    return ZWB_PB_OK;
}

uint64_t zwb_pb_name(uint64_t handle, uint8_t *out, size_t cap, int32_t *out_status) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb) { if (out_status) *out_status = ZWB_PB_INVALID; return 0; }
    const char *src = pb->name ? pb->name : (pb->kind == ZWB_PB_KIND_GENERAL ? "general" : "private");
    size_t n = strlen(src);
    if (out && cap > 0) memcpy(out, src, n < cap ? n : cap);
    if (out_status) *out_status = ZWB_PB_OK;
    return (uint64_t)n;
}

int32_t zwb_pb_write_text(uint64_t handle, const uint8_t *text, size_t len, int64_t expect_change, int64_t *out_change) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb) return ZWB_PB_INVALID;
    if (len > ZWB_PB_MAX_BYTES) return ZWB_PB_LIMIT;
    int64_t cur = 0;
    zwb_pb_change_count(handle, &cur);
    if (expect_change >= 0 && cur != expect_change) return ZWB_PB_CHANGED;
    if (pb->kind != ZWB_PB_KIND_GENERAL) {
        free(pb->text);
        pb->text = (char *)malloc(len + 1);
        if (!pb->text) return ZWB_PB_INVALID;
        if (len && text) memcpy(pb->text, text, len);
        pb->text[len] = '\0';
        pb->text_len = len;
        pb->change_count++;
        if (out_change) *out_change = pb->change_count;
        return ZWB_PB_OK;
    }
    size_t wlen = 0;
    wchar_t *w = zwb_utf8_to_wide(text, len, &wlen);
    if (!w) return ZWB_PB_INVALID;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (wlen + 1) * sizeof(wchar_t));
    if (!mem) { free(w); return ZWB_PB_INVALID; }
    void *dst = GlobalLock(mem);
    if (dst) { memcpy(dst, w, (wlen + 1) * sizeof(wchar_t)); GlobalUnlock(mem); }
    free(w);
    if (!open_sys_clipboard(zwb_msg_window())) { GlobalFree(mem); return ZWB_PB_INVALID; }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, mem)) { GlobalFree(mem); CloseClipboard(); return ZWB_PB_INVALID; }
    CloseClipboard();
    if (out_change) *out_change = (int64_t)GetClipboardSequenceNumber();
    return ZWB_PB_OK;
}

uint64_t zwb_pb_read_text(uint64_t handle, uint8_t *out, size_t cap, int64_t *out_change, int32_t *out_status) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb) { if (out_status) *out_status = ZWB_PB_INVALID; return 0; }
    if (pb->kind != ZWB_PB_KIND_GENERAL) {
        if (out_change) *out_change = pb->change_count;
        if (!pb->text || pb->text_len == 0) { if (out_status) *out_status = ZWB_PB_UNAVAILABLE; return 0; }
        size_t n = pb->text_len < cap ? pb->text_len : cap;
        if (out && n) memcpy(out, pb->text, n);
        if (out_status) *out_status = ZWB_PB_OK;
        return (uint64_t)n;
    }
    if (!open_sys_clipboard(zwb_msg_window())) { if (out_status) *out_status = ZWB_PB_INVALID; return 0; }
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) { CloseClipboard(); if (out_status) *out_status = ZWB_PB_UNAVAILABLE; return 0; }
    const wchar_t *w = (const wchar_t *)GlobalLock(h);
    if (!w) { CloseClipboard(); if (out_status) *out_status = ZWB_PB_UNAVAILABLE; return 0; }
    size_t ulen = 0;
    char *u8 = zwb_wide_to_utf8(w, (int)wcslen(w), &ulen);
    GlobalUnlock(h);
    CloseClipboard();
    if (!u8) { if (out_status) *out_status = ZWB_PB_INVALID; return 0; }
    size_t n = ulen < cap ? ulen : cap;
    if (out && n) memcpy(out, u8, n);
    free(u8);
    if (out_change) *out_change = (int64_t)GetClipboardSequenceNumber();
    if (out_status) *out_status = ZWB_PB_OK;
    return (uint64_t)n;
}

int32_t zwb_pb_hold(uint64_t handle, uint32_t kind, uint64_t *need) {
    ZwbPasteboard *pb = (ZwbPasteboard *)(uintptr_t)handle;
    if (!pb || !need) return ZWB_PB_INVALID;
    free(g_held); g_held = NULL; g_held_len = 0; *need = 0;
    if (pb->kind != ZWB_PB_KIND_GENERAL) {
        const uint8_t *src = (kind == ZWB_PB_REP_IMAGE) ? pb->image_png : pb->files_packed;
        size_t len = (kind == ZWB_PB_REP_IMAGE) ? pb->image_len : pb->files_len;
        if (!src || len == 0) return ZWB_PB_UNAVAILABLE;
        g_held = (uint8_t *)malloc(len);
        if (!g_held) return ZWB_PB_INVALID;
        memcpy(g_held, src, len); g_held_len = len; *need = (uint64_t)len;
        return ZWB_PB_OK;
    }
    if (!open_sys_clipboard(zwb_msg_window())) return ZWB_PB_INVALID;
    if (kind == ZWB_PB_REP_FILE_URLS) {
        HANDLE h = GetClipboardData(CF_HDROP);
        if (!h) { CloseClipboard(); return ZWB_PB_UNAVAILABLE; }
        g_held = pack_hdrop_files((HDROP)h, &g_held_len);
        CloseClipboard();
        if (!g_held) return ZWB_PB_UNAVAILABLE;
        *need = (uint64_t)g_held_len;
        return ZWB_PB_OK;
    }
    if (kind == ZWB_PB_REP_IMAGE) {
        UINT fpng = cf_png();
        HANDLE h = GetClipboardData(fpng);
        if (h) {
            size_t sz = GlobalSize(h);
            void *p = GlobalLock(h);
            if (p && sz > 0) {
                g_held = (uint8_t *)malloc(sz);
                if (g_held) { memcpy(g_held, p, sz); g_held_len = sz; }
            }
            if (p) GlobalUnlock(h);
        } else {
            HANDLE hd = GetClipboardData(CF_DIB);
            if (hd) {
                size_t sz = GlobalSize(hd);
                void *p = GlobalLock(hd);
                if (p && sz > 0) g_held = zwb_dib_to_png(p, sz, &g_held_len);
                if (p) GlobalUnlock(hd);
            }
        }
        CloseClipboard();
        if (!g_held || g_held_len == 0) return ZWB_PB_UNAVAILABLE;
        *need = (uint64_t)g_held_len;
        return ZWB_PB_OK;
    }
    CloseClipboard();
    return ZWB_PB_UNAVAILABLE;
}

int32_t zwb_held_take(uint8_t *out, size_t cap) {
    if (!g_held || !out || cap < g_held_len) return ZWB_PB_INVALID;
    memcpy(out, g_held, g_held_len);
    free(g_held); g_held = NULL; g_held_len = 0;
    return ZWB_PB_OK;
}

// ---- Pure C11 COM IDropTarget ----

typedef struct ZwbDropTarget {
    IDropTarget iface;
    LONG ref_count;
    ZwbWin *win;
    uint32_t cur_kinds;
} ZwbDropTarget;

static uint32_t dataobj_kinds(IDataObject *obj) {
    uint32_t kinds = 0;
    FORMATETC fe_drop = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    if (obj && IDataObject_QueryGetData(obj, &fe_drop) == S_OK) kinds |= ZWB_DROP_FILES;
    FORMATETC fe_png = { (CLIPFORMAT)cf_png(), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    FORMATETC fe_dib = { CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    if (obj && (IDataObject_QueryGetData(obj, &fe_png) == S_OK || IDataObject_QueryGetData(obj, &fe_dib) == S_OK)) {
        kinds |= ZWB_DROP_IMAGE;
    }
    return kinds;
}

static HRESULT STDMETHODCALLTYPE dt_qi(IDropTarget *self, REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDropTarget)) {
        *ppv = self;
        IDropTarget_AddRef(self);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dt_addref(IDropTarget *self) {
    return (ULONG)InterlockedIncrement(&((ZwbDropTarget *)self)->ref_count);
}

static ULONG STDMETHODCALLTYPE dt_release(IDropTarget *self) {
    ZwbDropTarget *dt = (ZwbDropTarget *)self;
    LONG c = InterlockedDecrement(&dt->ref_count);
    if (c == 0) free(dt);
    return (ULONG)c;
}

static void dt_client_pt(ZwbWin *w, POINTL pt, float *ox, float *oy) {
    POINT p = { pt.x, pt.y };
    if (w && w->hwnd) ScreenToClient(w->hwnd, &p);
    float s = (w && w->scale > 0.0f) ? w->scale : 1.0f;
    *ox = (float)p.x / s;
    *oy = (float)p.y / s;
}

static HRESULT STDMETHODCALLTYPE dt_enter(IDropTarget *self, IDataObject *obj, DWORD key, POINTL pt, DWORD *eff) {
    (void)key;
    ZwbDropTarget *dt = (ZwbDropTarget *)self;
    dt->cur_kinds = dataobj_kinds(obj);
    float x = 0, y = 0;
    dt_client_pt(dt->win, pt, &x, &y);
    uint32_t ok = (dt->win && dt->win->host.drop_update && dt->cur_kinds)
        ? dt->win->host.drop_update(dt->win->host.user, x, y, dt->cur_kinds) : 0u;
    if (eff) *eff = ok ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dt_over(IDropTarget *self, DWORD key, POINTL pt, DWORD *eff) {
    (void)key;
    ZwbDropTarget *dt = (ZwbDropTarget *)self;
    float x = 0, y = 0;
    dt_client_pt(dt->win, pt, &x, &y);
    uint32_t ok = (dt->win && dt->win->host.drop_update && dt->cur_kinds)
        ? dt->win->host.drop_update(dt->win->host.user, x, y, dt->cur_kinds) : 0u;
    if (eff) *eff = ok ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE dt_leave(IDropTarget *self) {
    ZwbDropTarget *dt = (ZwbDropTarget *)self;
    if (dt->win && dt->win->host.drop_leave) dt->win->host.drop_leave(dt->win->host.user);
    dt->cur_kinds = 0;
    return S_OK;
}

static void append_drop_item(uint8_t **buf, size_t *len, size_t *cap, uint32_t kind, const uint8_t *data, uint32_t dlen) {
    while (*len + 8 + dlen > *cap) {
        size_t ncap = (*cap == 0) ? 256 : (*cap * 2);
        while (*len + 8 + dlen > ncap) ncap *= 2;
        uint8_t *nb = (uint8_t *)realloc(*buf, ncap);
        if (!nb) return;
        *buf = nb;
        *cap = ncap;
    }
    memcpy(*buf + *len, &kind, 4); *len += 4;
    memcpy(*buf + *len, &dlen, 4); *len += 4;
    if (dlen && data) { memcpy(*buf + *len, data, dlen); *len += dlen; }
}

static HRESULT STDMETHODCALLTYPE dt_drop(IDropTarget *self, IDataObject *obj, DWORD key, POINTL pt, DWORD *eff) {
    (void)key;
    ZwbDropTarget *dt = (ZwbDropTarget *)self;
    if (!dt->win || !dt->win->host.drop_perform || !obj) {
        if (eff) *eff = DROPEFFECT_NONE;
        return S_OK;
    }
    float x = 0, y = 0;
    dt_client_pt(dt->win, pt, &x, &y);
    uint8_t *items = NULL;
    size_t items_len = 0, items_cap = 0;
    uint32_t count = 0, kinds = 0;

    STGMEDIUM sm;
    FORMATETC fe_drop = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    if (IDataObject_GetData(obj, &fe_drop, &sm) == S_OK) {
        HDROP hd = (HDROP)sm.hGlobal;
        UINT nf = DragQueryFileW(hd, 0xFFFFFFFFu, NULL, 0);
        for (UINT i = 0; i < nf; i++) {
            UINT wlen = DragQueryFileW(hd, i, NULL, 0);
            wchar_t *wp = (wchar_t *)malloc(((size_t)wlen + 1) * sizeof(wchar_t));
            if (!wp) continue;
            DragQueryFileW(hd, i, wp, wlen + 1);
            size_t ulen = 0;
            char *u8 = zwb_wide_to_utf8(wp, (int)wlen, &ulen);
            free(wp);
            if (u8) {
                append_drop_item(&items, &items_len, &items_cap, ZWB_DROP_FILES, (const uint8_t *)u8, (uint32_t)ulen);
                count++;
                kinds |= ZWB_DROP_FILES;
                free(u8);
            }
        }
        ReleaseStgMedium(&sm);
    }

    FORMATETC fe_png = { (CLIPFORMAT)cf_png(), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    if (IDataObject_GetData(obj, &fe_png, &sm) == S_OK) {
        size_t sz = GlobalSize(sm.hGlobal);
        void *p = GlobalLock(sm.hGlobal);
        if (p && sz > 0) {
            append_drop_item(&items, &items_len, &items_cap, ZWB_DROP_IMAGE, (const uint8_t *)p, (uint32_t)sz);
            count++;
            kinds |= ZWB_DROP_IMAGE;
        }
        if (p) GlobalUnlock(sm.hGlobal);
        ReleaseStgMedium(&sm);
    } else {
        FORMATETC fe_dib = { CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        if (IDataObject_GetData(obj, &fe_dib, &sm) == S_OK) {
            size_t sz = GlobalSize(sm.hGlobal);
            void *p = GlobalLock(sm.hGlobal);
            size_t png_len = 0;
            uint8_t *png = (p && sz > 0) ? zwb_dib_to_png(p, sz, &png_len) : NULL;
            if (png && png_len > 0) {
                append_drop_item(&items, &items_len, &items_cap, ZWB_DROP_IMAGE, png, (uint32_t)png_len);
                count++;
                kinds |= ZWB_DROP_IMAGE;
                free(png);
            }
            if (p) GlobalUnlock(sm.hGlobal);
            ReleaseStgMedium(&sm);
        }
    }

    uint32_t accepted = count > 0
        ? dt->win->host.drop_perform(dt->win->host.user, x, y, kinds, count, items, (uint32_t)items_len)
        : 0u;
    free(items);
    dt->cur_kinds = 0;
    if (eff) *eff = accepted ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    return S_OK;
}

static IDropTargetVtbl g_dt_vtbl = { dt_qi, dt_addref, dt_release, dt_enter, dt_over, dt_leave, dt_drop };

void zwb_dnd_attach(ZwbWin *w) {
    if (!w || !w->hwnd || w->drop_registered) return;
    if (!g_ole_inited) {
        OleInitialize(NULL);
        g_ole_inited = 1;
    }
    ZwbDropTarget *dt = (ZwbDropTarget *)calloc(1, sizeof(*dt));
    if (!dt) return;
    dt->iface.lpVtbl = &g_dt_vtbl;
    dt->ref_count = 1;
    dt->win = w;
    if (SUCCEEDED(RegisterDragDrop(w->hwnd, &dt->iface))) {
        w->drop_registered = 1;
        w->drop_target = dt;
    } else {
        free(dt);
    }
}

void zwb_dnd_detach(ZwbWin *w) {
    if (!w || !w->drop_registered) return;
    if (w->hwnd) RevokeDragDrop(w->hwnd);
    if (w->drop_target) {
        ZwbDropTarget *dt = (ZwbDropTarget *)w->drop_target;
        dt->win = NULL;
        IDropTarget_Release(&dt->iface);
    }
    w->drop_target = NULL;
    w->drop_registered = 0;
}
