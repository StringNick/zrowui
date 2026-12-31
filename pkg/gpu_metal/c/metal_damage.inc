// Damage-driven scroll-blit + tight-scissor partial redraw planner for windowed SDR composition.
// Proven against the current and preceding frame's instance/batch lists without reading AppKit
// state or recognizing applications: falls back to full redraw whenever any safety invariant
// does not hold or dirty area exceeds threshold.

enum {
    ZR_DMG_DRAW_CAP = 16384,
    ZR_DMG_HASH_CAP = 2048,
    ZR_DMG_CHAIN_CAP = 16,
};

typedef struct {
    uint64_t vis_hash;
    uint64_t full_hash;  // includes exact quantized position + rel_clip_hash
    uint32_t first;
    int32_t ix, iy;      // quantized origin for fast shift/vote matching
    uint16_t count;      // 1 base row + ext rows
    uint16_t batch_idx;
    uint16_t bx0, by0, bx1, by1; // scissored device-pixel bbox (tw, th <= 16384)
    uint8_t is_replace;  // (pclass & ZR_CLASS_REPLACE) != 0
    uint8_t kind;
} ZrDmgDraw;
_Static_assert(sizeof(ZrDmgDraw) == 48, "ZrDmgDraw should stay compact at 48 bytes");

static inline uint64_t dmg_mix64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return x;
}

static inline uint64_t dmg_hash_bytes(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, b + i, 8);
        h = (h ^ w) * 0x9e3779b97f4a7c15ULL;
    }
    for (; i + 4 <= n; i += 4) {
        uint32_t w;
        memcpy(&w, b + i, 4);
        h = (h ^ w) * 0x9e3779b97f4a7c15ULL;
    }
    return dmg_mix64(h);
}

