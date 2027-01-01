#!/usr/bin/python3
"""Checks the frame that pkg/zrowui_ui/c/linux_frame.c draws around a window: what stands on the display with the picture of the app in it, pixel by pixel.

    /usr/bin/python3 tools/linux/frame_check.py

No compositor: the functions of libwayland are played here, and the surfaces are laid over each other as one would. Needs gcc."""
import ctypes as C, os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = ROOT + "/pkg/zrowui_ui/c"
HARNESS = r"""
#define ZLX_TABLES
#include "linux_frame.c"
#include <stdarg.h>
#include <stdlib.h>

typedef struct fake { const void *kind; int fd, x, y, w, h; bool below; struct fake *shown; uint32_t *px; } fake;
zlx_wl_fns zlx_wl;
zlx_state zlx;
zlx_win zlx_wins[ZLX_WINDOWS];
static int region_subs, input_cuts, input_rects[64][4], region_rects[64][4];
static bool input_null, opaque_null;

static void request(void *to, uint32_t op, ...) {
    fake *f = to;
    va_list a;
    va_start(a, op);
    if (f->kind == &zlx_wl_subsurface && op == wl_subsurface_set_position) { f->x = va_arg(a, int); f->y = va_arg(a, int); }
    if (f->kind == &zlx_wl_subsurface && op == wl_subsurface_place_below) f->below = true;
    if (f->kind == &zlx_wl_surface && op == wl_surface_attach) f->shown = va_arg(a, void *);
    if (f->kind == &zlx_wl_region && op == wl_region_add) region_subs = 0;
    if (f->kind == &zlx_wl_region && op == wl_region_subtract) {
        int rx = va_arg(a, int), ry = va_arg(a, int), rw = va_arg(a, int), rh = va_arg(a, int);
        if (region_subs < 64) { region_rects[region_subs][0] = rx; region_rects[region_subs][1] = ry; region_rects[region_subs][2] = rw; region_rects[region_subs][3] = rh; }
        region_subs++;
    }
    if (f->kind == &zlx_wl_surface && op == wl_surface_set_opaque_region) {
        void *r = va_arg(a, void *);
        opaque_null = r == NULL;
    }
    if (f->kind == &zlx_wl_surface && op == wl_surface_set_input_region) {
        void *r = va_arg(a, void *);
        input_null = r == NULL;
        input_cuts = r ? region_subs : 0;
        if (r) memcpy(input_rects, region_rects, (size_t)(region_subs < 64 ? region_subs : 64) * sizeof(input_rects[0]));
    }
    va_end(a);
}
static void *made(void *by, uint32_t op, const struct wl_interface *kind, ...) {
    fake *f = calloc(1, sizeof *f);
    va_list a;
    (void)op;
    f->kind = kind;
    va_start(a, kind);
    (void)va_arg(a, void *);
    if (kind == &zlx_wl_shm_pool) f->fd = dup(va_arg(a, int));
    if (kind == &zlx_wl_buffer) {
        (void)va_arg(a, int);
        f->w = va_arg(a, int);
        f->h = va_arg(a, int);
        f->px = mmap(NULL, (size_t)f->w * (size_t)f->h * 4u, PROT_READ, MAP_SHARED, ((fake *)by)->fd, 0);
        close(((fake *)by)->fd);
    }
    va_end(a);
    return f;
}
static uint32_t version(void *p) { (void)p; return 6u; }
void zlx_listen(void *p, zlx_dispatcher fn) { (void)p; (void)fn; }
void zlx_drop(void **p, int32_t op) { (void)op; *p = NULL; }
int zlx_memory(size_t size, void **map) {
    char path[] = "/tmp/zrowui-frame-XXXXXX";
    int fd = mkstemp(path);
    unlink(path);
    if (fd < 0 || ftruncate(fd, (off_t)size) != 0) return -1;
    *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    return fd;
}

static fake any[8];
static zlx_win win;
// `state`: 0 free, 1 maximized, 2 tiled, 3 fullscreen, 4 the app draws into the title bar, 5 the desktop draws the frame.
void setup(uint32_t w, uint32_t h, float scale, int state, uint32_t ground) {
    zlx_wl.wl_proxy_marshal = request;
    zlx_wl.wl_proxy_marshal_constructor = made;
    zlx_wl.wl_proxy_get_version = version;
    zlx.compositor = &any[0]; zlx.subcompositor = &any[1]; zlx.shm = &any[2]; zlx.viewporter = &any[3];
    any[4].kind = &zlx_wl_surface;
    win.surface = &any[4];
    win.hosted = state == 6 ? 0u : 1u;
    win.w = w; win.h = h; win.scale = scale; win.bg = ground;
    win.own_frame = state != 5; win.active = true;
    win.maximized = state == 1; win.tiled = state == 2; win.fullscreen = state == 3; win.titlebar = state == 4;
    zlx_frame_put(&win);
}
void colour(uint32_t rgb) { zlx_frame_colour(&win, rgb); }
int opaque_is_null(void) { return opaque_null ? 1 : 0; }
int input_subs(void) { return input_cuts; }
int input_is_null(void) { return input_null ? 1 : 0; }
int input_has_point(int x, int y) {
    if (input_null) return 1;
    for (int i = 0; i < input_cuts && i < 64; i++) {
        int rx = input_rects[i][0], ry = input_rects[i][1], rw = input_rects[i][2], rh = input_rects[i][3];
        if (x >= rx && x < rx + rw && y >= ry && y < ry + rh) return 0;
    }
    return 1;
}
float corner_radius(void) { return win.corner_r; }
uint32_t hit_bottom(float wx, float wy) {
    const zlx_piece *p = &win.pieces[BOTTOM];
    return zlx_frame_hit(&win, p->surface, wx - (float)p->x, wy - (float)p->y);
}

static void lay(float *out, uint32_t c) { float a = (float)(c >> 24) / 255.0f; for (int i = 0; i < 3; i++) out[i] = (float)(c >> (16 - 8 * i) & 255u) / 255.0f + out[i] * (1.0f - a); }
static void lay_pieces(float *out, float x, float y, bool below) {
    for (int i = 0; i < ZLX_PIECES; i++) {
        const zlx_piece *p = &win.pieces[i];
        if (!p->shown || ((fake *)p->sub)->below != below) continue;
        const fake *at = p->sub, *b = ((fake *)p->surface)->shown;
        float u = (x - (float)at->x) / (float)p->w, v = (y - (float)at->y) / (float)p->h;
        if (u < 0.0f || v < 0.0f || u >= 1.0f || v >= 1.0f) continue;
        // Between the four pixels around it, as a compositor does for one that is stretched.
        float fx = u * (float)b->w - 0.5f, fy = v * (float)b->h - 0.5f, sum[4] = { 0 };
        int ix = (int)floorf(fx), iy = (int)floorf(fy);
        for (int k = 0; k < 4; k++) {
            int cx = ix + (k & 1), cy = iy + (k >> 1);
            float part = (k & 1 ? fx - (float)ix : 1.0f - fx + (float)ix) * (k >> 1 ? fy - (float)iy : 1.0f - fy + (float)iy);
            cx = cx < 0 ? 0 : cx >= b->w ? b->w - 1 : cx;
            cy = cy < 0 ? 0 : cy >= b->h ? b->h - 1 : cy;
            uint32_t c = b->px[cy * b->w + cx];
            for (int i = 0; i < 4; i++) sum[i] += part * (float)(c >> (24 - 8 * i) & 255u);
        }
        for (int i = 0; i < 3; i++) out[i] = sum[1 + i] / 255.0f + out[i] * (1.0f - sum[0] / 255.0f);
    }
}
// The pixel at `x`, `y` of the content, over a desktop of one colour. The app fills its picture with `app`, 0xRRGGBB.
void shown(int x, int y, uint32_t desktop, uint32_t app, float *out) {
    int w = (int)((float)win.w * win.scale + 0.5f), h = (int)((float)win.h * win.scale + 0.5f);
    float px = ((float)x + 0.5f) / win.scale, py = ((float)y + 0.5f) / win.scale;
    lay(out, desktop | 0xFF000000u);
    lay_pieces(out, px, py, true);
    uint32_t up = (uint32_t)(h - 1 - y);
    int left_out = y >= 0 && y < h ? (int)zlx_corner_inset(win.corner_r, up, (uint32_t)(w / 2)) : 0;
    if (y >= 0 && y < h && x >= left_out && x < w - left_out) lay(out, app | 0xFF000000u);
    lay_pieces(out, px, py, false);
}
"""

