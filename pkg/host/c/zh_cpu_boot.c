#ifndef __wasm__
#include "zh_cpu_boot.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline float satf(float x) {
    if (!(x > 0.0f)) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    return x;
}

static inline float clampf(float x, float lo, float hi) {
    if (!(x > lo)) return lo;
    if (x >= hi) return hi;
    return x;
}

static inline uint8_t quant_u8(float v) {
    if (!(v > 0.0f)) return 0u;
    if (v >= 1.0f) return 255u;
    return (uint8_t)(v * 255.0f + 0.5f);
}

static inline int finite4(const float v[4]) {
    return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]) && isfinite(v[3]);
}

static inline int nonneg_finite4(const float v[4]) {
    return (v[0] >= 0.0f && isfinite(v[0])) &&
           (v[1] >= 0.0f && isfinite(v[1])) &&
           (v[2] >= 0.0f && isfinite(v[2])) &&
           (v[3] >= 0.0f && isfinite(v[3]));
}

static inline int kind_of(float k) {
    if (k == 0.0f) return ZH_CPU_KIND_FILL;
    if (k == 1.0f) return ZH_CPU_KIND_SHADOW;
    if (k == 2.0f) return ZH_CPU_KIND_MASK;
    if (k == 3.0f) return ZH_CPU_KIND_COLOR;
    if (k == 4.0f) return ZH_CPU_KIND_CLIP;
    if (k == 5.0f) return ZH_CPU_KIND_EXT;
    if (k == 6.0f) return ZH_CPU_KIND_IMAGE;
    return -1;
}

static inline int32_t clamp_floor_i32(float v, int32_t lo, int32_t hi) {
    if (!(v > (float)lo)) return lo;
    if (v >= (float)hi) return hi;
    int32_t iv = (int32_t)floorf(v);
    if (iv < lo) return lo;
    if (iv > hi) return hi;
    return iv;
}

static inline int32_t clamp_ceil_i32(float v, int32_t lo, int32_t hi) {
    if (!(v > (float)lo)) return lo;
    if (v >= (float)hi) return hi;
    int32_t iv = (int32_t)ceilf(v);
    if (iv < lo) return lo;
    if (iv > hi) return hi;
    return iv;
}

static inline uint32_t pack_px_u32(uint8_t r, uint8_t g, uint8_t b, uint8_t a, int32_t out_rgba) {
    uint8_t bytes[4];
    if (out_rgba) {
        bytes[0] = r;
        bytes[1] = g;
        bytes[2] = b;
        bytes[3] = a;
    } else {
        // Wayland WL_SHM_FORMAT_ARGB8888 (little-endian [B, G, R, A])
        bytes[0] = b;
        bytes[1] = g;
        bytes[2] = r;
        bytes[3] = a;
    }
    uint32_t out;
    memcpy(&out, bytes, 4u);
    return out;
}

static inline void store_px_u8(uint8_t *p, int32_t out_rgba, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (out_rgba) {
        p[0] = r;
        p[1] = g;
        p[2] = b;
        p[3] = a;
    } else {
        p[0] = b;
        p[1] = g;
        p[2] = r;
        p[3] = a;
    }
}

static inline void load_px_f(const uint8_t *p, int32_t out_rgba, float *r, float *g, float *b, float *a) {
    const float inv255 = 1.0f / 255.0f;
    if (out_rgba) {
        *r = (float)p[0] * inv255;
        *g = (float)p[1] * inv255;
        *b = (float)p[2] * inv255;
    } else {
        *b = (float)p[0] * inv255;
        *g = (float)p[1] * inv255;
        *r = (float)p[2] * inv255;
    }
    *a = (float)p[3] * inv255;
}