static inline uint32_t dmg_fbits(float f) {
    if (f == 0.0f) f = 0.0f; // canonicalize -0.0f
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

static inline int32_t dmg_clamp_lo(float v, int32_t lo, int32_t hi) {
    if (!isfinite(v) || v <= (float)lo) return lo;
    if (v >= (float)hi) return hi;
    return (int32_t)floorf(v);
}

static inline int32_t dmg_clamp_hi(float v, int32_t lo, int32_t hi) {
    if (!isfinite(v) || v >= (float)hi) return hi;
    if (v <= (float)lo) return lo;
    return (int32_t)ceilf(v);
}

typedef struct { int32_t x0, y0, x1, y1; } ZrDmgBox;

static inline bool dmg_box_empty(ZrDmgBox b) { return b.x0 >= b.x1 || b.y0 >= b.y1; }

static inline ZrDmgBox dmg_box_and(ZrDmgBox a, ZrDmgBox b) {
    return (ZrDmgBox){
        a.x0 > b.x0 ? a.x0 : b.x0,
        a.y0 > b.y0 ? a.y0 : b.y0,
        a.x1 < b.x1 ? a.x1 : b.x1,
        a.y1 < b.y1 ? a.y1 : b.y1,
    };
}

static inline ZrDmgBox dmg_box_or(ZrDmgBox a, ZrDmgBox b) {
    return (ZrDmgBox){
        a.x0 < b.x0 ? a.x0 : b.x0,
        a.y0 < b.y0 ? a.y0 : b.y0,
        a.x1 > b.x1 ? a.x1 : b.x1,
        a.y1 > b.y1 ? a.y1 : b.y1,
    };
}

static inline int64_t dmg_box_area(ZrDmgBox b) {
    if (dmg_box_empty(b)) return 0;
    return (int64_t)(b.x1 - b.x0) * (int64_t)(b.y1 - b.y0);
}

static inline bool dmg_on_pixels(const float r[4]) {
    return r[0] == roundf(r[0]) && r[1] == roundf(r[1]) &&
           (r[0] + r[2]) == roundf(r[0] + r[2]) && (r[1] + r[3]) == roundf(r[1] + r[3]);
}

static inline bool dmg_cuts_box(const float r[4], const float radii[4], int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    float rx0 = r[0], ry0 = r[1], rx1 = r[0] + r[2], ry1 = r[1] + r[3];
    if (!dmg_on_pixels(r)) {
        if ((float)x0 < ceilf(rx0) || (float)y0 < ceilf(ry0) || (float)x1 > floorf(rx1) || (float)y1 > floorf(ry1)) return true;
    }
    bool cont = radii[0] < 0 || radii[1] < 0 || radii[2] < 0 || radii[3] < 0;
    float k = cont ? 1.528665f : 1.0f;
    float ar[4] = { fabsf(radii[0]), fabsf(radii[1]), fabsf(radii[2]), fabsf(radii[3]) };
    float m0 = ar[0] > 0 ? 1.0f + k * ar[0] : 0.0f;
    float m1 = ar[1] > 0 ? 1.0f + k * ar[1] : 0.0f;
    float m2 = ar[2] > 0 ? 1.0f + k * ar[2] : 0.0f;
    float m3 = ar[3] > 0 ? 1.0f + k * ar[3] : 0.0f;
    if (m0 > 0 && (float)x0 < rx0 + m0 && (float)y0 < ry0 + m0) return true;
    if (m1 > 0 && (float)x1 > rx1 - m1 && (float)y0 < ry0 + m1) return true;
    if (m2 > 0 && (float)x1 > rx1 - m2 && (float)y1 > ry1 - m2) return true;
    if (m3 > 0 && (float)x0 < rx0 + m3 && (float)y1 > ry1 - m3) return true;
    return false;
}

static inline uint64_t dmg_fast_vis_hash(const zr_mtl_inst *in, uint32_t kind, uint32_t pclass, uint32_t row_count) {
    uint64_t wh, r0, r1, c0, c1;
    memcpy(&wh, &in->rect[2], 8);
    memcpy(&r0, &in->radii[0], 8);
    memcpy(&r1, &in->radii[2], 8);
    memcpy(&c0, &in->color[0], 8);
    memcpy(&c1, &in->color[2], 8);
    uint64_t h = ((uint64_t)kind | ((uint64_t)(pclass & ZR_CLASS_REPLACE) << 8) | ((uint64_t)row_count << 16));
    h = (h ^ wh) * 0x9E3779B97F4A7C15ULL;
    h = (h ^ r0) * 0xBF58476D1CE4E5B9ULL;
    h = (h ^ r1) * 0x94D049BB133111EBULL;
    h = (h ^ c0) * 0x9E3779B97F4A7C15ULL;
    h = (h ^ c1) * 0xBF58476D1CE4E5B9ULL;
    h ^= ((uint64_t)dmg_fbits(in->extra) << 32) | (uint64_t)in->border;
    return dmg_mix64(h);
}

static inline uint64_t dmg_vote_key(const ZrDmgDraw *draws, uint32_t i, uint32_t n) {
    if (draws[i].kind == 2 && i + 2 < n && draws[i + 1].kind == 2 && draws[i + 2].kind == 2) {
        uint64_t d1 = ((uint64_t)(uint32_t)(draws[i + 1].ix - draws[i].ix) << 32) | (uint32_t)(draws[i + 1].iy - draws[i].iy);
        uint64_t d2 = ((uint64_t)(uint32_t)(draws[i + 2].ix - draws[i].ix) << 32) | (uint32_t)(draws[i + 2].iy - draws[i].iy);
        uint64_t h = draws[i].vis_hash ^ (draws[i + 1].vis_hash * 0x9E3779B97F4A7C15ULL) ^ (draws[i + 2].vis_hash * 0xBF58476D1CE4E5B9ULL);
        return dmg_mix64(h ^ d1 ^ (d2 * 0x94D049BB133111EBULL));
    }
    return draws[i].vis_hash;
}

static bool dmg_extract_draws(const zr_mtl_inst *insts, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches,
                              uint32_t tw, uint32_t th, ZrDmgDraw *out_draws, uint32_t *out_n) {
    if (!insts || !batches || !count || count > ZR_DMG_DRAW_CAP || nbatches > 65535u || tw > 16384u || th > 16384u) return false;
    uint32_t nd = 0;
    for (uint32_t b = 0; b < nbatches; b++) {
        const zr_mtl_batch *x = &batches[b];
        if (!x->count) continue;
        if (x->first >= count || x->count > count - x->first) return false;
        if (x->image || (x->pclass & ZR_WORLD_FLAG)) return false;
        ZrDmgBox sc = {
            (int32_t)(x->x < tw ? x->x : tw),
            (int32_t)(x->y < th ? x->y : th),
            (int32_t)(x->x + x->w <= tw ? x->x + x->w : tw),
            (int32_t)(x->y + x->h <= th ? x->y + x->h : th),
        };
        uint32_t end = x->first + x->count;
        uint32_t i = x->first;
        while (i < end) {
            const zr_mtl_inst *in = &insts[i];
            if (in->clip & ZR_WORLD_FLAG) return false;
            int kind = (int)(in->kind + 0.25f);
            if (kind == 5 || kind == 4) {
                i++;
                continue;
            }
            if (kind < 0 || kind > 3) return false;
            uint32_t j = i + 1;
            while (j < end && (int)(insts[j].kind + 0.25f) == 4) j++;
            uint32_t row_count = j - i;

            ZrDmgBox q;
            int32_t ix, iy;
            float rx0 = in->rect[0], ry0 = in->rect[1], rw = in->rect[2], rh = in->rect[3];
            if ((kind == 2 || kind == 3) && rx0 >= -1048576.0f && rx0 <= 1048576.0f && ry0 >= -1048576.0f && ry0 <= 1048576.0f &&
                rw >= 0.0f && rw <= 1048576.0f && rh >= 0.0f && rh <= 1048576.0f &&
                rx0 == (float)(int32_t)rx0 && ry0 == (float)(int32_t)ry0 &&
                rw == (float)(int32_t)rw && rh == (float)(int32_t)rh) {
                ix = (int32_t)rx0;
                iy = (int32_t)ry0;
                int32_t x1 = ix + (int32_t)rw;
                int32_t y1 = iy + (int32_t)rh;
                q.x0 = ix > sc.x0 ? (ix < sc.x1 ? ix : sc.x1) : sc.x0;
                q.y0 = iy > sc.y0 ? (iy < sc.y1 ? iy : sc.y1) : sc.y0;
                q.x1 = x1 > sc.x0 ? (x1 < sc.x1 ? x1 : sc.x1) : sc.x0;
                q.y1 = y1 > sc.y0 ? (y1 < sc.y1 ? y1 : sc.y1) : sc.y0;
            } else {
                float e = (kind == 1) ? (3.0f * in->extra + 1.0f) : ((kind == 0) ? 1.0f : 0.0f);
                q = (ZrDmgBox){
                    dmg_clamp_lo(rx0 - e, sc.x0, sc.x1),
                    dmg_clamp_lo(ry0 - e, sc.y0, sc.y1),
                    dmg_clamp_hi(rx0 + rw + e, sc.x0, sc.x1),
                    dmg_clamp_hi(ry0 + rh + e, sc.y0, sc.y1),
                };
                ix = (int32_t)llroundf(rx0);
                iy = (int32_t)llroundf(ry0);
            }
            if (!dmg_box_empty(q)) {
                // Position-invariant content hash: w, h, radii, color, kind, extra, border, ext_rows, and relative clip chain.
                uint64_t vh = dmg_fast_vis_hash(in, (uint32_t)kind, x->pclass, row_count);
                for (uint32_t k = 1; k < row_count; k++) vh = dmg_hash_bytes(vh, &insts[i + k], sizeof(zr_mtl_inst));

                uint32_t cr = in->clip & ZR_ROW_MASK;
                uint32_t depth = 0;
                while (cr) {
                    if (cr > count || ++depth > ZR_DMG_CHAIN_CAP) return false;
                    const zr_mtl_inst *cl = &insts[cr - 1];
                    if ((int)(cl->kind + 0.25f) != 5) return false;
                    vh = dmg_mix64(vh ^ dmg_fbits(cl->rect[0] - rx0));
                    vh = dmg_mix64(vh ^ dmg_fbits(cl->rect[1] - ry0));
                    vh = dmg_mix64(vh ^ dmg_fbits(cl->rect[2]));
                    vh = dmg_mix64(vh ^ dmg_fbits(cl->rect[3]));
                    vh = dmg_hash_bytes(vh, cl->radii, sizeof cl->radii);
                    cr = cl->clip & ZR_ROW_MASK;
                }
                uint64_t fh = dmg_mix64(vh ^ (((uint64_t)(uint32_t)ix << 32) | (uint32_t)iy));
                out_draws[nd++] = (ZrDmgDraw){
                    .vis_hash = vh,
                    .full_hash = fh,
                    .first = i,
                    .ix = ix, .iy = iy,
                    .count = (uint16_t)row_count,
                    .batch_idx = (uint16_t)b,
                    .bx0 = (uint16_t)q.x0, .by0 = (uint16_t)q.y0, .bx1 = (uint16_t)q.x1, .by1 = (uint16_t)q.y1,
                    .is_replace = (x->pclass & ZR_CLASS_REPLACE) ? 1u : 0u,
                    .kind = (uint8_t)kind,
                };
            } else {
                // Still validate clip chain safety for clipped-out draws.
                uint32_t cr = in->clip & ZR_ROW_MASK;
                uint32_t depth = 0;
                while (cr) {
                    if (cr > count || ++depth > ZR_DMG_CHAIN_CAP) return false;
                    const zr_mtl_inst *cl = &insts[cr - 1];
                    if ((int)(cl->kind + 0.25f) != 5) return false;
                    cr = cl->clip & ZR_ROW_MASK;
                }
            }
            i = j;
        }
    }
    *out_n = nd;
    return true;
}

static bool dmg_draw_eq_shifted(const zr_mtl_inst *pi, uint32_t pcount, const ZrDmgDraw *pd,
                                const zr_mtl_inst *ci, uint32_t ccount, const ZrDmgDraw *cd,
                                int32_t sx, int32_t sy) {
    if (pd->vis_hash != cd->vis_hash || pd->count != cd->count || pd->kind != cd->kind) return false;
    if (pd->is_replace != cd->is_replace) return false;
    if ((int32_t)pd->bx0 + sx != (int32_t)cd->bx0 || (int32_t)pd->by0 + sy != (int32_t)cd->by0 ||
        (int32_t)pd->bx1 + sx != (int32_t)cd->bx1 || (int32_t)pd->by1 + sy != (int32_t)cd->by1) return false;
    const zr_mtl_inst *a = &pi[pd->first], *b = &ci[cd->first];
    if (a->rect[0] + (float)sx != b->rect[0] || a->rect[1] + (float)sy != b->rect[1]) return false;
    if (a->rect[2] != b->rect[2] || a->rect[3] != b->rect[3]) return false;
    if (a->extra != b->extra || a->border != b->border) return false;
    if (memcmp(a->radii, b->radii, sizeof a->radii) != 0 || memcmp(a->color, b->color, sizeof a->color) != 0) return false;
    for (uint32_t k = 1; k < pd->count; k++) {
        if (memcmp(&pi[pd->first + k], &ci[cd->first + k], sizeof(zr_mtl_inst)) != 0) return false;
    }
    uint32_t rp = a->clip & ZR_ROW_MASK, rc = b->clip & ZR_ROW_MASK;
    uint32_t steps = 0;
    while (rp || rc) {
        if (!rp || !rc || rp > pcount || rc > ccount || ++steps > ZR_DMG_CHAIN_CAP) return false;
        const zr_mtl_inst *sp = &pi[rp - 1], *sc = &ci[rc - 1];
        if (sp->rect[0] + (float)sx != sc->rect[0] || sp->rect[1] + (float)sy != sc->rect[1]) return false;
        if (sp->rect[2] != sc->rect[2] || sp->rect[3] != sc->rect[3]) return false;
        if (memcmp(sp->radii, sc->radii, sizeof sp->radii) != 0) return false;
        rp = sp->clip & ZR_ROW_MASK;
        rc = sc->clip & ZR_ROW_MASK;
    }
    return true;
}

static bool dmg_shift_invariant(const zr_mtl_inst *ci, uint32_t ccount, const zr_mtl_batch *cb, const ZrDmgDraw *cd,
                                int32_t dx, int32_t dy, ZrDmgBox dst_k, ZrDmgBox src_k) {
    if (cd->kind != 0 || cd->count != 1) return false;
    const zr_mtl_inst *in = &ci[cd->first];
    if (in->extra != 0.0f || in->border != 0) return false;
    if (cd->is_replace != 0) return false;
    ZrDmgBox u = dmg_box_or(dst_k, src_k);
    if (dmg_box_empty(u)) return true;
    // Any clip shape affecting pixels inside dst_k | src_k must be corner-free and edge-aligned over u.
    uint32_t rc = in->clip & ZR_ROW_MASK;
    while (rc) {
        if (rc > ccount) return false;
        const zr_mtl_inst *cl = &ci[rc - 1];
        if (dmg_cuts_box(cl->rect, cl->radii, u.x0, u.y0, u.x1, u.y1)) return false;
        rc = cl->clip & ZR_ROW_MASK;
    }
    // Own draw corners/fractional edges must not fall inside u, and rect + scissor must stay constant along (dx, dy).
    if (dmg_cuts_box(in->rect, in->radii, u.x0, u.y0, u.x1, u.y1)) return false;
    const zr_mtl_batch *sc = &cb[cd->batch_idx];
    float x0 = in->rect[0], y0 = in->rect[1], x1 = x0 + in->rect[2], y1 = y0 + in->rect[3];
    if (dx != 0) {
        ZrDmgBox ix = dmg_box_and((ZrDmgBox){ cd->bx0, cd->by0, cd->bx1, cd->by1 }, u);
        if (!dmg_box_empty(ix)) {
            if (x0 > (float)u.x0 || x1 < (float)u.x1) return false;
            if ((int32_t)sc->x > u.x0 || (int32_t)(sc->x + sc->w) < u.x1) return false;
        }
    }
    if (dy != 0) {
        ZrDmgBox iy = dmg_box_and((ZrDmgBox){ cd->bx0, cd->by0, cd->bx1, cd->by1 }, u);
        if (!dmg_box_empty(iy)) {
            if (y0 > (float)u.y0 || y1 < (float)u.y1) return false;
            if ((int32_t)sc->y > u.y0 || (int32_t)(sc->y + sc->h) < u.y1) return false;
        }
    }
    return true;
}

typedef struct {
    ZrDmgBox r[ZR_DMG_MAX_RECTS];
    uint32_t n;
    int64_t area;
    int64_t limit;
    bool overflow;
} ZrDmgRects;

static void dmg_add_rect(ZrDmgRects *dr, ZrDmgBox b, uint32_t tw, uint32_t th) {
    if (dr->overflow) return;
    ZrDmgBox bounds = { 0, 0, (int32_t)tw, (int32_t)th };
    b = dmg_box_and(b, bounds);
    if (dmg_box_empty(b)) return;
    // Fast skip when an existing disjoint dirty rect already covers `b`.
    for (uint32_t i = 0; i < dr->n; i++) {
        ZrDmgBox o = dr->r[i];
        if (o.x0 <= b.x0 && o.y0 <= b.y0 && o.x1 >= b.x1 && o.y1 >= b.y1) return;
    }
    // Coalesce overlapping or low-overhead rects so dirty[0..n-1] remain strictly pairwise disjoint.
    for (;;) {
        int merge_idx = -1;
        int64_t best_waste = INT64_MAX;
        int64_t ba = dmg_box_area(b);
        for (uint32_t i = 0; i < dr->n; i++) {
            ZrDmgBox o = dr->r[i];
            if (b.x0 >= o.x0 && b.y0 >= o.y0 && b.x1 <= o.x1 && b.y1 <= o.y1) {
                return;
            }
            ZrDmgBox ix = dmg_box_and(o, b);
            if (!dmg_box_empty(ix)) {
                merge_idx = (int)i;
                break;
            }
            ZrDmgBox un = dmg_box_or(o, b);
            int64_t waste = dmg_box_area(un) - (dmg_box_area(o) + ba);
            if ((waste <= 4096 || dr->n >= ZR_DMG_MAX_RECTS - 1) && waste < best_waste) {
                best_waste = waste;
                merge_idx = (int)i;
            }
        }
        if (merge_idx < 0) {
            dr->r[dr->n++] = b;
            dr->area += ba;
            if (dr->area >= dr->limit) dr->overflow = true;
            return;
        }
        dr->area -= dmg_box_area(dr->r[merge_idx]);
        b = dmg_box_or(dr->r[merge_idx], b);
        dr->r[merge_idx] = dr->r[--dr->n];
    }
}

static void dmg_add_diff_outside(ZrDmgRects *dr, ZrDmgBox b, ZrDmgBox k, uint32_t tw, uint32_t th) {
    if (dr->overflow) return;
    if (b.x0 >= k.x0 && b.y0 >= k.y0 && b.x1 <= k.x1 && b.y1 <= k.y1) return;
    ZrDmgBox ix = dmg_box_and(b, k);
    if (dmg_box_empty(ix)) {
        dmg_add_rect(dr, b, tw, th);
        return;
    }
    dmg_add_rect(dr, (ZrDmgBox){ b.x0, b.y0, b.x1, ix.y0 }, tw, th);
    dmg_add_rect(dr, (ZrDmgBox){ b.x0, ix.y1, b.x1, b.y1 }, tw, th);
    dmg_add_rect(dr, (ZrDmgBox){ b.x0, ix.y0, ix.x0, ix.y1 }, tw, th);
    dmg_add_rect(dr, (ZrDmgBox){ ix.x1, ix.y0, b.x1, ix.y1 }, tw, th);
}

static bool dmg_ensure_draws(void **buf, uint32_t *cap, uint32_t need) {
    if (need <= *cap) return true;
    uint32_t ncap = need + (need >> 3);
    ncap = (ncap + 255u) & ~255u;
    if (ncap < 256u) ncap = 256u;
    void *nb = realloc(*buf, (size_t)ncap * sizeof(ZrDmgDraw));
    if (!nb) return false;
    *buf = nb;
    *cap = ncap;
    return true;
}

static void dmg_release_scratch(ZrComposition *p) {
    if (p->dmg_buf) { free(p->dmg_buf); p->dmg_buf = NULL; p->dmg_cap = 0; }
    if (p->prev_draws) { free(p->prev_draws); p->prev_draws = NULL; p->prev_draws_cap = 0; }
    if (p->curr_draws) { free(p->curr_draws); p->curr_draws = NULL; p->curr_draws_cap = 0; }
    p->prev_draws_valid = false;
    p->curr_draws_valid = false;
}

static bool dmg_ensure_scratch(ZrComposition *p, uint32_t np, uint32_t nc) {
    uint32_t max_n = np > nc ? np : nc;
    if (max_n < 16) max_n = 16;
    uint32_t hcap = 16;
    while (hcap < max_n * 2) hcap *= 2;
    size_t need = (size_t)hcap * sizeof(int32_t) * 2
                + (size_t)np * sizeof(int32_t) * 2
                + (size_t)nc * sizeof(int32_t)
                + (size_t)np * sizeof(uint8_t)
                + (size_t)nc * sizeof(uint8_t);
    if (need > p->dmg_cap) {
        size_t alloc_sz = need < 65536 ? 65536 : need;
        void *nb = realloc(p->dmg_buf, alloc_sz);
        if (!nb) return false;
        p->dmg_buf = nb;
        p->dmg_cap = alloc_sz;
    }
    return dmg_ensure_draws(&p->prev_draws, &p->prev_draws_cap, np) &&
           dmg_ensure_draws(&p->curr_draws, &p->curr_draws_cap, nc);
}

static inline ZrDmgBox dmg_inst_box(const zr_mtl_inst *in, int kind, ZrDmgBox sc) {
    float rx0 = in->rect[0], ry0 = in->rect[1], rw = in->rect[2], rh = in->rect[3];
    float e = (kind == 0) ? 1.0f : 0.0f;
    return (ZrDmgBox){
        dmg_clamp_lo(rx0 - e, sc.x0, sc.x1),
        dmg_clamp_lo(ry0 - e, sc.y0, sc.y1),
        dmg_clamp_hi(rx0 + rw + e, sc.x0, sc.x1),
        dmg_clamp_hi(ry0 + rh + e, sc.y0, sc.y1),
    };
}

static inline bool dmg_inst_eq(const zr_mtl_inst *a, const zr_mtl_inst *c) {
    uint64_t pa[8], pc[8];
    memcpy(pa, a, 64);
    memcpy(pc, c, 64);
    return ((pa[0] ^ pc[0]) | (pa[1] ^ pc[1]) | (pa[2] ^ pc[2]) | (pa[3] ^ pc[3]) |
            (pa[4] ^ pc[4]) | (pa[5] ^ pc[5]) | (pa[6] ^ pc[6]) | (pa[7] ^ pc[7])) == 0;
}

// Compares the 56-byte body after rect[0..1] (rect[2..3], radii[0..3], color[0..3], kind, extra, border, clip).
static inline bool dmg_inst_same_body(const zr_mtl_inst *a, const zr_mtl_inst *c) {
    uint64_t pa[7], pc[7];
    memcpy(pa, &a->rect[2], 56);
    memcpy(pc, &c->rect[2], 56);
    return ((pa[0] ^ pc[0]) | (pa[1] ^ pc[1]) | (pa[2] ^ pc[2]) | (pa[3] ^ pc[3]) |
            (pa[4] ^ pc[4]) | (pa[5] ^ pc[5]) | (pa[6] ^ pc[6])) == 0;
}

static inline bool dmg_inst_plain_kind(const zr_mtl_inst *in, int *out_kind) {
    if (in->clip != 0) return false;
    int k = (int)(in->kind + 0.25f);
    if (k != 0 && k != 2 && k != 3) return false;
    *out_kind = k;
    return true;
}

static inline bool dmg_inst_shifted(const zr_mtl_inst *a, const zr_mtl_inst *c, float fdx, float fdy) {
    if (a->rect[1] + fdy != c->rect[1] || a->rect[0] + fdx != c->rect[0]) return false;
    return dmg_inst_same_body(a, c);
}

#if defined(__aarch64__)
// Returns all-zero lanes iff:
//   - a->clip == 0,
//   - a->kind bits are exact +0.0f (0x00000000), 2.0f (0x40000000), or 3.0f (0x40400000),
//   - IEEE-754 (a->rect + delta) == c->rect (rejecting NaN in all 4 lanes), and
//   - bytes 16..63 (radii, color, kind, extra, border, clip) are bit-for-bit identical.
static inline uint32x4_t dmg_inst_shifted_bad_neon(const zr_mtl_inst *a, const zr_mtl_inst *c,
                                                   float32x4_t delta_v,
                                                   uint32x4_t kc_mask1, uint32x4_t kc_bit22) {
    float32x4_t a0 = vld1q_f32((const float *)a);
    float32x4_t c0 = vld1q_f32((const float *)c);
    uint32x4_t a1 = vld1q_u32((const uint32_t *)((const uint8_t *)a + 16));
    uint32x4_t c1 = vld1q_u32((const uint32_t *)((const uint8_t *)c + 16));
    uint32x4_t a2 = vld1q_u32((const uint32_t *)((const uint8_t *)a + 32));
    uint32x4_t c2 = vld1q_u32((const uint32_t *)((const uint8_t *)c + 32));
    uint32x4_t a3 = vld1q_u32((const uint32_t *)((const uint8_t *)a + 48));
    uint32x4_t c3 = vld1q_u32((const uint32_t *)((const uint8_t *)c + 48));
    uint32x4_t eq0 = vceqq_f32(vaddq_f32(a0, delta_v), c0);
    uint32x4_t diff = vorrq_u32(
        vmvnq_u32(eq0),
        vorrq_u32(vorrq_u32(veorq_u32(a1, c1), veorq_u32(a2, c2)), veorq_u32(a3, c3)));
    // Exact proof across all 2^32 x 2^32 patterns: bad_kc == 0 iff clip == 0 and kind in {0x00000000, 0x40000000, 0x40400000}.
    uint32x4_t bad_kc = vorrq_u32(vandq_u32(a3, kc_mask1), vbicq_u32(vandq_u32(a3, kc_bit22), vshrq_n_u32(a3, 8)));
    return vorrq_u32(diff, bad_kc);
}
#endif

static bool dmg_check_stat_pre_invariant(const zr_mtl_inst *ci, const zr_mtl_batch *batches,
                                         const uint32_t *stat_pre_i, const uint32_t *stat_pre_b, uint32_t nstat_pre,
                                         ZrDmgBox scroll_sc, uint32_t w, uint32_t h) {
    for (uint32_t s = 0; s < nstat_pre; s++) {
        const zr_mtl_inst *in = &ci[stat_pre_i[s]];
        const zr_mtl_batch *xb = &batches[stat_pre_b[s]];
        ZrDmgBox sc_pre = dmg_box_and(
            (ZrDmgBox){ (int32_t)xb->x, (int32_t)xb->y, (int32_t)(xb->x + xb->w), (int32_t)(xb->y + xb->h) },
            (ZrDmgBox){ 0, 0, (int32_t)w, (int32_t)h });
        int kind = (int)(in->kind + 0.25f);
        ZrDmgBox pb = dmg_inst_box(in, kind, sc_pre);
        if (dmg_box_empty(dmg_box_and(pb, scroll_sc))) continue;
        if (kind != 0 || in->extra != 0.0f || in->border != 0) return false;
        if (in->radii[0] != 0.0f || in->radii[1] != 0.0f || in->radii[2] != 0.0f || in->radii[3] != 0.0f) return false;
        if (in->rect[0] > (float)scroll_sc.x0 || in->rect[1] > (float)scroll_sc.y0 ||
            in->rect[0] + in->rect[2] < (float)scroll_sc.x1 || in->rect[1] + in->rect[3] < (float)scroll_sc.y1) return false;
        if (sc_pre.x0 > scroll_sc.x0 || sc_pre.y0 > scroll_sc.y0 ||
            sc_pre.x1 < scroll_sc.x1 || sc_pre.y1 < scroll_sc.y1) return false;
    }
    return true;
}

// Fast O(N) direct-index shift path when prev and curr share exact count & batch
// topology (e.g., Renderer scroll-only instance shift with optional moving thumbs).
// Skips draw extraction, hash table construction, and shift voting. Falls back
// cleanly to the general hash-matched path on any broken assumption.
static bool dmg_try_direct_shift(const zr_mtl_inst *pi, const zr_mtl_inst *ci, uint32_t count,
                                 const zr_mtl_batch *batches, uint32_t nbatches,
                                 uint32_t w, uint32_t h, int64_t mode_b_limit,
                                 ZrDamagePlan *out, int64_t *out_dirty_px) {
    bool have_shift = false;
    int32_t sdx = 0, sdy = 0;
    float f_sdx = 0.0f, f_sdy = 0.0f;
    ZrDmgBox scroll_sc = { 0, 0, 0, 0 };
    uint32_t nshifted = 0;
    uint32_t stat_pre_i[16], stat_pre_b[16];
    uint32_t nstat_pre = 0;
    ZrDmgBox diff_old[8], diff_new[8];
    bool diff_after[8];
    uint32_t ndiff = 0;

    for (uint32_t b = 0; b < nbatches; b++) {
        const zr_mtl_batch *x = &batches[b];
        if ((x->pclass & (ZR_CLASS_REPLACE | ZR_WORLD_FLAG)) != 0 || x->image != 0) return false;
        if (x->first > count || x->count > count - x->first) return false;
        ZrDmgBox sc = dmg_box_and(
            (ZrDmgBox){ (int32_t)x->x, (int32_t)x->y, (int32_t)(x->x + x->w), (int32_t)(x->y + x->h) },
            (ZrDmgBox){ 0, 0, (int32_t)w, (int32_t)h });
        bool same_sc = have_shift && sc.x0 == scroll_sc.x0 && sc.y0 == scroll_sc.y0 && sc.x1 == scroll_sc.x1 && sc.y1 == scroll_sc.y1;
        uint32_t end = x->first + x->count;
        for (uint32_t i = x->first; i < end; i++) {
#if defined(__aarch64__)
            if (same_sc && i + 4u <= end) {
                const float32x4_t delta_v = { f_sdx, f_sdy, 0.0f, 0.0f };
                const uint32x4_t kc_mask1 = { 0xBFBFFFFFu, 0u, 0u, 0xFFFFFFFFu };
                const uint32x4_t kc_bit22 = { 0x00400000u, 0u, 0u, 0u };
                while (i + 4u <= end) {
                    uint32x4_t bad0 = dmg_inst_shifted_bad_neon(&pi[i + 0], &ci[i + 0], delta_v, kc_mask1, kc_bit22);
                    uint32x4_t bad1 = dmg_inst_shifted_bad_neon(&pi[i + 1], &ci[i + 1], delta_v, kc_mask1, kc_bit22);
                    uint32x4_t bad2 = dmg_inst_shifted_bad_neon(&pi[i + 2], &ci[i + 2], delta_v, kc_mask1, kc_bit22);
                    uint32x4_t bad3 = dmg_inst_shifted_bad_neon(&pi[i + 3], &ci[i + 3], delta_v, kc_mask1, kc_bit22);
                    if (vmaxvq_u32(vorrq_u32(vorrq_u32(bad0, bad1), vorrq_u32(bad2, bad3))) != 0u) break;
                    nshifted += 4u;
                    i += 4u;
                }
                if (i >= end) break;
            }
#endif
            const zr_mtl_inst *a = &pi[i];
            const zr_mtl_inst *c = &ci[i];
            // Hot path: once shift is established inside scroll_sc, test uniform shift first (skips kind float->int and memcmp).
            if (same_sc && a->clip == 0 && (a->kind == 0.0f || a->kind == 2.0f || a->kind == 3.0f) && dmg_inst_shifted(a, c, f_sdx, f_sdy)) {
                nshifted++;
                continue;
            }
            int ka, kc;
            if (!dmg_inst_plain_kind(a, &ka) || !dmg_inst_plain_kind(c, &kc)) return false;
            if (same_sc && dmg_inst_shifted(a, c, f_sdx, f_sdy)) {
                nshifted++;
                continue;
            }

            if (dmg_inst_eq(a, c)) {
                if (!have_shift) {
                    if (nstat_pre >= 16) return false;
                    stat_pre_i[nstat_pre] = i;
                    stat_pre_b[nstat_pre] = b;
                    nstat_pre++;
                } else if (!dmg_box_empty(sc)) {
                    ZrDmgBox cb = dmg_inst_box(c, kc, sc);
                    if (!dmg_box_empty(dmg_box_and(cb, scroll_sc))) {
                        if (ndiff >= 8) return false;
                        diff_old[ndiff] = cb;
                        diff_new[ndiff] = cb;
                        diff_after[ndiff] = true;
                        ndiff++;
                    }
                }
                continue;
            }

            if (!have_shift && dmg_inst_same_body(a, c)) {
                float fdx = c->rect[0] - a->rect[0];
                float fdy = c->rect[1] - a->rect[1];
                if (isfinite(fdx) && isfinite(fdy) && fdx == truncf(fdx) && fdy == truncf(fdy) &&
                    (fdx != 0.0f || fdy != 0.0f)) {
                    int32_t dx = (int32_t)fdx, dy = (int32_t)fdy;
                    if (abs(dx) >= (int32_t)w || abs(dy) >= (int32_t)h || dmg_box_empty(sc)) return false;
                    have_shift = true;
                    sdx = dx;
                    sdy = dy;
                    f_sdx = fdx;
                    f_sdy = fdy;
                    scroll_sc = sc;
                    same_sc = true;
                    nshifted++;
                    continue;
                }
            }

            if (ndiff >= 4) return false;
            diff_old[ndiff] = dmg_inst_box(a, ka, sc);
            diff_new[ndiff] = dmg_inst_box(c, kc, sc);
            diff_after[ndiff] = have_shift;
            ndiff++;
        }
    }

    if (!have_shift || nshifted < 12 || dmg_box_empty(scroll_sc)) return false;
    ZrDmgBox k_cand = dmg_box_and(scroll_sc, (ZrDmgBox){ scroll_sc.x0 + sdx, scroll_sc.y0 + sdy,
                                                         scroll_sc.x1 + sdx, scroll_sc.y1 + sdy });
    if (dmg_box_empty(k_cand) || dmg_box_area(k_cand) < 16384) return false;
    ZrDmgBox src_k = { k_cand.x0 - sdx, k_cand.y0 - sdy, k_cand.x1 - sdx, k_cand.y1 - sdy };

    if (!dmg_check_stat_pre_invariant(ci, batches, stat_pre_i, stat_pre_b, nstat_pre, scroll_sc, w, h)) return false;

    ZrDmgRects dr = { .n = 0, .area = 0, .limit = mode_b_limit, .overflow = false };
    dmg_add_diff_outside(&dr, scroll_sc, k_cand, w, h);
    for (uint32_t d = 0; d < ndiff; d++) {
        if (!diff_after[d] &&
            (!dmg_box_empty(dmg_box_and(diff_old[d], scroll_sc)) ||
             !dmg_box_empty(dmg_box_and(diff_new[d], scroll_sc)))) {
            return false;
        }
        dmg_add_rect(&dr, diff_new[d], w, h);
        dmg_add_rect(&dr, diff_old[d], w, h);
        ZrDmgBox in_sk = dmg_box_and(diff_old[d], src_k);
        if (!dmg_box_empty(in_sk)) {
            dmg_add_rect(&dr, (ZrDmgBox){ in_sk.x0 + sdx, in_sk.y0 + sdy,
                                          in_sk.x1 + sdx, in_sk.y1 + sdy }, w, h);
        }
        if (dr.overflow) return false;
    }
    if (dr.area >= dr.limit) return false;

    out->active = true;
    out->has_scroll = true;
    out->verified_plain = true;
    out->dx = sdx;
    out->dy = sdy;
    out->kx0 = (uint32_t)k_cand.x0;
    out->ky0 = (uint32_t)k_cand.y0;
    out->kx1 = (uint32_t)k_cand.x1;
    out->ky1 = (uint32_t)k_cand.y1;
    out->ndirty = dr.n;
    for (uint32_t d = 0; d < dr.n; d++) {
        out->dirty[d] = (MTLScissorRect){
            (NSUInteger)dr.r[d].x0,
            (NSUInteger)dr.r[d].y0,
            (NSUInteger)(dr.r[d].x1 - dr.r[d].x0),
            (NSUInteger)(dr.r[d].y1 - dr.r[d].y0),
        };
    }
    *out_dirty_px = dr.area;
    return true;
}

static inline bool dmg_next_frame_skips_plan(const ZrComposition *p) {
    // Predicts whether the next damage_plan call skips without reading the snapshot.
    // On backoff frames, full_probe_skip increments before checking (& 15u) != 0u, so
    // remember_plane saves a fresh snapshot right before the 16th-frame probe.
    return p && p->consec_full >= 8u && ((p->full_probe_skip + 1u) & 15u) != 0u;
}

// Fast O(N) sliding-window shift path when prev and curr have the same batch list
// structure and one batch added/dropped prefix/suffix draws (e.g., virtual list row
// recycling frames, or a stationary tail with a mutating prefix/suffix). Falls back
// cleanly to the general hash-matched path on any broken assumption.
static bool dmg_try_sliding_shift(const zr_mtl_inst *pi, uint32_t pcount, const zr_mtl_batch *pb,
                                  const zr_mtl_inst *ci, uint32_t ccount, const zr_mtl_batch *cb,
                                  uint32_t nbatches, uint32_t w, uint32_t h,
                                  int64_t mode_a_limit, int64_t mode_b_limit,
                                  ZrDamagePlan *out, int64_t *out_dirty_px) {
    uint32_t sb = UINT32_MAX;
    uint32_t largest_b = UINT32_MAX, largest_cnt = 0;
    for (uint32_t b = 0; b < nbatches; b++) {
        if ((cb[b].pclass & (ZR_CLASS_REPLACE | ZR_WORLD_FLAG)) != 0 || cb[b].image != 0) return false;
        if (cb[b].x != pb[b].x || cb[b].y != pb[b].y || cb[b].w != pb[b].w || cb[b].h != pb[b].h ||
            cb[b].pclass != pb[b].pclass || cb[b].image != pb[b].image) return false;
        if (cb[b].first > ccount || cb[b].count > ccount - cb[b].first) return false;
        if (pb[b].first > pcount || pb[b].count > pcount - pb[b].first) return false;
        if (cb[b].count > largest_cnt) {
            largest_cnt = cb[b].count;
            largest_b = b;
        }
        if (cb[b].count != pb[b].count) {
            if (sb != UINT32_MAX) return false;
            sb = b;
        }
    }
    if (sb == UINT32_MAX) sb = largest_b;
    if (sb == UINT32_MAX) return false;
    uint32_t p0 = pb[sb].first, pn = pb[sb].count;
    uint32_t c0 = cb[sb].first, cn = cb[sb].count;
    if (pn < 24 || cn < 24) return false;
    ZrDmgBox scroll_sc = dmg_box_and(
        (ZrDmgBox){ (int32_t)cb[sb].x, (int32_t)cb[sb].y, (int32_t)(cb[sb].x + cb[sb].w), (int32_t)(cb[sb].y + cb[sb].h) },
        (ZrDmgBox){ 0, 0, (int32_t)w, (int32_t)h });
    if (dmg_box_empty(scroll_sc)) return false;

    // Anchor on 3 consecutive draws near the middle of the scrolled batch, searching outward
    // from `a` and verifying the expanded match covers >= 12 draws so repeated short words
    // (like list prefixes) never trap the anchor on a false row.
    uint32_t a = c0 + cn / 2;
    if (a + 3 > c0 + cn) return false;
    int ak0, ak1, ak2;
    if (!dmg_inst_plain_kind(&ci[a], &ak0) || !dmg_inst_plain_kind(&ci[a + 1], &ak1) || !dmg_inst_plain_kind(&ci[a + 2], &ak2)) return false;

    bool found = false;
    bool is_scroll = false;
    int32_t di = 0, sdx = 0, sdy = 0;
    uint32_t lo = a, hi = a + 3;
    float ar0 = ci[a].radii[0], ar1 = ci[a].radii[1];
    uint32_t p_max = p0 + pn - 3;
    uint32_t center = (a >= p0 && a <= p_max) ? a : (p0 + pn / 2);
    if (center > p_max) center = p_max;
    uint32_t max_dist = (center - p0) > (p_max - center) ? (center - p0) : (p_max - center);
    uint32_t false_hits = 0;
    for (uint32_t dist = 0; dist <= max_dist && !found && false_hits < 16; dist++) {
        for (int dir = 0; dir < (dist == 0 ? 1 : 2); dir++) {
            uint32_t p;
            if (dir == 0) {
                if (center + dist > p_max) continue;
                p = center + dist;
            } else {
                if (dist > center - p0) continue;
                p = center - dist;
            }
            if (pi[p].radii[0] != ar0 || pi[p].radii[1] != ar1) continue;
            if (dmg_inst_eq(&pi[p], &ci[a]) && dmg_inst_eq(&pi[p + 1], &ci[a + 1]) && dmg_inst_eq(&pi[p + 2], &ci[a + 2])) {
                int32_t cand_di = (int32_t)p - (int32_t)a;
                uint32_t cand_lo = a;
                while (cand_lo > c0 && (int32_t)(cand_lo - 1) + cand_di >= (int32_t)p0) {
                    uint32_t ci_idx = cand_lo - 1;
                    uint32_t pi_idx = (uint32_t)((int32_t)ci_idx + cand_di);
                    int k;
                    if (!dmg_inst_plain_kind(&ci[ci_idx], &k) || !dmg_inst_eq(&pi[pi_idx], &ci[ci_idx])) break;
                    cand_lo--;
                }
                uint32_t cand_hi = a + 3;
                while (cand_hi < c0 + cn && (int32_t)cand_hi + cand_di < (int32_t)(p0 + pn)) {
                    uint32_t pi_idx = (uint32_t)((int32_t)cand_hi + cand_di);
                    int k;
                    if (!dmg_inst_plain_kind(&ci[cand_hi], &k) || !dmg_inst_eq(&pi[pi_idx], &ci[cand_hi])) break;
                    cand_hi++;
                }
                if (cand_hi - cand_lo >= 12) {
                    di = cand_di;
                    sdx = 0;
                    sdy = 0;
                    is_scroll = false;
                    lo = cand_lo;
                    hi = cand_hi;
                    found = true;
                    break;
                }
                false_hits++;
                continue;
            }
            if (!dmg_inst_same_body(&pi[p], &ci[a])) continue;
            float fdx = ci[a].rect[0] - pi[p].rect[0];
            float fdy = ci[a].rect[1] - pi[p].rect[1];
            if (!isfinite(fdx) || !isfinite(fdy) || fdx != truncf(fdx) || fdy != truncf(fdy) || (fdx == 0.0f && fdy == 0.0f)) continue;
            if (!dmg_inst_shifted(&pi[p + 1], &ci[a + 1], fdx, fdy)) continue;
            if (!dmg_inst_shifted(&pi[p + 2], &ci[a + 2], fdx, fdy)) continue;
            int32_t dx = (int32_t)fdx, dy = (int32_t)fdy;
            if (abs(dx) >= (int32_t)w || abs(dy) >= (int32_t)h) continue;
            int32_t cand_di = (int32_t)p - (int32_t)a;
            uint32_t cand_lo = a;
            while (cand_lo > c0 && (int32_t)(cand_lo - 1) + cand_di >= (int32_t)p0) {
                uint32_t ci_idx = cand_lo - 1;
                uint32_t pi_idx = (uint32_t)((int32_t)ci_idx + cand_di);
                int k;
                if (!dmg_inst_plain_kind(&ci[ci_idx], &k) || !dmg_inst_shifted(&pi[pi_idx], &ci[ci_idx], fdx, fdy)) break;
                cand_lo--;
            }
            uint32_t cand_hi = a + 3;
            while (cand_hi < c0 + cn && (int32_t)cand_hi + cand_di < (int32_t)(p0 + pn)) {
                uint32_t pi_idx = (uint32_t)((int32_t)cand_hi + cand_di);
                int k;
                if (!dmg_inst_plain_kind(&ci[cand_hi], &k) || !dmg_inst_shifted(&pi[pi_idx], &ci[cand_hi], fdx, fdy)) break;
                cand_hi++;
            }
            if (cand_hi - cand_lo >= 12) {
                di = cand_di;
                sdx = dx;
                sdy = dy;
                is_scroll = true;
                lo = cand_lo;
                hi = cand_hi;
                found = true;
                break;
            }
            false_hits++;
        }
    }
    if (!found) return false;

    ZrDmgBox k_cand = { 0, 0, 0, 0 };
    ZrDmgBox src_k = { 0, 0, 0, 0 };
    if (is_scroll) {
        k_cand = dmg_box_and(scroll_sc, (ZrDmgBox){ scroll_sc.x0 + sdx, scroll_sc.y0 + sdy,
                                                     scroll_sc.x1 + sdx, scroll_sc.y1 + sdy });
        if (dmg_box_empty(k_cand) || dmg_box_area(k_cand) < 16384) return false;
        src_k = (ZrDmgBox){ k_cand.x0 - sdx, k_cand.y0 - sdy, k_cand.x1 - sdx, k_cand.y1 - sdy };
    }

    uint32_t stat_pre_i[16], stat_pre_b[16];
    uint32_t nstat_pre = 0;
    ZrDmgBox diff_old[8], diff_new[8];
    uint32_t ndiff = 0;

    for (uint32_t b = 0; b < sb; b++) {
        for (uint32_t k = 0; k < cb[b].count; k++) {
            uint32_t pi_idx = pb[b].first + k, ci_idx = cb[b].first + k;
            int ka, kc;
            if (!dmg_inst_plain_kind(&pi[pi_idx], &ka) || !dmg_inst_plain_kind(&ci[ci_idx], &kc)) return false;
            if (!dmg_inst_eq(&pi[pi_idx], &ci[ci_idx])) return false;
            if (is_scroll) {
                if (nstat_pre >= 16) return false;
                stat_pre_i[nstat_pre] = ci_idx;
                stat_pre_b[nstat_pre] = b;
                nstat_pre++;
            }
        }
    }
    if (is_scroll && !dmg_check_stat_pre_invariant(ci, cb, stat_pre_i, stat_pre_b, nstat_pre, scroll_sc, w, h)) return false;

    ZrDmgRects dr = { .n = 0, .area = 0, .limit = is_scroll ? mode_b_limit : mode_a_limit, .overflow = false };
    for (uint32_t b = sb + 1; b < nbatches; b++) {
        ZrDmgBox sc = dmg_box_and(
            (ZrDmgBox){ (int32_t)cb[b].x, (int32_t)cb[b].y, (int32_t)(cb[b].x + cb[b].w), (int32_t)(cb[b].y + cb[b].h) },
            (ZrDmgBox){ 0, 0, (int32_t)w, (int32_t)h });
        for (uint32_t k = 0; k < cb[b].count; k++) {
            uint32_t pi_idx = pb[b].first + k, ci_idx = cb[b].first + k;
            int ka, kc;
            if (!dmg_inst_plain_kind(&pi[pi_idx], &ka) || !dmg_inst_plain_kind(&ci[ci_idx], &kc)) return false;
            if (is_scroll) {
                if (dmg_inst_eq(&pi[pi_idx], &ci[ci_idx])) {
                    if (!dmg_box_empty(sc)) {
                        ZrDmgBox bx = dmg_inst_box(&ci[ci_idx], kc, sc);
                        if (!dmg_box_empty(dmg_box_and(bx, scroll_sc))) {
                            if (ndiff >= 8) return false;
                            diff_old[ndiff] = bx;
                            diff_new[ndiff] = bx;
                            ndiff++;
                        }
                    }
                } else {
                    if (ndiff >= 8) return false;
                    diff_old[ndiff] = dmg_inst_box(&pi[pi_idx], ka, sc);
                    diff_new[ndiff] = dmg_inst_box(&ci[ci_idx], kc, sc);
                    ndiff++;
                }
            } else if (!dmg_inst_eq(&pi[pi_idx], &ci[ci_idx])) {
                dmg_add_rect(&dr, dmg_inst_box(&pi[pi_idx], ka, sc), w, h);
                dmg_add_rect(&dr, dmg_inst_box(&ci[ci_idx], kc, sc), w, h);
                if (dr.overflow) return false;
            }
        }
    }

    if (is_scroll) dmg_add_diff_outside(&dr, scroll_sc, k_cand, w, h);

    // Unmatched curr prefix and suffix in sb.
    for (uint32_t i = c0; i < lo; i++) {
        int kc;
        if (!dmg_inst_plain_kind(&ci[i], &kc)) return false;
        dmg_add_rect(&dr, dmg_inst_box(&ci[i], kc, scroll_sc), w, h);
        if (dr.overflow) return false;
    }
    for (uint32_t i = hi; i < c0 + cn; i++) {
        int kc;
        if (!dmg_inst_plain_kind(&ci[i], &kc)) return false;
        dmg_add_rect(&dr, dmg_inst_box(&ci[i], kc, scroll_sc), w, h);
        if (dr.overflow) return false;
    }
    // Unmatched prev prefix and suffix in sb: dirty their blit destination inside k_cand (or directly if stationary).
    uint32_t p_lo = (uint32_t)((int32_t)lo + di);
    uint32_t p_hi = (uint32_t)((int32_t)hi + di);
    for (uint32_t i = p0; i < p_lo; i++) {
        int ka;
        if (!dmg_inst_plain_kind(&pi[i], &ka)) return false;
        ZrDmgBox bx = dmg_inst_box(&pi[i], ka, scroll_sc);
        if (is_scroll) {
            ZrDmgBox in_sk = dmg_box_and(bx, src_k);
            if (!dmg_box_empty(in_sk)) {
                dmg_add_rect(&dr, (ZrDmgBox){ in_sk.x0 + sdx, in_sk.y0 + sdy, in_sk.x1 + sdx, in_sk.y1 + sdy }, w, h);
                if (dr.overflow) return false;
            }
        } else {
            dmg_add_rect(&dr, bx, w, h);
            if (dr.overflow) return false;
        }
    }
    for (uint32_t i = p_hi; i < p0 + pn; i++) {
        int ka;
        if (!dmg_inst_plain_kind(&pi[i], &ka)) return false;
        ZrDmgBox bx = dmg_inst_box(&pi[i], ka, scroll_sc);
        if (is_scroll) {
            ZrDmgBox in_sk = dmg_box_and(bx, src_k);
            if (!dmg_box_empty(in_sk)) {
                dmg_add_rect(&dr, (ZrDmgBox){ in_sk.x0 + sdx, in_sk.y0 + sdy, in_sk.x1 + sdx, in_sk.y1 + sdy }, w, h);
                if (dr.overflow) return false;
            }
        } else {
            dmg_add_rect(&dr, bx, w, h);
            if (dr.overflow) return false;
        }
    }
    for (uint32_t d = 0; d < ndiff; d++) {
        dmg_add_rect(&dr, diff_new[d], w, h);
        dmg_add_rect(&dr, diff_old[d], w, h);
        ZrDmgBox in_sk = dmg_box_and(diff_old[d], src_k);
        if (!dmg_box_empty(in_sk)) {
            dmg_add_rect(&dr, (ZrDmgBox){ in_sk.x0 + sdx, in_sk.y0 + sdy, in_sk.x1 + sdx, in_sk.y1 + sdy }, w, h);
        }
        if (dr.overflow) return false;
    }
    if (dr.area >= dr.limit) return false;

    out->active = true;
    out->has_scroll = is_scroll;
    out->verified_plain = true;
    out->dx = is_scroll ? sdx : 0;
    out->dy = is_scroll ? sdy : 0;
    out->kx0 = is_scroll ? (uint32_t)k_cand.x0 : 0;
    out->ky0 = is_scroll ? (uint32_t)k_cand.y0 : 0;
    out->kx1 = is_scroll ? (uint32_t)k_cand.x1 : 0;
    out->ky1 = is_scroll ? (uint32_t)k_cand.y1 : 0;
    out->ndirty = dr.n;
    for (uint32_t d = 0; d < dr.n; d++) {
        out->dirty[d] = (MTLScissorRect){
            (NSUInteger)dr.r[d].x0,
            (NSUInteger)dr.r[d].y0,
            (NSUInteger)(dr.r[d].x1 - dr.r[d].x0),
            (NSUInteger)(dr.r[d].y1 - dr.r[d].y0),
        };
    }
    *out_dirty_px = dr.area;
    return true;
}

static bool damage_plan(ZrSurface *s, ZrPlane *dst, const void *instances, uint32_t count, const zr_mtl_batch *batches,
                        uint32_t nbatches, uint32_t nimages, const float clear[4], uint32_t w, uint32_t h,
                        ZrDamagePlan *out, ZrPlane **blit_src_out) {
    memset(out, 0, sizeof *out);
    *blit_src_out = nil;
    ZrMtl *g = s->c;
    ZrComposition *p = s->composition;
    if (p) { p->curr_draws_valid = false; p->dmg_skipped = false; }
    static int force_dmg = -1;
    if (force_dmg < 0) {
        const char *fv = getenv("ZROWUI_MAC_FORCE_DAMAGE");
        force_dmg = (fv && fv[0] && fv[0] != '0') ? 1 : 0;
    }
    if (!force_dmg && !g->no_damage && p && s->bound && !s->effect_count && !nimages &&
        g->device.hasUnifiedMemory && (uint64_t)w * (uint64_t)h <= 4ULL * 1920ULL * 1080ULL) {
        uint64_t gema = atomic_load_explicit(&s->full_gpu_ema_ns, memory_order_relaxed);
        // Wait for 4 warm full frames before trusting GPU EMA so cold Frame 0 never traps damage on forever.
        if (p->full_seen < 4u || (p->dmg_seen >= 120u)) {
            p->full_seen++;
            p->dmg_seen = 0u;
            p->dmg_skipped = true;
            if (g->gpu_stats) {
                os_unfair_lock_lock(&g->gpu_stats_lock);
                g->gs_dmg_full++;
                os_unfair_lock_unlock(&g->gpu_stats_lock);
            }
            return false;
        }
        if (gema > 0 && gema < 2500000ULL) {
            p->dmg_skipped = true;
            if (g->gpu_stats) {
                os_unfair_lock_lock(&g->gpu_stats_lock);
                g->gs_dmg_full++;
                os_unfair_lock_unlock(&g->gpu_stats_lock);
            }
            return false;
        }
        p->dmg_seen++;
    }
    if (g->no_damage || !p || s->effect_count || nimages || !count || count > ZR_DMG_DRAW_CAP || !nbatches ||
        dst->texture.pixelFormat != MTLPixelFormatBGRA8Unorm || g->stride != sizeof(zr_mtl_inst)) {
        if (g->gpu_stats) {
            os_unfair_lock_lock(&g->gpu_stats_lock);
            g->gs_dmg_full++;
            os_unfair_lock_unlock(&g->gpu_stats_lock);
        }
        return false;
    }
    if (p->snapshot_w && (w != p->snapshot_w || h != p->snapshot_h || memcmp(clear, p->clear, sizeof p->clear) != 0)) {
        p->consec_full = 0;
        p->full_probe_skip = 0;
    }

    // After repeated consecutive full redraws, skip fast scroll scans and hash planning
    // regardless of whether `count` fluctuates (e.g. streaming text appending words or
    // reflowing paragraphs). `remember_plane` leaves `snapshot_plane == nil` during skip
    // frames 1..14 and saves a baseline snapshot on skip frame 15 so frame 16 re-probes.
    if (p->consec_full >= 8u && ((++p->full_probe_skip) & 15u) != 0u) {
        if (g->gpu_stats) {
            os_unfair_lock_lock(&g->gpu_stats_lock);
            g->gs_dmg_full++;
            os_unfair_lock_unlock(&g->gpu_stats_lock);
        }
        return false;
    }

    if (!p->snapshot_plane || p->snapshot_plane == dst || !p->count || !p->snapshot ||
        w != p->snapshot_w || h != p->snapshot_h || p->atlas != atomic_load(&g->atlas_gen) ||
        memcmp(clear, p->clear, sizeof p->clear) != 0) {
        // If a scheduled 16th-frame re-probe missed its baseline (e.g. atlas_gen bumped or
        // frame 15 transiently skipped saving), re-arm frame 15 so `remember_plane` captures
        // a fresh baseline at the end of this frame and probes on the very next frame.
        if (p->consec_full >= 8u && (p->full_probe_skip & 15u) == 0u) {
            p->full_probe_skip = 15u;
        }
        if (g->gpu_stats) {
            os_unfair_lock_lock(&g->gpu_stats_lock);
            g->gs_dmg_full++;
            os_unfair_lock_unlock(&g->gpu_stats_lock);
        }
        return false;
    }
    if (!ensure_clear_pipeline(g)) return false;

    const zr_mtl_inst *pi = (const zr_mtl_inst *)p->snapshot;
    const zr_mtl_batch *pb = (const zr_mtl_batch *)(pi + p->count);
    const zr_mtl_inst *ci = (const zr_mtl_inst *)instances;

    if (nbatches == p->nbatches) {
        int64_t total_px_fast = (int64_t)w * (int64_t)h;
        int64_t fast_a_limit = (int64_t)((double)total_px_fast * 0.20);
        int64_t fast_b_limit = (int64_t)((double)total_px_fast * 0.65);
        int64_t fast_dirty_px = 0;
        bool fast_ok = false;
        if (count == p->count && memcmp(batches, pb, (size_t)nbatches * sizeof(*batches)) == 0) {
            fast_ok = dmg_try_direct_shift(pi, ci, count, batches, nbatches, w, h, fast_b_limit, out, &fast_dirty_px);
        }
        if (!fast_ok) {
            fast_ok = dmg_try_sliding_shift(pi, p->count, pb, ci, count, batches, nbatches, w, h, fast_a_limit, fast_b_limit, out, &fast_dirty_px);
        }
        if (fast_ok) {
            p->consec_full = 0;
            p->full_probe_skip = 0;
            out->prev_tex = p->snapshot_plane->texture;
            *blit_src_out = p->snapshot_plane;
            if (g->gpu_stats) {
                os_unfair_lock_lock(&g->gpu_stats_lock);
                g->gs_dmg_hits++;
                if (out->has_scroll) g->gs_dmg_scrolls++;
                g->gs_dmg_dirty_px += (double)fast_dirty_px;
                g->gs_dmg_total_px += (double)total_px_fast;
                os_unfair_lock_unlock(&g->gpu_stats_lock);
            }
            return true;
        }
    }

    // Above ZR_DMG_HASH_CAP instances, O(N) hash-table diffing costs ~3M CPU instructions on
    // the main thread. Probe 32 evenly spaced instances (checking both `idx` and tail-aligned
    // `idx + delta_c` so single insertions in a large document still pass): if < 75% (24/32)
    // match, most draws changed/reflowed and redrawing directly is far cheaper than hashing.
    if (count > ZR_DMG_HASH_CAP || p->count > ZR_DMG_HASH_CAP) {
        uint32_t min_c = count < p->count ? count : p->count;
        uint32_t max_c = count > p->count ? count : p->count;
        if (min_c < 32u || (max_c - min_c) * 4u > max_c) goto full_redraw;
        int32_t delta_c = (int32_t)count - (int32_t)p->count;
        uint32_t step = min_c / 32u;
        uint32_t matched = 0u;
        for (uint32_t s_i = 0u, idx = 0u; s_i < 32u && idx < p->count; s_i++, idx += step) {
            bool eq = (idx < count && dmg_inst_eq(&pi[idx], &ci[idx]));
            if (!eq && delta_c != 0) {
                int64_t shifted = (int64_t)idx + (int64_t)delta_c;
                if (shifted >= 0 && shifted < (int64_t)count && dmg_inst_eq(&pi[idx], &ci[(uint32_t)shifted])) {
                    eq = true;
                }
            }
            if (eq) matched++;
        }
        if (matched < 24u) goto full_redraw;
    }

    if (!dmg_ensure_scratch(p, p->count, count)) goto full_redraw;

    ZrDmgDraw *pdraws = (ZrDmgDraw *)p->prev_draws;
    ZrDmgDraw *cdraws = (ZrDmgDraw *)p->curr_draws;
    uint32_t P = 0, C = 0;
    if (p->prev_draws_valid) {
        P = p->prev_ndraws;
    } else {
        if (!dmg_extract_draws(pi, p->count, pb, p->nbatches, w, h, pdraws, &P)) goto full_redraw;
        p->prev_ndraws = P;
        p->prev_draws_valid = true;
    }
    if (!dmg_extract_draws(ci, count, batches, nbatches, w, h, cdraws, &C)) goto full_redraw;
    p->curr_ndraws = C;
    p->curr_w = w;
    p->curr_h = h;
    p->curr_insts_ptr = instances;
    p->curr_insts_count = count;
    p->curr_nbatches = nbatches;
    p->curr_draws_valid = true;

    uint32_t hcap = 16;
    uint32_t max_n = P > C ? P : C;
    if (max_n < 16) max_n = 16;
    while (hcap < max_n * 2) hcap *= 2;
    uint8_t *cur = (uint8_t *)p->dmg_buf;
    int32_t *vis_head = (int32_t *)cur;   cur += hcap * sizeof(int32_t);
    int32_t *pos_head = (int32_t *)cur;   cur += hcap * sizeof(int32_t);
    int32_t *vis_next = (int32_t *)cur;   cur += p->count * sizeof(int32_t);
    int32_t *pos_next = (int32_t *)cur;   cur += p->count * sizeof(int32_t);
    int32_t *cmatch_p = (int32_t *)cur;   cur += count * sizeof(int32_t);
    uint8_t *pused = cur;                 cur += p->count;
    uint8_t *cmode = cur;

    uint32_t mask = hcap - 1;
    memset(vis_head, 0xff, hcap * sizeof(int32_t));
    memset(pos_head, 0xff, hcap * sizeof(int32_t));
    for (int32_t i = (int32_t)P - 1; i >= 0; i--) {
        uint32_t vb = (uint32_t)dmg_vote_key(pdraws, (uint32_t)i, P) & mask;
        vis_next[i] = vis_head[vb];
        vis_head[vb] = i;
        uint32_t pbkt = (uint32_t)pdraws[i].full_hash & mask;
        pos_next[i] = pos_head[pbkt];
        pos_head[pbkt] = i;
    }

    // 1. Vote on dominant integer scroll delta (dx, dy) != (0, 0) weighted by bbox area and hit count.
    struct { int32_t dx, dy; int64_t area; uint32_t hits; } votes[16] = {{0}};
    uint32_t nvotes = 0;
    uint32_t sampled = 0;
    uint32_t step = C > 192 ? C / 192 : 1;
    for (uint32_t j = 0; j < C && sampled < 160; j += step) {
        const ZrDmgDraw *cd = &cdraws[j];
        int32_t exact_at = pos_head[(uint32_t)cd->full_hash & mask];
        bool already_stat = false;
        for (int32_t k = exact_at, lim = 0; k >= 0 && lim < 4; k = pos_next[k], lim++) {
            if (dmg_draw_eq_shifted(pi, p->count, &pdraws[k], ci, count, cd, 0, 0)) {
                already_stat = true;
                break;
            }
        }
        if (already_stat) continue;
        bool is_tri = cd->kind == 2 && j + 2 < C && cdraws[j + 1].kind == 2 && cdraws[j + 2].kind == 2;
        uint64_t vk = dmg_vote_key(cdraws, j, C);
        int32_t k = vis_head[(uint32_t)vk & mask];
        int probes = 0;
        for (; k >= 0 && probes < 16; k = vis_next[k], probes++) {
            const ZrDmgDraw *pd = &pdraws[k];
            if (pd->vis_hash != cd->vis_hash) continue;
            float fdx = ci[cd->first].rect[0] - pi[pd->first].rect[0];
            float fdy = ci[cd->first].rect[1] - pi[pd->first].rect[1];
            if (!isfinite(fdx) || !isfinite(fdy) || fdx != truncf(fdx) || fdy != truncf(fdy)) continue;
            int32_t dx = (int32_t)fdx, dy = (int32_t)fdy;
            if ((dx == 0 && dy == 0) || abs(dx) >= (int32_t)w || abs(dy) >= (int32_t)h) continue;
            if (!dmg_draw_eq_shifted(pi, p->count, pd, ci, count, cd, dx, dy)) continue;
            if (is_tri) {
                if ((uint32_t)k + 2 >= P) continue;
                if (!dmg_draw_eq_shifted(pi, p->count, &pdraws[k + 1], ci, count, &cdraws[j + 1], dx, dy)) continue;
            }
            int64_t area = dmg_box_area((ZrDmgBox){ cd->bx0, cd->by0, cd->bx1, cd->by1 });
            if (area <= 0) continue;
            uint32_t slot = nvotes;
            for (uint32_t v = 0; v < nvotes; v++) {
                if (votes[v].dx == dx && votes[v].dy == dy) { slot = v; break; }
            }
            if (slot == nvotes && slot < 16) {
                votes[slot].dx = dx;
                votes[slot].dy = dy;
                votes[slot].area = 0;
                votes[slot].hits = 0;
                nvotes++;
            }
            if (slot < 16) {
                votes[slot].area += area;
                votes[slot].hits++;
            }
            sampled++;
            break;
        }
    }

    int32_t best_dx = 0, best_dy = 0;
    int64_t best_vote = 0;
    uint32_t best_hits = 0;
    for (uint32_t v = 0; v < nvotes; v++) {
        if (votes[v].area > best_vote || (votes[v].area == best_vote && votes[v].hits > best_hits)) {
            best_vote = votes[v].area;
            best_hits = votes[v].hits;
            best_dx = votes[v].dx;
            best_dy = votes[v].dy;
        }
    }
    bool try_scroll = (best_dx != 0 || best_dy != 0) && (best_vote >= 16384 || best_hits >= 12);

    int64_t total_px = (int64_t)w * (int64_t)h;
    // Keep non-scroll partial damage below 20% on Apple Silicon TBDR to avoid 4x DRAM traffic.
    int64_t mode_a_limit = (int64_t)((double)total_px * 0.20);
    int64_t mode_b_limit = (int64_t)((double)total_px * 0.65);

    // 2. Match draws monotonically: Mode B (scroll + stationary) or Mode A (stationary only).
    memset(pused, 0, P);
    memset(cmode, 0, C); // 0=dirty, 1=stat, 2=scroll
    int32_t stat_cursor = -1, scroll_cursor = -1;
    ZrDmgBox kc_box = { (int32_t)w, (int32_t)h, 0, 0 }, kp_box = { (int32_t)w, (int32_t)h, 0, 0 };
    uint32_t nscroll = 0;

    if (!try_scroll) {
        // Fast Mode A: accumulate dirty rects inline and abort immediately once >= 20% of target is dirty.
        ZrDmgRects dr = { .n = 0, .area = 0, .limit = mode_a_limit, .overflow = false };
        for (uint32_t j = 0; j < C; j++) {
            const ZrDmgDraw *cd = &cdraws[j];
            int32_t found_p = -1;
            for (int32_t k = pos_head[(uint32_t)cd->full_hash & mask]; k >= 0; k = pos_next[k]) {
                if (k <= stat_cursor || pused[k]) continue;
                if (dmg_draw_eq_shifted(pi, p->count, &pdraws[k], ci, count, cd, 0, 0)) {
                    found_p = k;
                    break;
                }
            }
            if (found_p >= 0) {
                pused[found_p] = 1;
                stat_cursor = found_p;
            } else {
                dmg_add_rect(&dr, (ZrDmgBox){ cd->bx0, cd->by0, cd->bx1, cd->by1 }, w, h);
                if (dr.overflow) goto full_redraw;
            }
        }
        for (uint32_t i = 0; i < P; i++) {
            if (pused[i] != 0) continue;
            dmg_add_rect(&dr, (ZrDmgBox){ pdraws[i].bx0, pdraws[i].by0, pdraws[i].bx1, pdraws[i].by1 }, w, h);
            if (dr.overflow) goto full_redraw;
        }
        p->consec_full = 0;
        p->full_probe_skip = 0;
        out->active = true;
        out->prev_tex = p->snapshot_plane->texture;
        out->has_scroll = false;
        out->ndirty = dr.n;
        for (uint32_t d = 0; d < dr.n; d++) {
            out->dirty[d] = (MTLScissorRect){
                (NSUInteger)dr.r[d].x0,
                (NSUInteger)dr.r[d].y0,
                (NSUInteger)(dr.r[d].x1 - dr.r[d].x0),
                (NSUInteger)(dr.r[d].y1 - dr.r[d].y0),
            };
        }
        *blit_src_out = p->snapshot_plane;
        if (g->gpu_stats) {
            os_unfair_lock_lock(&g->gpu_stats_lock);
            g->gs_dmg_hits++;
            g->gs_dmg_dirty_px += (double)dr.area;
            g->gs_dmg_total_px += (double)total_px;
            os_unfair_lock_unlock(&g->gpu_stats_lock);
        }
        return true;
    }

    for (uint32_t j = 0; j < C; j++) {
        const ZrDmgDraw *cd = &cdraws[j];
        int32_t found_p = -1;
        uint8_t found_mode = 0;

        int32_t sx = cd->ix - best_dx;
        int32_t sy = cd->iy - best_dy;
        uint64_t sh_key = dmg_mix64(cd->vis_hash ^ (((uint64_t)(uint32_t)sx << 32) | (uint32_t)sy));
        for (int32_t k = pos_head[(uint32_t)sh_key & mask]; k >= 0; k = pos_next[k]) {
            if (k <= scroll_cursor || pused[k]) continue;
            if (dmg_draw_eq_shifted(pi, p->count, &pdraws[k], ci, count, cd, best_dx, best_dy)) {
                found_p = k;
                found_mode = 2;
                break;
            }
        }
        if (found_p < 0) {
            for (int32_t k = pos_head[(uint32_t)cd->full_hash & mask]; k >= 0; k = pos_next[k]) {
                if (k <= stat_cursor || pused[k]) continue;
                if (dmg_draw_eq_shifted(pi, p->count, &pdraws[k], ci, count, cd, 0, 0)) {
                    found_p = k;
                    found_mode = 1;
                    break;
                }
            }
        }
        if (found_p >= 0) {
            pused[found_p] = found_mode;
            cmode[j] = found_mode;
            cmatch_p[j] = found_p;
            if (found_mode == 2) {
                scroll_cursor = found_p;
                kc_box = dmg_box_or(kc_box, (ZrDmgBox){ cd->bx0, cd->by0, cd->bx1, cd->by1 });
                kp_box = dmg_box_or(kp_box, (ZrDmgBox){ pdraws[found_p].bx0 + best_dx, pdraws[found_p].by0 + best_dy,
                                                          pdraws[found_p].bx1 + best_dx, pdraws[found_p].by1 + best_dy });
                nscroll++;
            } else {
                stat_cursor = found_p;
            }
        }
    }

    ZrDmgBox k_cand = (nscroll > 0) ? dmg_box_and(kc_box, kp_box) : (ZrDmgBox){ 0, 0, 0, 0 };
    k_cand = dmg_box_and(k_cand, (ZrDmgBox){ 0, 0, (int32_t)w, (int32_t)h });
    // Ensure source region src_k also stays strictly inside [0, w) x [0, h).
    k_cand = dmg_box_and(k_cand, (ZrDmgBox){ best_dx, best_dy, (int32_t)w + best_dx, (int32_t)h + best_dy });
    bool has_scroll = !dmg_box_empty(k_cand) && dmg_box_area(k_cand) >= 16384;
    if (!has_scroll) {
        // Re-match strictly in Mode A if K_cand collapsed.
        memset(pused, 0, P);
        memset(cmode, 0, C);
        stat_cursor = -1;
        for (uint32_t j = 0; j < C; j++) {
            const ZrDmgDraw *cd = &cdraws[j];
            for (int32_t k = pos_head[(uint32_t)cd->full_hash & mask]; k >= 0; k = pos_next[k]) {
                if (k <= stat_cursor || pused[k]) continue;
                if (dmg_draw_eq_shifted(pi, p->count, &pdraws[k], ci, count, cd, 0, 0)) {
                    pused[k] = 1;
                    cmode[j] = 1;
                    cmatch_p[j] = k;
                    stat_cursor = k;
                    break;
                }
            }
        }
        best_dx = best_dy = 0;
        k_cand = (ZrDmgBox){ 0, 0, 0, 0 };
    }

    ZrDmgBox src_k = has_scroll ? (ZrDmgBox){ k_cand.x0 - best_dx, k_cand.y0 - best_dy, k_cand.x1 - best_dx, k_cand.y1 - best_dy }
                                : (ZrDmgBox){ 0, 0, 0, 0 };
    ZrDmgRects dr = { .n = 0, .area = 0, .limit = has_scroll ? mode_b_limit : mode_a_limit, .overflow = false };
    ZrDmgBox earlier_scroll_c = { (int32_t)w, (int32_t)h, 0, 0 };
    ZrDmgBox earlier_scroll_p = { (int32_t)w, (int32_t)h, 0, 0 };
    bool seen_scroll = false;

    for (uint32_t j = 0; j < C; j++) {
        const ZrDmgDraw *cd = &cdraws[j];
        ZrDmgBox cb = { cd->bx0, cd->by0, cd->bx1, cd->by1 };
        if (cmode[j] == 0) {
            dmg_add_rect(&dr, cb, w, h);
        } else if (cmode[j] == 2) {
            if (!has_scroll) {
                dmg_add_rect(&dr, cb, w, h);
            } else {
                // Any portion of a scroll draw extending outside K_cand must be dirtied.
                const ZrDmgDraw *pd = &pdraws[cmatch_p[j]];
                ZrDmgBox pb = { pd->bx0, pd->by0, pd->bx1, pd->by1 };
                dmg_add_diff_outside(&dr, cb, k_cand, w, h);
                dmg_add_diff_outside(&dr, pb, k_cand, w, h);
                seen_scroll = true;
                earlier_scroll_c = dmg_box_or(earlier_scroll_c, cb);
                earlier_scroll_p = dmg_box_or(earlier_scroll_p, pb);
            }
        } else if (has_scroll) {
            // Stationary draw during scroll: safe across K_cand only if shift-invariant AND no earlier scroll overlapped it.
            const ZrDmgDraw *pd = &pdraws[cmatch_p[j]];
            ZrDmgBox pb = { pd->bx0, pd->by0, pd->bx1, pd->by1 };
            ZrDmgBox c_in_k = dmg_box_and(cb, k_cand);
            ZrDmgBox p_in_sk = dmg_box_and(pb, src_k);
            if (!dmg_box_empty(c_in_k) || !dmg_box_empty(p_in_sk)) {
                bool overlaps_earlier = seen_scroll &&
                    (!dmg_box_empty(dmg_box_and(cb, earlier_scroll_c)) || !dmg_box_empty(dmg_box_and(pb, earlier_scroll_p)));
                if (overlaps_earlier || !dmg_shift_invariant(ci, count, batches, cd, best_dx, best_dy, k_cand, src_k)) {
                    dmg_add_rect(&dr, c_in_k, w, h);
                    if (!dmg_box_empty(p_in_sk)) {
                        dmg_add_rect(&dr, (ZrDmgBox){ p_in_sk.x0 + best_dx, p_in_sk.y0 + best_dy,
                                                      p_in_sk.x1 + best_dx, p_in_sk.y1 + best_dy }, w, h);
                    }
                }
            }
        }
        if (dr.overflow) goto full_redraw;
    }
    for (uint32_t i = 0; i < P; i++) {
        if (pused[i] != 0) continue;
        const ZrDmgDraw *pd = &pdraws[i];
        ZrDmgBox pb = { pd->bx0, pd->by0, pd->bx1, pd->by1 };
        if (has_scroll) {
            ZrDmgBox in_sk = dmg_box_and(pb, src_k);
            if (!dmg_box_empty(in_sk)) {
                dmg_add_rect(&dr, (ZrDmgBox){ in_sk.x0 + best_dx, in_sk.y0 + best_dy,
                                              in_sk.x1 + best_dx, in_sk.y1 + best_dy }, w, h);
            }
            dmg_add_diff_outside(&dr, pb, k_cand, w, h);
        } else {
            dmg_add_rect(&dr, pb, w, h);
        }
        if (dr.overflow) goto full_redraw;
    }

    if (dr.area >= dr.limit) {
    full_redraw:
        if (p->consec_full < UINT32_MAX) p->consec_full++;
        if (p->consec_full >= 8u) dmg_release_scratch(p);
        if (g->gpu_stats) {
            os_unfair_lock_lock(&g->gpu_stats_lock);
            g->gs_dmg_full++;
            os_unfair_lock_unlock(&g->gpu_stats_lock);
        }
        return false;
    }

    p->consec_full = 0;
    p->full_probe_skip = 0;
    out->active = true;
    out->prev_tex = p->snapshot_plane->texture;
    out->has_scroll = has_scroll;
    out->dx = best_dx;
    out->dy = best_dy;
    out->kx0 = has_scroll ? (uint32_t)k_cand.x0 : 0;
    out->ky0 = has_scroll ? (uint32_t)k_cand.y0 : 0;
    out->kx1 = has_scroll ? (uint32_t)k_cand.x1 : 0;
    out->ky1 = has_scroll ? (uint32_t)k_cand.y1 : 0;
    out->ndirty = dr.n;
    for (uint32_t d = 0; d < dr.n; d++) {
        out->dirty[d] = (MTLScissorRect){
            (NSUInteger)dr.r[d].x0,
            (NSUInteger)dr.r[d].y0,
            (NSUInteger)(dr.r[d].x1 - dr.r[d].x0),
            (NSUInteger)(dr.r[d].y1 - dr.r[d].y0),
        };
    }
    *blit_src_out = p->snapshot_plane;
    if (g->gpu_stats) {
        os_unfair_lock_lock(&g->gpu_stats_lock);
        g->gs_dmg_hits++;
        if (has_scroll) g->gs_dmg_scrolls++;
        g->gs_dmg_dirty_px += (double)dr.area;
        g->gs_dmg_total_px += (double)total_px;
        os_unfair_lock_unlock(&g->gpu_stats_lock);
    }
    return true;
}