with tempfile.TemporaryDirectory() as tmp:
    open(tmp + "/h.c", "w").write(HARNESS)
    subprocess.run(["gcc", "-std=gnu17", "-O1", "-shared", "-fPIC", "-Wall", "-Werror", "-I", SRC, tmp + "/h.c", "-o", tmp + "/h.so", "-lm"], check=True)
    lib = C.CDLL(tmp + "/h.so")
lib.setup.argtypes = [C.c_uint32, C.c_uint32, C.c_float, C.c_int, C.c_uint32]
lib.corner_radius.restype = C.c_float
lib.hit_bottom.argtypes = [C.c_float, C.c_float]
lib.hit_bottom.restype = C.c_uint32
DESKTOP, GROUND_BGR, APP_RGB, BAR = 0xEEEEEE, 0x1144AA, 0xAA4411, 36
W, H = 240, 180
failed = total = 0


def check(ok, what):
    global failed, total
    total += 1
    failed += not ok
    print(("ok    " if ok else "WRONG ") + what)


def at(x, y, desktop=DESKTOP):
    out = (C.c_float * 3)()
    lib.shown(x, y, desktop, APP_RGB, out)
    return (out[0], out[1], out[2])


def diff(a, b):
    return max(abs(a[i] - b[i]) for i in range(3))