static void fill_rect_u32(uint8_t *dst, uint32_t dst_stride,
                          int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t px32) {
    if (x0 >= x1 || y0 >= y1) return;
    int32_t span = x1 - x0;
    if ((((uintptr_t)dst | (uintptr_t)dst_stride) & 3u) == 0u) {
        for (int32_t y = y0; y < y1; y++) {
            uint32_t *row = (uint32_t *)(dst + (size_t)y * (size_t)dst_stride) + x0;
            for (int32_t i = 0; i < span; i++) row[i] = px32;
        }
    } else {
        uint8_t b4[4];
        memcpy(b4, &px32, 4u);
        for (int32_t y = y0; y < y1; y++) {
            uint8_t *row = dst + (size_t)y * (size_t)dst_stride + (size_t)x0 * 4u;
            for (int32_t i = 0; i < span; i++) memcpy(row + (size_t)i * 4u, b4, 4u);
        }
    }
}

static inline float area_coverage(float px, float py, const float rect[4]) {
    float cx = satf(fminf(rect[0] + rect[2], px + 0.5f) - fmaxf(rect[0], px - 0.5f));
    float cy = satf(fminf(rect[1] + rect[3], py + 0.5f) - fmaxf(rect[1], py - 0.5f));
    return cx * cy;
}

static inline float sd_round_rect(float px, float py, const float rect[4], const float radii[4]) {
    float hx = rect[2] * 0.5f;
    float hy = rect[3] * 0.5f;
    float qx = (px - rect[0]) - hx;
    float qy = (py - rect[1]) - hy;
    float r = (qx < 0.0f) ? ((qy < 0.0f) ? radii[0] : radii[3])
                          : ((qy < 0.0f) ? radii[1] : radii[2]);
    float ax = (fabsf(qx) - hx) + r;
    float ay = (fabsf(qy) - hy) + r;
    float mx = ax > 0.0f ? ax : 0.0f;
    float my = ay > 0.0f ? ay : 0.0f;
    float inside = fminf(fmaxf(ax, ay), 0.0f);
    return sqrtf(mx * mx + my * my) + inside - r;
}

static inline float rect_coverage(float px, float py, const float rect[4], const float radii[4]) {
    float qx = (px - rect[0]) - (rect[2] * 0.5f);
    float qy = (py - rect[1]) - (rect[3] * 0.5f);
    float r = (qx < 0.0f) ? ((qy < 0.0f) ? radii[0] : radii[3])
                          : ((qy < 0.0f) ? radii[1] : radii[2]);
    if (r > 0.0f) {
        return satf(0.5f - sd_round_rect(px, py, rect, radii));
    }
    return area_coverage(px, py, rect);
}

static inline void inner_radii_uniform(const float inner[4], const float radii[4], float bw, float out[4]) {
    float r0 = fmaxf(fabsf(radii[0]) - bw, 0.0f);
    float r1 = fmaxf(fabsf(radii[1]) - bw, 0.0f);
    float r2 = fmaxf(fabsf(radii[2]) - bw, 0.0f);
    float r3 = fmaxf(fabsf(radii[3]) - bw, 0.0f);
    float f = 1.0f;
    float s = r0 + r1;
    if (s > inner[2] && s > 0.0f) f = fminf(f, inner[2] / s);
    s = r3 + r2;
    if (s > inner[2] && s > 0.0f) f = fminf(f, inner[2] / s);
    s = r0 + r3;
    if (s > inner[3] && s > 0.0f) f = fminf(f, inner[3] / s);
    s = r1 + r2;
    if (s > inner[3] && s > 0.0f) f = fminf(f, inner[3] / s);
    out[0] = fmaxf(r0 * f, 0.0f);
    out[1] = fmaxf(r1 * f, 0.0f);
    out[2] = fmaxf(r2 * f, 0.0f);
    out[3] = fmaxf(r3 * f, 0.0f);
}

typedef struct zh_glyph_tap {
    uint32_t t00x, t00y;
    uint32_t t11x, t11y;
    float fx, fy;
} zh_glyph_tap;

