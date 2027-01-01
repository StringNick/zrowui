// The frame of a window on a desktop that draws none for it (GNOME, Weston): a bar with buttons, a shadow, and edges to pull. Four surfaces around the one of
// the app, in the color of the app. The lower one lies under the app, which leaves its lower corners out (`zlx_win.corner_r`), so that the round edge shows there.
#if defined(__linux__) && !defined(__ANDROID__)
#include "linux_host.h"

#include <math.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { TOP, LEFT, RIGHT, BOTTOM };
enum { RADIUS = 10, BUTTON_STEP = 32, BUTTON_EDGE = 22, BUTTON_R = 11 };
enum { EDGE_TOP = 1, EDGE_BOTTOM = 2, EDGE_LEFT = 4, EDGE_RIGHT = 8 };

static bool has_bar(const zlx_win *o) { return o->own_frame && !o->titlebar && zlx.subcompositor && !o->fullscreen; }
static bool has_edges(const zlx_win *o) { return has_bar(o) && !o->maximized && !o->tiled; }
// Only hosted windows sync corner radius per frame; desktop_* windows stay square at the bottom so frame and buffer never diverge.
static bool has_round_bottom(const zlx_win *o) { return o->hosted != 0u && has_edges(o); }
uint32_t zlx_frame_bar(const zlx_win *o) { return has_bar(o) ? ZLX_BAR : 0u; }

static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

// How far a point is outside of the window, whose corners are round.
static float outside(const zlx_win *o, float x, float y) {
    float w = (float)o->w, top = -(float)ZLX_BAR, bottom = (float)o->h, r = has_edges(o) ? (float)RADIUS : 0.0f;
    float cx = w * 0.5f, dx = fabsf(x - cx) - w * 0.5f;
    float dy = y < (top + bottom) * 0.5f ? top - y : y - bottom;
    if (y >= (top + bottom) * 0.5f && !has_round_bottom(o)) r = 0.0f;
    dx += r;
    dy += r;
    float ax = dx > 0.0f ? dx : 0.0f, ay = dy > 0.0f ? dy : 0.0f;
    float in = dx > dy ? dx : dy;
    return sqrtf(ax * ax + ay * ay) + (in < 0.0f ? in : 0.0f) - r;
}

static float to_line(float x, float y, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, t = clamp01(((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy));
    return hypotf(x - x0 - t * dx, y - y0 - t * dy);
}

static float to_box(float x, float y, float r) {
    float ax = fabsf(x), ay = fabsf(y), d = (ax > ay ? ax : ay) - r;
    return fabsf(d);
}

static float button_x(const zlx_win *o, uint32_t hit) { return (float)o->w - BUTTON_EDGE - (float)((ZLX_HIT_CLOSE - hit) * BUTTON_STEP); }

// How much of the ink of the buttons is at a point of the bar.
static float ink(const zlx_win *o, float x, float y, float px) {
    float most = 0.0f, cy = -(float)ZLX_BAR * 0.5f;
    for (uint32_t hit = ZLX_HIT_MIN; hit <= ZLX_HIT_CLOSE; hit++) {
        float bx = x - button_x(o, hit), by = y - cy;
        if (fabsf(bx) > BUTTON_R + 1.0f) continue;
        float d = hit == ZLX_HIT_MIN ? to_line(bx, by, -4.0f, 0.0f, 4.0f, 0.0f)
                : hit == ZLX_HIT_MAX ? to_box(bx, by, o->maximized ? 3.0f : 4.0f)
                : fminf(to_line(bx, by, -4.0f, -4.0f, 4.0f, 4.0f), to_line(bx, by, -4.0f, 4.0f, 4.0f, -4.0f));
        float a = clamp01((0.6f - d) * px + 0.5f) * (o->active ? 0.85f : 0.45f);
        if (o->hover == hit) a = fmaxf(a, 0.13f * clamp01((BUTTON_R - hypotf(bx, by)) * px + 0.5f));
        most = fmaxf(most, a);
    }
    return most;
}

static uint32_t colour_at(const zlx_win *o, float x, float y, float px, const float *bg, float light) {
    float d = outside(o, x, y), cover = has_edges(o) ? clamp01(0.5f - d * px) : 1.0f, shade = 0.0f;
    if (cover < 1.0f && d < (float)ZLX_MARGIN) {
        float far = 1.0f - fmaxf(d, 0.0f) / (float)ZLX_MARGIN;
        shade = far * far * (o->active ? 0.30f : 0.18f);
        if (d < 1.0f) shade = fmaxf(shade, 0.30f);  // a line, so that a dark window has an edge on a dark ground
    }
    float a = cover + shade * (1.0f - cover), k = cover > 0.0f && y < 0.0f ? ink(o, x, y, px) : 0.0f;
    uint32_t out = (uint32_t)(a * 255.0f + 0.5f) << 24;
    for (int c = 0; c < 3; c++) out |= (uint32_t)((bg[c] * (1.0f - k) + light * k) * cover * 255.0f + 0.5f) << (16 - 8 * c);
    return out;
}

static int on_buffer(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)m; (void)a;
    if (op == wl_buffer_EV_release) zlx_drop(&target, wl_buffer_destroy);
    return 0;
}