APP_F = (((APP_RGB >> 16) & 255) / 255.0, ((APP_RGB >> 8) & 255) / 255.0, (APP_RGB & 255) / 255.0)
DESK_F = (((DESKTOP >> 16) & 255) / 255.0, ((DESKTOP >> 8) & 255) / 255.0, (DESKTOP & 255) / 255.0)


for s in (1.0, 1.25, 4 / 3, 1.5, 1.75, 2.0, 3.0):
    lib.setup(W, H, s, 0, GROUND_BGR)
    w, h, bar, side, edge = round(W * s), round(H * s), round(BAR * s), round(10 * s), round(14 * s)
    far = range(-edge + 1, side)
    # Where a piece has no whole number of pixels it is stretched a little, and the upper one not as the lower one.
    near = 0.02 if s * 2 == int(s * 2) else 0.15
    worst = max(diff(at(x, h - 1 - y), at(x, y - bar)) for x in far for y in far)
    check(worst <= near, f"{s:.2f}: the lower left corner is the upper one upside down (off by {worst:.2f})")
    worst = max(diff(at(w - 1 - x, h - 1 - y), at(x, h - 1 - y)) for x in far for y in far)
    upper = max(diff(at(w - 1 - x, y - bar), at(x, y - bar)) for x in far for y in far)
    check(worst <= upper + 0.02, f"{s:.2f}: the lower right corner is the left one turned around, as above (off by {worst:.2f}, {upper:.2f} there)")
    check(diff(at(0, h - 1), DESK_F) < 0.35 and diff(at(w - 1, h - 1), DESK_F) < 0.35, f"{s:.2f}: the desktop shows in the lower corners")
    whole = all(diff(at(x, y), APP_F) < 0.01 for x in range(side, w - side) for y in range(h - side, h)) and \
        all(diff(at(x, y), APP_F) < 0.01 for x in (0, w - 1) for y in range(0, h - side))
    check(whole, f"{s:.2f}: nothing else of the app is missing")
    check(lib.opaque_is_null() and not lib.input_is_null() and not lib.input_has_point(0, H - 1) and not lib.input_has_point(W - 1, H - 1) and lib.input_has_point(W // 2, H - 1) and lib.input_has_point(10, H - 1),
          f"{s:.2f}: opaque region is NULL and input region cuts only outer lower corners")
    check(abs(lib.corner_radius() - 10.0 * s) < 0.01, f"{s:.2f}: corner radius is {10.0 * s}")
    check(lib.hit_bottom(0.5, H - 0.5) == 6 and lib.hit_bottom(W - 0.5, H - 0.5) == 10 and lib.hit_bottom(W / 2.0, H - 0.5) == 0,
          f"{s:.2f}: bottom piece resizes corners and never hits titlebar buttons")

for state, name in ((1, "maximized"), (2, "tiled"), (3, "fullscreen"), (4, "title bar of the app"), (5, "frame of the desktop"), (6, "unhosted desktop window")):
    for s in (1.0, 1.25, 1.5, 2.0):
        lib.setup(W, H, 1.0, 0, GROUND_BGR)
        lib.setup(W, H, s, state, GROUND_BGR)
        w, h = round(W * s), round(H * s)
        square = all(diff(at(x, y), APP_F) < 0.01 for x in (0, 1, w - 2, w - 1) for y in (h - 2, h - 1))
        shadow_ok = (diff(at(-1, h - 1), DESK_F) < 0.01 and diff(at(0, h), DESK_F) < 0.01) if state != 6 else True
        check(square and shadow_ok and lib.corner_radius() == 0.0 and lib.input_is_null() and lib.opaque_is_null(),
              f"{s}, {name}: square, without a shadow, full input region")
        # Transition back to floating restores rounding and input cutouts.
        if state in (1, 2):
            lib.setup(W, H, s, 0, GROUND_BGR)
            check(abs(lib.corner_radius() - 10.0 * s) < 0.01 and not lib.input_is_null() and lib.opaque_is_null(), f"{s}, {name} -> floating: restored")

lib.setup(W, H, 2.0, 0, 0xFFFFFF)
lib.colour(GROUND_BGR)
check(diff(at(6, H * 2 - 7), at(6, -BAR * 2 + 6)) < 0.02, "a new colour reaches the lower corners (BGR vs RGB match)")
print(f"{total - failed} of {total}")
sys.exit(failed > 0)