static inline int glyph_tap(const float r[4], const float a[4], float px, float py, zh_glyph_tap *g) {
    if (r[2] <= 0.0f || r[3] <= 0.0f || a[2] <= 0.0f || a[3] <= 0.0f) return 0;
    if (a[0] < 0.0f || a[1] < 0.0f || !isfinite(a[0]) || !isfinite(a[1]) ||
        !isfinite(a[2]) || !isfinite(a[3])) return 0;
    float sx = ((px - r[0]) * (a[2] / r[2])) - 0.5f;
    float sy = ((py - r[1]) * (a[3] / r[3])) - 0.5f;
    if (!isfinite(sx) || !isfinite(sy)) return 0;
    float flx = floorf(sx);
    float fly = floorf(sy);
    float hix = a[2] - 1.0f;
    float hiy = a[3] - 1.0f;
    if (hix < 0.0f) hix = 0.0f;
    if (hiy < 0.0f) hiy = 0.0f;
    float axf = a[0], ayf = a[1];
    if (axf >= 4294967296.0f || ayf >= 4294967296.0f) return 0;
    uint32_t ax = (uint32_t)axf;
    uint32_t ay = (uint32_t)ayf;
    float u0 = clampf(flx, 0.0f, hix);
    float v0 = clampf(fly, 0.0f, hiy);
    float u1 = clampf(flx + 1.0f, 0.0f, hix);
    float v1 = clampf(fly + 1.0f, 0.0f, hiy);
    if (u1 > 4294967295.0f || v1 > 4294967295.0f) return 0;
    uint32_t dx0 = (uint32_t)u0, dy0 = (uint32_t)v0;
    uint32_t dx1 = (uint32_t)u1, dy1 = (uint32_t)v1;
    if (dx0 > UINT32_MAX - ax || dy0 > UINT32_MAX - ay ||
        dx1 > UINT32_MAX - ax || dy1 > UINT32_MAX - ay) return 0;
    g->fx = sx - flx;
    g->fy = sy - fly;
    g->t00x = ax + dx0;
    g->t00y = ay + dy0;
    g->t11x = ax + dx1;
    g->t11y = ay + dy1;
    return 1;
}

static inline float read_mask_u8(const uint8_t *px, size_t len, uint32_t mw, uint32_t mh, uint32_t tx, uint32_t ty) {
    if (!px || mw == 0u || tx >= mw || ty >= mh) return 0.0f;
    if ((size_t)ty > len / (size_t)mw) return 0.0f;
    size_t idx = (size_t)ty * (size_t)mw + (size_t)tx;
    if (idx >= len) return 0.0f;
    return (float)px[idx] * (1.0f / 255.0f);
}

static inline void read_color_rgba8(const uint8_t *px, size_t len, uint32_t cw, uint32_t ch,
                                    uint32_t tx, uint32_t ty, float out[4]) {
    size_t max_px = len / 4u;
    if (!px || cw == 0u || tx >= cw || ty >= ch || max_px == 0u ||
        (size_t)ty > max_px / (size_t)cw) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    size_t px_idx = (size_t)ty * (size_t)cw + (size_t)tx;
    if (px_idx >= max_px) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    size_t idx = px_idx * 4u;
    const float inv255 = 1.0f / 255.0f;
    out[0] = (float)px[idx + 0u] * inv255;
    out[1] = (float)px[idx + 1u] * inv255;
    out[2] = (float)px[idx + 2u] * inv255;
    out[3] = (float)px[idx + 3u] * inv255;
}

static inline float scaled_mask(const float r[4], const float a[4], float px, float py,
                                const uint8_t *mask_px, size_t mask_len, uint32_t mw, uint32_t mh) {
    zh_glyph_tap g;
    if (!glyph_tap(r, a, px, py, &g)) return 0.0f;
    float c00 = read_mask_u8(mask_px, mask_len, mw, mh, g.t00x, g.t00y);
    float c10 = read_mask_u8(mask_px, mask_len, mw, mh, g.t11x, g.t00y);
    float c01 = read_mask_u8(mask_px, mask_len, mw, mh, g.t00x, g.t11y);
    float c11 = read_mask_u8(mask_px, mask_len, mw, mh, g.t11x, g.t11y);
    float top = c00 + (c10 - c00) * g.fx;
    float bot = c01 + (c11 - c01) * g.fx;
    return top + (bot - top) * g.fy;
}