static void draw(const zlx_win *o, zlx_piece *p) {
    float px = zlx.viewporter ? o->scale : ceilf(o->scale);
    int32_t w = (int32_t)ceilf((float)p->w * px), h = (int32_t)ceilf((float)p->h * px);
    size_t size = (size_t)w * (size_t)h * 4u;
    void *map = NULL;
    int fd = zlx_memory(size, &map);
    if (fd < 0) return;
    float bg[3] = { (float)(o->bg & 255u) / 255.0f, (float)(o->bg >> 8 & 255u) / 255.0f, (float)(o->bg >> 16 & 255u) / 255.0f };
    float light = bg[0] * 0.30f + bg[1] * 0.59f + bg[2] * 0.11f > 0.5f ? 0.0f : 1.0f;
    uint32_t *out = map;
    for (int32_t y = 0; y < h; y++)
        for (int32_t x = 0; x < w; x++) *out++ = colour_at(o, (float)p->x + ((float)x + 0.5f) / px, (float)p->y + ((float)y + 0.5f) / px, px, bg, light);
    munmap(map, size);
    void *pool = NEW(zlx.shm, wl_shm_create_pool, wl_shm_pool, NULL, fd, (int32_t)size);
    void *buffer = NEW(pool, wl_shm_pool_create_buffer, wl_buffer, NULL, 0, w, h, w * 4, 0u /* ARGB8888 */);
    zlx_listen(buffer, on_buffer);
    zlx_drop(&pool, wl_shm_pool_destroy);
    close(fd);
    if (p->viewport) REQ(p->viewport, wp_viewport_set_destination, p->w, p->h);
    else if (WL(wl_proxy_get_version)(p->surface) >= 3) REQ(p->surface, wl_surface_set_buffer_scale, (int32_t)px);
    REQ(p->surface, wl_surface_attach, buffer, 0, 0);
    REQ(p->surface, wl_surface_damage, 0, 0, 0x7FFFFFFF, 0x7FFFFFFF);
    REQ(p->surface, wl_surface_commit);
    p->shown = true;
}

static int on_nothing(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)op; (void)m; (void)a;
    return 0;
}

static void place(zlx_win *o, zlx_piece *p, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (w <= 0 || h <= 0) {
        if (!p->shown) return;
        REQ(p->surface, wl_surface_attach, NULL, 0, 0);
        REQ(p->surface, wl_surface_commit);
        p->shown = false;
        return;
    }
    if (!p->surface) {
        p->surface = NEW(zlx.compositor, wl_compositor_create_surface, wl_surface, NULL);
        zlx_listen(p->surface, on_nothing);
        p->sub = NEW(zlx.subcompositor, wl_subcompositor_get_subsurface, wl_subsurface, NULL, p->surface, o->surface);
        if (zlx.viewporter) p->viewport = NEW(zlx.viewporter, wp_viewporter_get_viewport, wp_viewport, NULL, p->surface);
    }
    if (p == &o->pieces[BOTTOM]) REQ(p->sub, wl_subsurface_place_below, o->surface);
    *p = (zlx_piece){ p->surface, p->sub, p->viewport, x, y, w, h, p->shown };
    REQ(p->sub, wl_subsurface_set_position, x, y);
    draw(o, p);
}

// Smallest column `n` whose pixel center is fully inside the rounded corner: (r - n - 0.5)^2 + (r - row - 0.5)^2 <= (r - 0.5)^2.
uint32_t zlx_corner_inset(float radius_px, uint32_t row, uint32_t max_n) {
    if (!(radius_px > 0.0f) || (float)row + 0.5f >= radius_px) return 0u;
    float in = radius_px - 0.5f;
    if (!(in > 0.0f)) return 0u;
    float in2 = in * in, up = radius_px - (float)row - 0.5f, up2 = up * up;
    uint32_t n = 0u;
    while (n < max_n) {
        float across = radius_px - (float)n - 0.5f;
        if (across <= 0.0f || across * across + up2 <= in2) break;
        n++;
    }
    return n;
}

float zlx_frame_corner_radius(const zlx_win *o) { return has_round_bottom(o) ? (float)RADIUS * o->scale : 0.0f; }

