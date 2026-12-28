// CPU-only proof for two complete frames with identical batches, opaque clear,
// target and atlases. No effects or pictures. Coordinates are physical pixels.
#include <math.h>
#include <string.h>

typedef struct {
    uint32_t x, y, w, h;
    int32_t dx, dy;
    uint32_t sample_x, sample_y;
} ZrTranslation;

typedef struct { int32_t l, t, r, b; } ZrMoveBox;

static bool zr_move_contains(ZrMoveBox a, ZrMoveBox b) {
    return a.l <= b.l && a.t <= b.t && a.r >= b.r && a.b >= b.b;
}

static bool zr_move_intersects(ZrMoveBox a, ZrMoveBox b) {
    return a.l < b.r && a.r > b.l && a.t < b.b && a.b > b.t;
}

// Clipping commutes with translation only along a stationary axis.
static bool zr_move_axis(int32_t *lo, int32_t *hi, int32_t delta, int32_t min, int32_t max) {
    if (delta) return *lo >= min && *hi <= max && *lo+delta >= min && *hi+delta <= max;
    if (*lo < min) *lo = min;
    if (*hi > max) *hi = max;
    return *lo < *hi;
}

// render.vert grows fills by one pixel. Include that fringe even for
// square corners; glyph quads have no fringe.
static ZrMoveBox zr_move_box(const zr_mtl_inst *i, int32_t pad) {
    int32_t x = i->rect[0], y = i->rect[1];
    return (ZrMoveBox){x-pad, y-pad, x+(int32_t)i->rect[2]+pad, y+(int32_t)i->rect[3]+pad};
}

static bool zr_move_valid(const zr_mtl_inst *i, uint32_t pc) {
    if (i->clip || i->extra != 0 || i->border) return false;
    if (i->kind != 0 && i->kind != 2 && i->kind != 3) return false;
    // Bound before conversion; differences and endpoints remain exact.
    for (unsigned k = 0; k < 4; ++k) {
        float v = i->rect[k], r = i->radii[k], c = i->color[k];
        if (!(fabsf(v) <= 65536 && v == truncf(v) && r >= 0 && r <= 65536 && c >= 0 && c <= 1)) return false;
    }
    if (i->rect[2] <= 0 || i->rect[3] <= 0) return false;
    if (pc & 64) return i->kind == 0 && i->color[3] == 1;
    if (i->kind == 0) return true;
    // Unscaled texelFetch only, not bilinear sampling.
    return (!pc || (pc & 16)) && i->radii[2] == i->rect[2] && i->radii[3] == i->rect[3];
}

static bool zr_translation(const zr_mtl_inst *base, const zr_mtl_inst *next, uint32_t count,
                           const zr_mtl_batch *batches, uint32_t nbatches,
                           uint32_t width, uint32_t height, ZrTranslation *out) {
    if (!base || !next || !batches || !out || width > 16384 || height > 16384 || nbatches > count) return false;
    uint32_t cursor = 0, first = count;
    int32_t dx = 0, dy = 0;
    ZrMoveBox src = {width, height, 0, 0};
    for (uint32_t j = 0; j < nbatches; ++j) {
        const zr_mtl_batch *b = batches + j;
        if (b->first != cursor || !b->count || b->count > count-cursor || b->image || b->levels ||
            !b->w || !b->h || b->x >= width || b->w > width-b->x || b->y >= height || b->h > height-b->y ||
            (b->pclass && (b->pclass & ~0x7fu) != 0x80000000u)) return false;
        ZrMoveBox sc = {b->x, b->y, b->x+b->w, b->y+b->h};
        // Fast O(1) end-of-batch reject: scrolling lists often clip at the trailing edge of the scissor.
        if (b->count > 4) {
            uint32_t tail = cursor + b->count - 1;
            const zr_mtl_inst *ta = base + tail, *tn = next + tail;
            if ((ta->rect[0] != tn->rect[0] || ta->rect[1] != tn->rect[1])) {
                if (!zr_move_valid(ta, b->pclass) || !zr_move_valid(tn, b->pclass)) return false;
                int pad = ta->kind == 0;
                ZrMoveBox tp = zr_move_box(ta, pad), tq = zr_move_box(tn, pad);
                if (!zr_move_axis(&tp.l, &tp.r, tq.l - tp.l, sc.l, sc.r) ||
                    !zr_move_axis(&tp.t, &tp.b, tq.t - tp.t, sc.t, sc.b)) return false;
            }
        }
        for (uint32_t end = cursor+b->count; cursor < end; ++cursor) {
            const zr_mtl_inst *a = base+cursor, *n = next+cursor;
            if (!zr_move_valid(a, b->pclass)) return false;
            if (a->rect[0] == n->rect[0] && a->rect[1] == n->rect[1]) {
                if (memcmp(a, n, sizeof(*a))) return false;
                continue;
            }
            zr_mtl_inst moved = *a;
            moved.rect[0] = n->rect[0];
            moved.rect[1] = n->rect[1];
            if (memcmp(&moved, n, sizeof(moved)) || !zr_move_valid(n, b->pclass)) return false;
            int pad = a->kind == 0;
            ZrMoveBox p = zr_move_box(a, pad), q = zr_move_box(n, pad);
            if (first == count) {
                first = cursor;
                dx = q.l-p.l;
                dy = q.t-p.t;
            } else if (dx != q.l-p.l || dy != q.t-p.t) return false;
            if (!zr_move_axis(&p.l, &p.r, dx, sc.l, sc.r) ||
                !zr_move_axis(&p.t, &p.b, dy, sc.t, sc.b)) return false;
            if (p.l < src.l) src.l = p.l;
            if (p.t < src.t) src.t = p.t;
            if (p.r > src.r) src.r = p.r;
            if (p.b > src.b) src.b = p.b;
        }
    }
    if (cursor != count || first == count) return false;
    ZrMoveBox dst = {src.l+dx, src.t+dy, src.r+dx, src.b+dy};
    // Walk back to the topmost touching static draw. If it fully replaces
    // the background below all movers, earlier draws cannot affect either patch.
    for (uint32_t j = nbatches; j-- > 0;) {
        const zr_mtl_batch *b = batches+j;
        ZrMoveBox sc = {b->x, b->y, b->x+b->w, b->y+b->h};
        for (uint32_t k = b->first+b->count; k-- > b->first;) {
            const zr_mtl_inst *a = base+k;
            if (a->rect[0] != next[k].rect[0] || a->rect[1] != next[k].rect[1]) continue;
            ZrMoveBox p = zr_move_box(a, a->kind == 0);
            if (!(zr_move_intersects(p, src) && zr_move_intersects(sc, src)) &&
                !(zr_move_intersects(p, dst) && zr_move_intersects(sc, dst))) continue;
            if (k >= first || a->kind != 0 || a->color[3] != 1 ||
                a->radii[0] || a->radii[1] || a->radii[2] || a->radii[3]) return false;
            // areaCoverage intersects the pixel square with the rect. For
            // integer square edges the first and last pixel are fully inside.
            ZrMoveBox inner = zr_move_box(a, 0);
            if (!zr_move_contains(inner, src) || !zr_move_contains(inner, dst) ||
                !zr_move_contains(sc, src) || !zr_move_contains(sc, dst)) return false;
            goto proven;
        }
    }
proven:
    // The leading corner of dst is outside src: in the old frame it
    // contains only the proven background, even for a one-pixel shift.
    *out = (ZrTranslation){src.l, src.t, src.r-src.l, src.b-src.t, dx, dy,
                           dx > 0 ? dst.r-1 : dst.l, dy > 0 ? dst.b-1 : dst.t};
    return true;
}