static inline void scaled_color(const float r[4], const float a[4], float px, float py,
                                const uint8_t *color_px, size_t color_len, uint32_t cw, uint32_t ch,
                                float out[4]) {
    zh_glyph_tap g;
    if (!glyph_tap(r, a, px, py, &g)) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    float c00[4], c10[4], c01[4], c11[4];
    read_color_rgba8(color_px, color_len, cw, ch, g.t00x, g.t00y, c00);
    read_color_rgba8(color_px, color_len, cw, ch, g.t11x, g.t00y, c10);
    read_color_rgba8(color_px, color_len, cw, ch, g.t00x, g.t11y, c01);
    read_color_rgba8(color_px, color_len, cw, ch, g.t11x, g.t11y, c11);
    for (int k = 0; k < 4; k++) {
        float top = c00[k] + (c10[k] - c00[k]) * g.fx;
        float bot = c01[k] + (c11[k] - c01[k]) * g.fx;
        out[k] = top + (bot - top) * g.fy;
    }
}

static inline int unscaled_atlas_coord(const float r[4], const float a[4], float px, float py,
                                       uint32_t *tx, uint32_t *ty) {
    if (a[0] < 0.0f || a[1] < 0.0f || !isfinite(a[0]) || !isfinite(a[1])) return 0;
    if (a[0] >= 4294967296.0f || a[1] >= 4294967296.0f) return 0;
    float fx = floorf(px - r[0]);
    float fy = floorf(py - r[1]);
    if (fx < 0.0f || fy < 0.0f || fx >= 4294967296.0f || fy >= 4294967296.0f) return 0;
    uint32_t ax = (uint32_t)a[0], ay = (uint32_t)a[1];
    uint32_t dx = (uint32_t)fx, dy = (uint32_t)fy;
    if (dx > UINT32_MAX - ax || dy > UINT32_MAX - ay) return 0;
    *tx = ax + dx;
    *ty = ay + dy;
    return 1;
}

static int clip_chain_valid(const zh_cpu_inst *insts, uint32_t inst_count, uint32_t clip) {
    uint32_t r = clip & ZH_CPU_CLIP_MASK;
    uint32_t depth = 0u;
    while (r != 0u) {
        if (depth >= ZH_CPU_MAX_CLIP_DEPTH || r > inst_count) return 0;
        const zh_cpu_inst *s = &insts[r - 1u];
        if ((s->clip & (ZH_CPU_EXT_FLAG | ZH_CPU_WORLD_FLAG)) != 0u) return 0;
        if (!nonneg_finite4(s->radii)) return 0;
        if (!finite4(s->rect)) return 0;
        r = s->clip & ZH_CPU_CLIP_MASK;
        depth++;
    }
    return 1;
}

int32_t zh_cpu_boot_can_raster(const void *instances, uint32_t inst_count,
                               const uint32_t *batches_7, uint32_t batch_count) {
    if (batch_count > 0u && !batches_7) return 0;
    if (inst_count > 0u && !instances) return 0;
    const zh_cpu_inst *insts = (const zh_cpu_inst *)instances;

    for (uint32_t b = 0u; b < batch_count; b++) {
        size_t boff = (size_t)b * 7u;
        uint32_t start = batches_7[boff + 0u];
        uint32_t count = batches_7[boff + 1u];
        uint32_t pclass = batches_7[boff + 6u];
        if ((pclass & ZH_CPU_CLASS_REPLACE) != 0u) return 0;
        if (start > inst_count || count > inst_count - start) return 0;

        for (uint32_t idx = start; idx < start + count; idx++) {
            const zh_cpu_inst *inst = &insts[idx];
            int k = kind_of(inst->kind);
            if (k != ZH_CPU_KIND_FILL && k != ZH_CPU_KIND_MASK &&
                k != ZH_CPU_KIND_COLOR && k != ZH_CPU_KIND_CLIP) {
                return 0;
            }
            if (k == ZH_CPU_KIND_CLIP) continue;
            if ((inst->clip & (ZH_CPU_EXT_FLAG | ZH_CPU_WORLD_FLAG)) != 0u) return 0;
            if (!finite4(inst->rect) || !finite4(inst->radii) || !finite4(inst->color)) return 0;
            if (k == ZH_CPU_KIND_FILL) {
                if (!nonneg_finite4(inst->radii)) return 0;
                if (!isfinite(inst->extra)) return 0;
            }
            if (!clip_chain_valid(insts, inst_count, inst->clip)) return 0;
        }
    }
    return 1;
}