// Lets clicks in the cut-out lower corners fall through to the frame subsurface for corner resize.
static void put_input(const zlx_win *o) {
    void *region = o->corner_r > 0.0f ? NEW(zlx.compositor, wl_compositor_create_region, wl_region, NULL) : NULL;
    if (region) {
        int32_t w = (int32_t)o->w, h = (int32_t)o->h;
        REQ(region, wl_region_add, 0, 0, w, h);
        float r = (float)RADIUS;
        for (uint32_t row = 0u; row < (uint32_t)RADIUS && (int32_t)row < h; row++) {
            float up = r - (float)row - 0.5f, inside = sqrtf(fmaxf(r * r - up * up, 0.0f));
            int32_t out = (int32_t)floorf(fmaxf(r - inside, 0.0f));
            if (out > w / 2) out = w / 2;
            if (out <= 0) continue;
            REQ(region, wl_region_subtract, 0, h - 1 - (int32_t)row, out, 1);
            REQ(region, wl_region_subtract, w - out, h - 1 - (int32_t)row, out, 1);
        }
    }
    REQ(o->surface, wl_surface_set_input_region, region);
    zlx_drop(&region, wl_region_destroy);
}

void zlx_frame_put(zlx_win *o) {
    int32_t m = has_edges(o) ? ZLX_MARGIN : 0, w = (int32_t)o->w, h = (int32_t)o->h, under = (m && has_round_bottom(o)) ? RADIUS : 0;
    o->corner_r = zlx_frame_corner_radius(o);
    REQ(o->surface, wl_surface_set_opaque_region, NULL);
    put_input(o);
    if (!has_bar(o)) { m = 0; place(o, &o->pieces[TOP], 0, 0, 0, 0); }
    else place(o, &o->pieces[TOP], -m, -ZLX_BAR - m, w + 2 * m, ZLX_BAR + m);
    place(o, &o->pieces[LEFT], -m, 0, m, h - under);
    place(o, &o->pieces[RIGHT], w, 0, m, h - under);
    place(o, &o->pieces[BOTTOM], -m, h - under, w + 2 * m, m + under);
}

// The bar alone. The next commit of the window shows it.
static void redraw(zlx_win *o) { if (o->pieces[TOP].shown) draw(o, &o->pieces[TOP]); }

void zlx_frame_colour(zlx_win *o, uint32_t bg) {
    if (bg == o->bg) return;
    o->bg = bg;
    redraw(o);
    if (o->pieces[BOTTOM].shown) draw(o, &o->pieces[BOTTOM]);
}

void zlx_frame_hover(zlx_win *o, uint32_t hit) {
    if (hit < ZLX_HIT_MIN || hit > ZLX_HIT_CLOSE) hit = ZLX_HIT_NONE;
    if (hit == o->hover) return;
    o->hover = hit;
    redraw(o);
    if (o->mapped && !o->recut_pending) REQ(o->surface, wl_surface_commit);
}

uint32_t zlx_frame_hit(const zlx_win *o, void *surface, float x, float y) {
    for (int i = 0; i < ZLX_PIECES; i++) {
        const zlx_piece *p = &o->pieces[i];
        if (!surface || p->surface != surface) continue;
        enum { CORNER = 14 };
        float wx = (float)p->x + x, wy = (float)p->y + y, w = (float)o->w, h = (float)o->h;
        if (has_edges(o)) {
            uint32_t edge = 0;
            if (wy < -(float)ZLX_BAR + 3.0f) edge |= EDGE_TOP;
            else if (wy >= h) edge |= EDGE_BOTTOM;
            if (wx < 0.0f || (edge && wx < CORNER)) edge |= EDGE_LEFT;
            else if (wx >= w || (edge && wx > w - CORNER)) edge |= EDGE_RIGHT;
            if ((edge & (EDGE_LEFT | EDGE_RIGHT)) && wy < -(float)ZLX_BAR + CORNER) edge |= EDGE_TOP;
            if ((edge & (EDGE_LEFT | EDGE_RIGHT)) && wy > h - CORNER) edge |= EDGE_BOTTOM;
            if (edge) return edge;
        }
        if (i != TOP) {
            if (i == BOTTOM && has_edges(o) && wy >= h - CORNER) {
                if (wx < CORNER) return EDGE_BOTTOM | EDGE_LEFT;
                if (wx >= w - CORNER) return EDGE_BOTTOM | EDGE_RIGHT;
                if (wy >= h) return EDGE_BOTTOM;
            }
            return ZLX_HIT_NONE;
        }
        for (uint32_t hit = ZLX_HIT_MIN; hit <= ZLX_HIT_CLOSE; hit++) if (fabsf(wx - button_x(o, hit)) <= BUTTON_STEP * 0.5f) return hit;
        return ZLX_HIT_MOVE;
    }
    return ZLX_HIT_NONE;
}

void zlx_frame_close(zlx_win *o) {
    for (int i = 0; i < ZLX_PIECES; i++) {
        zlx_drop(&o->pieces[i].viewport, wp_viewport_destroy);
        zlx_drop(&o->pieces[i].sub, wl_subsurface_destroy);
        zlx_drop(&o->pieces[i].surface, wl_surface_destroy);
        o->pieces[i] = (zlx_piece){ 0 };
    }
    o->hover = 0;
}
#endif