int32_t zh_cpu_boot_raster(uint8_t *dst, uint32_t dst_stride, uint32_t w, uint32_t h, int32_t out_rgba,
                           float clear_r, float clear_g, float clear_b, float clear_a,
                           const void *instances, uint32_t inst_count,
                           const uint32_t *batches_7, uint32_t batch_count,
                           const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                           const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h) {
    if (!dst || w == 0u || h == 0u) return 0;
    if (w > (uint32_t)INT32_MAX || h > (uint32_t)INT32_MAX) return 0;
    if ((uint64_t)dst_stride < (uint64_t)w * 4u) return 0;
    if (!zh_cpu_boot_can_raster(instances, inst_count, batches_7, batch_count)) return 0;

    float ca = satf(clear_a);
    uint32_t clear_px = pack_px_u32(quant_u8(satf(clear_r) * ca),
                                    quant_u8(satf(clear_g) * ca),
                                    quant_u8(satf(clear_b) * ca),
                                    quant_u8(ca),
                                    out_rgba);
    fill_rect_u32(dst, dst_stride, 0, 0, (int32_t)w, (int32_t)h, clear_px);

    const zh_cpu_inst *insts = (const zh_cpu_inst *)instances;
    for (uint32_t b = 0u; b < batch_count; b++) {
        size_t boff = (size_t)b * 7u;
        uint32_t start = batches_7[boff + 0u];
        uint32_t count = batches_7[boff + 1u];
        uint32_t sx0_u = batches_7[boff + 2u];
        uint32_t sy0_u = batches_7[boff + 3u];
        uint32_t sw_u = batches_7[boff + 4u];
        uint32_t sh_u = batches_7[boff + 5u];
        if (sx0_u >= w || sy0_u >= h || sw_u == 0u || sh_u == 0u) continue;
        int32_t sx0 = (int32_t)sx0_u;
        int32_t sy0 = (int32_t)sy0_u;
        int32_t sx1 = (sw_u > w - sx0_u) ? (int32_t)w : (int32_t)(sx0_u + sw_u);
        int32_t sy1 = (sh_u > h - sy0_u) ? (int32_t)h : (int32_t)(sy0_u + sh_u);

        for (uint32_t idx = start; idx < start + count; idx++) {
            const zh_cpu_inst *inst = &insts[idx];
            int k = kind_of(inst->kind);
            if (k == ZH_CPU_KIND_CLIP) continue;
            if (inst->rect[2] <= 0.0f || inst->rect[3] <= 0.0f) continue;

            int32_t x0, y0, x1, y1;
            if (k == ZH_CPU_KIND_FILL) {
                x0 = clamp_floor_i32(inst->rect[0] - 1.0f, sx0, sx1);
                y0 = clamp_floor_i32(inst->rect[1] - 1.0f, sy0, sy1);
                x1 = clamp_ceil_i32(inst->rect[0] + inst->rect[2] + 1.0f, sx0, sx1);
                y1 = clamp_ceil_i32(inst->rect[1] + inst->rect[3] + 1.0f, sy0, sy1);
            } else {
                // Vertex expansion is 0 for MASK and COLOR: pixel center p = (x + 0.5, y + 0.5) must lie in [rect.xy, rect.xy + rect.zw).
                x0 = clamp_ceil_i32(inst->rect[0] - 0.5f, sx0, sx1);
                y0 = clamp_ceil_i32(inst->rect[1] - 0.5f, sy0, sy1);
                x1 = clamp_ceil_i32(inst->rect[0] + inst->rect[2] - 0.5f, sx0, sx1);
                y1 = clamp_ceil_i32(inst->rect[1] + inst->rect[3] - 0.5f, sy0, sy1);
            }

            uint32_t clip_row = inst->clip & ZH_CPU_CLIP_MASK;
            uint32_t r = clip_row;
            while (r != 0u && x0 < x1 && y0 < y1) {
                const zh_cpu_inst *s = &insts[r - 1u];
                if (s->rect[2] <= 0.0f || s->rect[3] <= 0.0f) {
                    x0 = x1;
                    break;
                }
                int32_t cx0 = clamp_floor_i32(s->rect[0] - 1.0f, sx0, sx1);
                int32_t cy0 = clamp_floor_i32(s->rect[1] - 1.0f, sy0, sy1);
                int32_t cx1 = clamp_ceil_i32(s->rect[0] + s->rect[2] + 1.0f, sx0, sx1);
                int32_t cy1 = clamp_ceil_i32(s->rect[1] + s->rect[3] + 1.0f, sy0, sy1);
                if (cx0 > x0) x0 = cx0;
                if (cy0 > y0) y0 = cy0;
                if (cx1 < x1) x1 = cx1;
                if (cy1 < y1) y1 = cy1;
                r = s->clip & ZH_CPU_CLIP_MASK;
            }
            if (x0 >= x1 || y0 >= y1) continue;

            // Fast path for opaque, unclipped, borderless, integer-aligned axis-aligned fills.
            if (k == ZH_CPU_KIND_FILL &&
                clip_row == 0u &&
                inst->extra <= 0.0f &&
                inst->color[3] >= 1.0f &&
                inst->radii[0] == 0.0f && inst->radii[1] == 0.0f &&
                inst->radii[2] == 0.0f && inst->radii[3] == 0.0f &&
                inst->rect[0] == floorf(inst->rect[0]) &&
                inst->rect[1] == floorf(inst->rect[1]) &&
                inst->rect[2] == floorf(inst->rect[2]) &&
                inst->rect[3] == floorf(inst->rect[3])) {
                int32_t ix0 = clamp_ceil_i32(inst->rect[0], x0, x1);
                int32_t iy0 = clamp_ceil_i32(inst->rect[1], y0, y1);
                int32_t ix1 = clamp_floor_i32(inst->rect[0] + inst->rect[2], x0, x1);
                int32_t iy1 = clamp_floor_i32(inst->rect[1] + inst->rect[3], y0, y1);
                uint32_t px32 = pack_px_u32(quant_u8(satf(inst->color[0])),
                                            quant_u8(satf(inst->color[1])),
                                            quant_u8(satf(inst->color[2])),
                                            255u,
                                            out_rgba);
                fill_rect_u32(dst, dst_stride, ix0, iy0, ix1, iy1, px32);
                continue;
            }

            float ic_a = inst->color[3];
            float ic_pr = inst->color[0] * ic_a;
            float ic_pg = inst->color[1] * ic_a;
            float ic_pb = inst->color[2] * ic_a;

            float bw = inst->extra;
            float inner[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            float ir[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            int has_inner = 0;
            float br_u = 0.0f, bg_u = 0.0f, bb_u = 0.0f, ba_u = 0.0f;
            if (k == ZH_CPU_KIND_FILL && bw > 0.0f) {
                inner[0] = inst->rect[0] + bw;
                inner[1] = inst->rect[1] + bw;
                inner[2] = inst->rect[2] - 2.0f * bw;
                inner[3] = inst->rect[3] - 2.0f * bw;
                if (inner[2] > 0.0f && inner[3] > 0.0f) {
                    inner_radii_uniform(inner, inst->radii, bw, ir);
                    has_inner = 1;
                }
                const float inv255 = 1.0f / 255.0f;
                br_u = (float)(inst->border & 0xffu) * inv255;
                bg_u = (float)((inst->border >> 8u) & 0xffu) * inv255;
                bb_u = (float)((inst->border >> 16u) & 0xffu) * inv255;
                ba_u = (float)((inst->border >> 24u) & 0xffu) * inv255;
            }

            int scaled = ((inst->border & 1u) != 0u) ||
                         (inst->rect[2] != inst->radii[2]) ||
                         (inst->rect[3] != inst->radii[3]);

            for (int32_t y = y0; y < y1; y++) {
                float py = (float)y + 0.5f;
                uint8_t *row_ptr = dst + (size_t)y * (size_t)dst_stride;
                for (int32_t x = x0; x < x1; x++) {
                    float px = (float)x + 0.5f;
                    float sr = 0.0f, sg = 0.0f, sb = 0.0f, sa = 0.0f;

                    if (k == ZH_CPU_KIND_FILL) {
                        float cov = rect_coverage(px, py, inst->rect, inst->radii);
                        if (cov <= 0.0f) continue;
                        if (bw <= 0.0f) {
                            sr = ic_pr * cov;
                            sg = ic_pg * cov;
                            sb = ic_pb * cov;
                            sa = ic_a * cov;
                        } else {
                            float inner_cov = has_inner ? rect_coverage(px, py, inner, ir) : 0.0f;
                            float bc = satf(cov - inner_cov);
                            float b_a = ba_u * bc;
                            float b_r = br_u * b_a;
                            float b_g = bg_u * b_a;
                            float b_b = bb_u * b_a;
                            float inv = 1.0f - b_a;
                            sr = b_r + (ic_pr * cov) * inv;
                            sg = b_g + (ic_pg * cov) * inv;
                            sb = b_b + (ic_pb * cov) * inv;
                            sa = b_a + (ic_a * cov) * inv;
                        }
                    } else if (k == ZH_CPU_KIND_MASK) {
                        if (px < inst->rect[0] || px >= inst->rect[0] + inst->rect[2] ||
                            py < inst->rect[1] || py >= inst->rect[1] + inst->rect[3]) {
                            continue;
                        }
                        float cov = 0.0f;
                        if (scaled) {
                            cov = scaled_mask(inst->rect, inst->radii, px, py,
                                              mask_px, mask_len, mask_w, mask_h);
                        } else {
                            uint32_t tx, ty;
                            if (unscaled_atlas_coord(inst->rect, inst->radii, px, py, &tx, &ty)) {
                                cov = read_mask_u8(mask_px, mask_len, mask_w, mask_h, tx, ty);
                            }
                        }
                        if (cov <= 0.0f) continue;
                        sr = ic_pr * cov;
                        sg = ic_pg * cov;
                        sb = ic_pb * cov;
                        sa = ic_a * cov;
                    } else {
                        // ZH_CPU_KIND_COLOR: atlas texels are already premultiplied RGBA8.
                        if (px < inst->rect[0] || px >= inst->rect[0] + inst->rect[2] ||
                            py < inst->rect[1] || py >= inst->rect[1] + inst->rect[3]) {
                            continue;
                        }
                        float tex[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                        if (scaled) {
                            scaled_color(inst->rect, inst->radii, px, py,
                                         color_px, color_len, color_w, color_h, tex);
                        } else {
                            uint32_t tx, ty;
                            if (unscaled_atlas_coord(inst->rect, inst->radii, px, py, &tx, &ty)) {
                                read_color_rgba8(color_px, color_len, color_w, color_h, tx, ty, tex);
                            }
                        }
                        sr = tex[0] * ic_a;
                        sg = tex[1] * ic_a;
                        sb = tex[2] * ic_a;
                        sa = tex[3] * ic_a;
                    }

                    if (clip_row != 0u) {
                        uint32_t cr = clip_row;
                        float cf = 1.0f;
                        while (cr != 0u) {
                            const zh_cpu_inst *s = &insts[cr - 1u];
                            cf *= rect_coverage(px, py, s->rect, s->radii);
                            if (cf <= 0.0f) break;
                            cr = s->clip & ZH_CPU_CLIP_MASK;
                        }
                        if (cf <= 0.0f) continue;
                        sr *= cf;
                        sg *= cf;
                        sb *= cf;
                        sa *= cf;
                    }

                    if (sa <= 0.0f) continue;
                    uint8_t *p = row_ptr + (size_t)x * 4u;
                    if (sa >= 1.0f) {
                        store_px_u8(p, out_rgba, quant_u8(sr), quant_u8(sg), quant_u8(sb), 255u);
                    } else {
                        float dr, dg, db, da;
                        load_px_f(p, out_rgba, &dr, &dg, &db, &da);
                        float inv = 1.0f - sa;
                        store_px_u8(p, out_rgba,
                                    quant_u8(sr + dr * inv),
                                    quant_u8(sg + dg * inv),
                                    quant_u8(sb + db * inv),
                                    quant_u8(sa + da * inv));
                    }
                }
            }
        }
    }
    return 1;
}
#endif
