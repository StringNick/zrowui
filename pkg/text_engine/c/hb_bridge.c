#ifndef __wasm__
#include "hb_bridge.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include <harfbuzz/hb.h>
#include <harfbuzz/hb-ot.h>
#else
#include <hb.h>
#include <hb-ot.h>
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif
#include <stdlib.h>
#include <string.h>

typedef struct ZrHbDrawBuf {
    ZrHbDrawOp *ops;
    uint32_t len;
    uint32_t cap;
    uint32_t max_ops;
    int32_t status;
} ZrHbDrawBuf;

typedef struct ZrHbImageEntry {
    hb_blob_t *blob;
    ZrHbImageInfo info;
} ZrHbImageEntry;

typedef struct ZrHbPaintBuf {
    ZrHbPaintCmd *cmds;
    uint32_t cmd_len;
    uint32_t cmd_cap;
    ZrHbColorStop *stops;
    uint32_t stop_len;
    uint32_t stop_cap;
    ZrHbDrawBuf draw_buf;
    ZrHbImageEntry *images;
    uint32_t img_len;
    uint32_t img_cap;
    uint32_t max_cmds;
    uint32_t max_stops;
    uint32_t max_images;
    int32_t status;
} ZrHbPaintBuf;

static int grow_array(void **ptr, uint32_t *cap, uint32_t need, size_t elem_sz) {
    if (need <= *cap) {
        return 1;
    }
    uint32_t next = (*cap == 0) ? 64u : *cap;
    while (next < need) {
        if (next > UINT32_MAX / 2u) {
            next = need;
            break;
        }
        next *= 2u;
    }
    if ((size_t)next > SIZE_MAX / elem_sz) {
        return 0;
    }
    void *p = realloc(*ptr, (size_t)next * elem_sz);
    if (p == NULL) {
        return 0;
    }
    *ptr = p;
    *cap = next;
    return 1;
}

static void draw_buf_push(ZrHbDrawBuf *b, ZrHbDrawOp op) {
    if (b->status != ZR_HB_OK) {
        return;
    }
    if (op.kind != ZR_HB_DRAW_CLOSE && b->len >= b->max_ops) {
        b->status = ZR_HB_ERR_LIMIT;
        return;
    }
    if (!grow_array((void **)&b->ops, &b->cap, b->len + 1u, sizeof(ZrHbDrawOp))) {
        b->status = ZR_HB_ERR_OOM;
        return;
    }
    b->ops[b->len++] = op;
}

static void cb_move_to(hb_draw_funcs_t *df, void *data, hb_draw_state_t *st, float x, float y, void *user) {
    (void)df; (void)st; (void)user;
    ZrHbDrawOp op = { ZR_HB_DRAW_MOVE, 0, x, y, 0, 0, 0, 0 };
    draw_buf_push((ZrHbDrawBuf *)data, op);
}

static void cb_line_to(hb_draw_funcs_t *df, void *data, hb_draw_state_t *st, float x, float y, void *user) {
    (void)df; (void)st; (void)user;
    ZrHbDrawOp op = { ZR_HB_DRAW_LINE, 0, x, y, 0, 0, 0, 0 };
    draw_buf_push((ZrHbDrawBuf *)data, op);
}

static void cb_quad_to(hb_draw_funcs_t *df, void *data, hb_draw_state_t *st, float cx, float cy, float x, float y, void *user) {
    (void)df; (void)st; (void)user;
    ZrHbDrawOp op = { ZR_HB_DRAW_QUAD, 0, cx, cy, x, y, 0, 0 };
    draw_buf_push((ZrHbDrawBuf *)data, op);
}

static void cb_cubic_to(hb_draw_funcs_t *df, void *data, hb_draw_state_t *st, float c1x, float c1y, float c2x, float c2y, float x, float y, void *user) {
    (void)df; (void)st; (void)user;
    ZrHbDrawOp op = { ZR_HB_DRAW_CUBIC, 0, c1x, c1y, c2x, c2y, x, y };
    draw_buf_push((ZrHbDrawBuf *)data, op);
}

static void cb_close_path(hb_draw_funcs_t *df, void *data, hb_draw_state_t *st, void *user) {
    (void)df; (void)st; (void)user;
    ZrHbDrawOp op = { ZR_HB_DRAW_CLOSE, 0, 0, 0, 0, 0, 0, 0 };
    draw_buf_push((ZrHbDrawBuf *)data, op);
}

static void paint_push_cmd(ZrHbPaintBuf *p, ZrHbPaintCmd cmd) {
    if (p->status != ZR_HB_OK) {
        return;
    }
    if (p->cmd_len >= p->max_cmds) {
        p->status = ZR_HB_ERR_LIMIT;
        return;
    }
    if (!grow_array((void **)&p->cmds, &p->cmd_cap, p->cmd_len + 1u, sizeof(ZrHbPaintCmd))) {
        p->status = ZR_HB_ERR_OOM;
        return;
    }
    p->cmds[p->cmd_len++] = cmd;
}

static int paint_append_color_line(ZrHbPaintBuf *p, hb_color_line_t *cl, uint32_t *out_start, uint32_t *out_count, uint32_t *out_extend) {
    *out_start = p->stop_len;
    *out_count = 0;
    *out_extend = (uint32_t)hb_color_line_get_extend(cl);
    unsigned int total = hb_color_line_get_color_stops(cl, 0, NULL, NULL);
    if (total == 0) {
        return 1;
    }
    if (total > p->max_stops || p->stop_len > p->max_stops - total) {
        p->status = ZR_HB_ERR_LIMIT;
        return 0;
    }
    if (!grow_array((void **)&p->stops, &p->stop_cap, p->stop_len + total, sizeof(ZrHbColorStop))) {
        p->status = ZR_HB_ERR_OOM;
        return 0;
    }
    unsigned int got = total;
    hb_color_stop_t *dst = (hb_color_stop_t *)(p->stops + p->stop_len);
    hb_color_line_get_color_stops(cl, 0, &got, dst);
    if (got > total) {
        got = total;
    }
    p->stop_len += got;
    *out_count = got;
    return 1;
}

#ifdef _WIN32
static INIT_ONCE g_funcs_once = INIT_ONCE_STATIC_INIT;
#else
static pthread_once_t g_funcs_once = PTHREAD_ONCE_INIT;
#endif
static hb_draw_funcs_t *g_draw_funcs = NULL;
static hb_paint_funcs_t *g_paint_funcs = NULL;

static void cb_push_transform(hb_paint_funcs_t *pf, void *data, float xx, float yx, float xy, float yy, float dx, float dy, void *user) {
    (void)pf; (void)user;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_PUSH_TRANSFORM, 0, 0, 0, xx, yx, xy, yy, dx, dy, 0, 0 };
    paint_push_cmd((ZrHbPaintBuf *)data, cmd);
}

static void cb_pop_transform(hb_paint_funcs_t *pf, void *data, void *user) {
    (void)pf; (void)user;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_POP_TRANSFORM, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    paint_push_cmd((ZrHbPaintBuf *)data, cmd);
}

static hb_bool_t cb_color_glyph(hb_paint_funcs_t *pf, void *data, hb_codepoint_t glyph, hb_font_t *font, void *user) {
    (void)pf; (void)data; (void)glyph; (void)font; (void)user;
    return 0;
}

static void cb_push_clip_glyph(hb_paint_funcs_t *pf, void *data, hb_codepoint_t glyph, hb_font_t *font, void *user) {
    (void)pf; (void)user;
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)data;
    if (p->status != ZR_HB_OK) {
        return;
    }
    uint32_t start = p->draw_buf.len;
    hb_font_draw_glyph(font, glyph, g_draw_funcs, &p->draw_buf);
    if (p->draw_buf.status != ZR_HB_OK) {
        p->status = p->draw_buf.status;
        return;
    }
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_PUSH_CLIP_GLYPH, start, p->draw_buf.len - start, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    paint_push_cmd(p, cmd);
}

static void cb_push_clip_rect(hb_paint_funcs_t *pf, void *data, float x0, float y0, float x1, float y1, void *user) {
    (void)pf; (void)user;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_PUSH_CLIP_RECT, 0, 0, 0, x0, y0, x1, y1, 0, 0, 0, 0 };
    paint_push_cmd((ZrHbPaintBuf *)data, cmd);
}

static void cb_pop_clip(hb_paint_funcs_t *pf, void *data, void *user) {
    (void)pf; (void)user;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_POP_CLIP, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    paint_push_cmd((ZrHbPaintBuf *)data, cmd);
}

static void cb_color(hb_paint_funcs_t *pf, void *data, hb_bool_t is_fg, hb_color_t color, void *user) {
    (void)pf; (void)user;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_COLOR, (uint32_t)(is_fg != 0), (uint32_t)color, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    paint_push_cmd((ZrHbPaintBuf *)data, cmd);
}

static hb_bool_t cb_image(hb_paint_funcs_t *pf, void *data, hb_blob_t *image, unsigned int width, unsigned int height, hb_tag_t format, float slant, hb_glyph_extents_t *extents, void *user) {
    (void)pf; (void)slant; (void)user;
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)data;
    if (p->status != ZR_HB_OK) {
        return 1;
    }
    if (extents == NULL) {
        return 0;
    }
    if (p->img_len >= p->max_images) {
        p->status = ZR_HB_ERR_LIMIT;
        return 1;
    }
    if (!grow_array((void **)&p->images, &p->img_cap, p->img_len + 1u, sizeof(ZrHbImageEntry))) {
        p->status = ZR_HB_ERR_OOM;
        return 1;
    }
    uint32_t idx = p->img_len++;
    p->images[idx].blob = hb_blob_reference(image);
    p->images[idx].info.width = width;
    p->images[idx].info.height = height;
    p->images[idx].info.format = format;
    p->images[idx].info.x_bearing = extents->x_bearing;
    p->images[idx].info.y_bearing = extents->y_bearing;
    p->images[idx].info.ext_width = extents->width;
    p->images[idx].info.ext_height = extents->height;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_IMAGE, idx, format, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    paint_push_cmd(p, cmd);
    return 1;
}

static void cb_linear_grad(hb_paint_funcs_t *pf, void *data, hb_color_line_t *cl, float x0, float y0, float x1, float y1, float x2, float y2, void *user) {
    (void)pf; (void)user;
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)data;
    uint32_t start = 0, count = 0, ext = 0;
    if (!paint_append_color_line(p, cl, &start, &count, &ext)) {
        return;
    }
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_LINEAR_GRAD, start, count, ext, x0, y0, x1, y1, x2, y2, 0, 0 };
    paint_push_cmd(p, cmd);
}

static void cb_radial_grad(hb_paint_funcs_t *pf, void *data, hb_color_line_t *cl, float x0, float y0, float r0, float x1, float y1, float r1, void *user) {
    (void)pf; (void)user;
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)data;
    uint32_t start = 0, count = 0, ext = 0;
    if (!paint_append_color_line(p, cl, &start, &count, &ext)) {
        return;
    }
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_RADIAL_GRAD, start, count, ext, x0, y0, r0, x1, y1, r1, 0, 0 };
    paint_push_cmd(p, cmd);
}

static void cb_sweep_grad(hb_paint_funcs_t *pf, void *data, hb_color_line_t *cl, float cx, float cy, float start_ang, float end_ang, void *user) {
    (void)pf; (void)user;
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)data;
    uint32_t start = 0, count = 0, ext = 0;
    if (!paint_append_color_line(p, cl, &start, &count, &ext)) {
        return;
    }
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_SWEEP_GRAD, start, count, ext, cx, cy, start_ang, end_ang, 0, 0, 0, 0 };
    paint_push_cmd(p, cmd);
}

static void cb_push_group(hb_paint_funcs_t *pf, void *data, void *user) {
    (void)pf; (void)user;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_PUSH_GROUP, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    paint_push_cmd((ZrHbPaintBuf *)data, cmd);
}

static void cb_pop_group(hb_paint_funcs_t *pf, void *data, hb_paint_composite_mode_t mode, void *user) {
    (void)pf; (void)user;
    ZrHbPaintCmd cmd = { ZR_HB_PAINT_POP_GROUP, (uint32_t)mode, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    paint_push_cmd((ZrHbPaintBuf *)data, cmd);
}

static void init_funcs(void) {
    hb_draw_funcs_t *df = hb_draw_funcs_create();
    hb_draw_funcs_set_move_to_func(df, cb_move_to, NULL, NULL);
    hb_draw_funcs_set_line_to_func(df, cb_line_to, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(df, cb_quad_to, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(df, cb_cubic_to, NULL, NULL);
    hb_draw_funcs_set_close_path_func(df, cb_close_path, NULL, NULL);
    hb_draw_funcs_make_immutable(df);
    g_draw_funcs = df;

    hb_paint_funcs_t *pf = hb_paint_funcs_create();
    hb_paint_funcs_set_push_transform_func(pf, cb_push_transform, NULL, NULL);
    hb_paint_funcs_set_pop_transform_func(pf, cb_pop_transform, NULL, NULL);
    hb_paint_funcs_set_color_glyph_func(pf, cb_color_glyph, NULL, NULL);
    hb_paint_funcs_set_push_clip_glyph_func(pf, cb_push_clip_glyph, NULL, NULL);
    hb_paint_funcs_set_push_clip_rectangle_func(pf, cb_push_clip_rect, NULL, NULL);
    hb_paint_funcs_set_pop_clip_func(pf, cb_pop_clip, NULL, NULL);
    hb_paint_funcs_set_color_func(pf, cb_color, NULL, NULL);
    hb_paint_funcs_set_image_func(pf, cb_image, NULL, NULL);
    hb_paint_funcs_set_linear_gradient_func(pf, cb_linear_grad, NULL, NULL);
    hb_paint_funcs_set_radial_gradient_func(pf, cb_radial_grad, NULL, NULL);
    hb_paint_funcs_set_sweep_gradient_func(pf, cb_sweep_grad, NULL, NULL);
    hb_paint_funcs_set_push_group_func(pf, cb_push_group, NULL, NULL);
    hb_paint_funcs_set_pop_group_func(pf, cb_pop_group, NULL, NULL);
    hb_paint_funcs_make_immutable(pf);
    g_paint_funcs = pf;
}

#ifdef _WIN32
static BOOL CALLBACK init_funcs_win(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    init_funcs();
    return TRUE;
}

static void ensure_funcs_init(void) {
    InitOnceExecuteOnce(&g_funcs_once, init_funcs_win, NULL, NULL);
}
#else
static void ensure_funcs_init(void) {
    pthread_once(&g_funcs_once, init_funcs);
}
#endif

// ------------------------------------------------------------------ Blob / Face / Font / Buffer

uint64_t zr_hb_blob_create_copy(const uint8_t *data, size_t len) {
    if (len == 0 || len > UINT32_MAX || data == NULL) {
        return 0;
    }
    hb_blob_t *b = hb_blob_create((const char *)data, (unsigned int)len, HB_MEMORY_MODE_DUPLICATE, NULL, NULL);
    return (uint64_t)(uintptr_t)b;
}

uint64_t zr_hb_blob_create_readonly(uint64_t ptr_raw, uint32_t len) {
    if (ptr_raw == 0 || len == 0) {
        return 0;
    }
    hb_blob_t *b = hb_blob_create((const char *)(uintptr_t)ptr_raw, (unsigned int)len, HB_MEMORY_MODE_READONLY, NULL, NULL);
    return (uint64_t)(uintptr_t)b;
}

void zr_hb_blob_destroy(uint64_t blob_h) {
    if (blob_h != 0) {
        hb_blob_destroy((hb_blob_t *)(uintptr_t)blob_h);
    }
}

uint32_t zr_hb_blob_get_length(uint64_t blob_h) {
    if (blob_h == 0) {
        return 0;
    }
    return hb_blob_get_length((hb_blob_t *)(uintptr_t)blob_h);
}

uint64_t zr_hb_blob_copy_data(uint64_t blob_h, uint8_t *out, size_t out_cap) {
    if (blob_h == 0) {
        return 0;
    }
    unsigned int len = 0;
    const char *p = hb_blob_get_data((hb_blob_t *)(uintptr_t)blob_h, &len);
    if (p == NULL || len == 0) {
        return 0;
    }
    if (out != NULL && out_cap > 0) {
        size_t n = (len < out_cap) ? len : out_cap;
        memcpy(out, p, n);
        return (uint64_t)n;
    }
    return (uint64_t)len;
}

uint64_t zr_hb_face_count(uint64_t blob_h) {
    if (blob_h == 0) {
        return 0;
    }
    return (uint64_t)hb_face_count((hb_blob_t *)(uintptr_t)blob_h);
}

uint64_t zr_hb_face_create(uint64_t blob_h, uint32_t index) {
    if (blob_h == 0) {
        return 0;
    }
    hb_face_t *f = hb_face_create((hb_blob_t *)(uintptr_t)blob_h, index);
    return (uint64_t)(uintptr_t)f;
}

void zr_hb_face_destroy(uint64_t face_h) {
    if (face_h != 0) {
        hb_face_destroy((hb_face_t *)(uintptr_t)face_h);
    }
}

uint32_t zr_hb_face_get_upem(uint64_t face_h) {
    if (face_h == 0) {
        return 0;
    }
    return hb_face_get_upem((const hb_face_t *)(uintptr_t)face_h);
}

uint32_t zr_hb_face_get_glyph_count(uint64_t face_h) {
    if (face_h == 0) {
        return 0;
    }
    return hb_face_get_glyph_count((const hb_face_t *)(uintptr_t)face_h);
}

uint64_t zr_hb_face_reference_table(uint64_t face_h, uint32_t tag) {
    if (face_h == 0) {
        return 0;
    }
    return (uint64_t)(uintptr_t)hb_face_reference_table((const hb_face_t *)(uintptr_t)face_h, tag);
}

uint32_t zr_hb_face_read_table(uint64_t face_h, uint32_t tag, uint8_t *out, size_t out_cap) {
    if (face_h == 0) {
        return 0;
    }
    hb_blob_t *blob = hb_face_reference_table((const hb_face_t *)(uintptr_t)face_h, tag);
    unsigned int len = 0;
    const char *data = hb_blob_get_data(blob, &len);
    uint32_t copied = 0;
    if (data != NULL && len > 0 && out != NULL && out_cap > 0) {
        size_t n = (len < out_cap) ? len : out_cap;
        memcpy(out, data, n);
        copied = (uint32_t)n;
    }
    hb_blob_destroy(blob);
    return copied;
}

uint64_t zr_hb_font_create(uint64_t face_h) {
    if (face_h == 0) {
        return 0;
    }
    return (uint64_t)(uintptr_t)hb_font_create((hb_face_t *)(uintptr_t)face_h);
}

void zr_hb_font_destroy(uint64_t font_h) {
    if (font_h != 0) {
        hb_font_destroy((hb_font_t *)(uintptr_t)font_h);
    }
}

void zr_hb_font_set_scale(uint64_t font_h, int32_t x_scale, int32_t y_scale) {
    if (font_h != 0) {
        hb_font_set_scale((hb_font_t *)(uintptr_t)font_h, x_scale, y_scale);
    }
}

void zr_hb_font_set_ptem(uint64_t font_h, float ptem) {
    if (font_h != 0) {
        hb_font_set_ptem((hb_font_t *)(uintptr_t)font_h, ptem);
    }
}

// Grows outlines by a fraction of the em, leaving advances alone.
void zr_hb_font_set_embolden(uint64_t font_h, float x_em, float y_em) {
    if (font_h != 0) {
        hb_font_set_synthetic_bold((hb_font_t *)(uintptr_t)font_h, x_em, y_em, 1);
    }
}

void zr_hb_font_set_variations(uint64_t font_h, const ZrHbVariation *vars, size_t len) {
    if (font_h == 0 || vars == NULL || len == 0) {
        return;
    }
    hb_font_set_variations((hb_font_t *)(uintptr_t)font_h, (const hb_variation_t *)vars, (unsigned int)len);
}

int32_t zr_hb_font_get_nominal_glyph(uint64_t font_h, uint32_t cp, uint32_t *out_glyph) {
    if (font_h == 0 || out_glyph == NULL) {
        return 0;
    }
    hb_codepoint_t g = 0;
    hb_bool_t ok = hb_font_get_nominal_glyph((hb_font_t *)(uintptr_t)font_h, cp, &g);
    *out_glyph = g;
    return ok ? 1 : 0;
}

int32_t zr_hb_font_get_variation_glyph(uint64_t font_h, uint32_t cp, uint32_t vs, uint32_t *out_glyph) {
    if (font_h == 0 || out_glyph == NULL) {
        return 0;
    }
    hb_codepoint_t g = 0;
    hb_bool_t ok = hb_font_get_variation_glyph((hb_font_t *)(uintptr_t)font_h, cp, vs, &g);
    *out_glyph = g;
    return ok ? 1 : 0;
}

int32_t zr_hb_font_get_glyph_h_advance(uint64_t font_h, uint32_t glyph) {
    if (font_h == 0) {
        return 0;
    }
    return hb_font_get_glyph_h_advance((hb_font_t *)(uintptr_t)font_h, glyph);
}

int32_t zr_hb_font_get_glyph_extents(uint64_t font_h, uint32_t glyph, ZrHbGlyphExtents *out_ext) {
    if (font_h == 0 || out_ext == NULL) {
        return 0;
    }
    return hb_font_get_glyph_extents((hb_font_t *)(uintptr_t)font_h, glyph, (hb_glyph_extents_t *)out_ext) ? 1 : 0;
}

int32_t zr_hb_ot_color_has_layers(uint64_t face_h) {
    return (face_h != 0 && hb_ot_color_has_layers((hb_face_t *)(uintptr_t)face_h)) ? 1 : 0;
}

int32_t zr_hb_ot_color_has_paint(uint64_t face_h) {
    return (face_h != 0 && hb_ot_color_has_paint((hb_face_t *)(uintptr_t)face_h)) ? 1 : 0;
}

int32_t zr_hb_ot_color_has_png(uint64_t face_h) {
    return (face_h != 0 && hb_ot_color_has_png((hb_face_t *)(uintptr_t)face_h)) ? 1 : 0;
}

int32_t zr_hb_ot_color_has_svg(uint64_t face_h) {
    return (face_h != 0 && hb_ot_color_has_svg((hb_face_t *)(uintptr_t)face_h)) ? 1 : 0;
}

int32_t zr_hb_ot_color_glyph_has_paint(uint64_t face_h, uint32_t glyph) {
    return (face_h != 0 && hb_ot_color_glyph_has_paint((hb_face_t *)(uintptr_t)face_h, glyph)) ? 1 : 0;
}

uint32_t zr_hb_ot_color_glyph_layer_count(uint64_t face_h, uint32_t glyph) {
    if (face_h == 0) {
        return 0;
    }
    return hb_ot_color_glyph_get_layers((hb_face_t *)(uintptr_t)face_h, glyph, 0, NULL, NULL);
}

uint64_t zr_hb_ot_color_glyph_reference_png(uint64_t font_h, uint32_t glyph) {
    if (font_h == 0) {
        return 0;
    }
    return (uint64_t)(uintptr_t)hb_ot_color_glyph_reference_png((hb_font_t *)(uintptr_t)font_h, glyph);
}

int32_t zr_hb_ot_var_has_data(uint64_t face_h) {
    return (face_h != 0 && hb_ot_var_has_data((hb_face_t *)(uintptr_t)face_h)) ? 1 : 0;
}

int32_t zr_hb_ot_var_find_axis_info(uint64_t face_h, uint32_t axis_tag, ZrHbAxisInfo *out_info) {
    if (face_h == 0 || out_info == NULL) {
        return 0;
    }
    return hb_ot_var_find_axis_info((hb_face_t *)(uintptr_t)face_h, axis_tag, (hb_ot_var_axis_info_t *)out_info) ? 1 : 0;
}

uint64_t zr_hb_buffer_create(void) {
    hb_buffer_t *b = hb_buffer_create();
    if (!hb_buffer_allocation_successful(b)) {
        hb_buffer_destroy(b);
        return 0;
    }
    return (uint64_t)(uintptr_t)b;
}

void zr_hb_buffer_destroy(uint64_t buf_h) {
    if (buf_h != 0) {
        hb_buffer_destroy((hb_buffer_t *)(uintptr_t)buf_h);
    }
}

int32_t zr_hb_shape_codepoints(
    uint64_t font_h,
    uint64_t buf_h,
    const uint32_t *cps,
    size_t cps_len,
    uint32_t item_offset,
    uint32_t item_length,
    uint32_t direction,
    uint32_t script_tag,
    uint32_t cluster_level,
    uint32_t flags,
    const ZrHbFeature *features,
    size_t features_len,
    uint32_t *out_glyph_count
) {
    if (font_h == 0 || buf_h == 0 || out_glyph_count == NULL) {
        return ZR_HB_ERR_ARG;
    }
    *out_glyph_count = 0;
    hb_buffer_t *buf = (hb_buffer_t *)(uintptr_t)buf_h;
    hb_buffer_clear_contents(buf);
    if (cps != NULL && cps_len > 0 && item_length > 0) {
        hb_buffer_add_codepoints(buf, cps, (int)cps_len, item_offset, (int)item_length);
    }
    hb_buffer_set_direction(buf, (hb_direction_t)direction);
    hb_buffer_set_script(buf, hb_script_from_iso15924_tag(script_tag));
    hb_buffer_set_cluster_level(buf, (hb_buffer_cluster_level_t)cluster_level);
    hb_buffer_set_flags(buf, (hb_buffer_flags_t)flags);
    hb_shape(
        (hb_font_t *)(uintptr_t)font_h,
        buf,
        (features_len > 0 && features != NULL) ? (const hb_feature_t *)features : NULL,
        (unsigned int)features_len
    );
    if (!hb_buffer_allocation_successful(buf)) {
        return ZR_HB_ERR_OOM;
    }
    *out_glyph_count = hb_buffer_get_length(buf);
    return ZR_HB_OK;
}

uint32_t zr_hb_buffer_copy_glyphs(
    uint64_t buf_h,
    uint32_t start,
    ZrHbShapedGlyph *out,
    size_t out_cap
) {
    if (buf_h == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    hb_buffer_t *buf = (hb_buffer_t *)(uintptr_t)buf_h;
    unsigned int len = 0;
    hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buf, &len);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, NULL);
    if (start >= len || infos == NULL || pos == NULL) {
        return 0;
    }
    uint32_t avail = len - start;
    uint32_t n = (avail < out_cap) ? avail : (uint32_t)out_cap;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t k = start + i;
        out[i].id = infos[k].codepoint;
        out[i].cluster = infos[k].cluster;
        out[i].x_advance = pos[k].x_advance;
        out[i].y_advance = pos[k].y_advance;
        out[i].x_offset = pos[k].x_offset;
        out[i].y_offset = pos[k].y_offset;
        out[i].flags = hb_glyph_info_get_glyph_flags(&infos[k]);
        out[i].pad = 0;
    }
    return n;
}

static int zr_face_has_nonempty_table(hb_face_t *face, hb_tag_t tag) {
    hb_blob_t *b = hb_face_reference_table(face, tag);
    unsigned int len = hb_blob_get_length(b);
    hb_blob_destroy(b);
    return len != 0;
}

static uint16_t zr_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t zr_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

// Returns 1 if the OpenType Coverage table at `cov_off` intersects `ascii_set`, 0 if disjoint, -1 on parse error.
// When `add_to` is non-NULL, adds all glyphs in `coverage ∩ ascii_set` to `add_to`.
static int zr_cov_intersect_ascii(
    const uint8_t *data,
    unsigned int len,
    uint32_t cov_off,
    const hb_set_t *ascii_set,
    hb_set_t *add_to
) {
    if (cov_off + 4 > len) {
        return -1;
    }
    uint16_t fmt = zr_be16(data + cov_off);
    uint16_t cnt = zr_be16(data + cov_off + 2);
    int hit = 0;
    if (fmt == 1) {
        if (cov_off + 4 + 2u * cnt > len) {
            return -1;
        }
        for (uint16_t i = 0; i < cnt; ++i) {
            uint16_t g = zr_be16(data + cov_off + 4 + 2u * i);
            if (hb_set_has(ascii_set, g)) {
                hit = 1;
                if (add_to != NULL) {
                    hb_set_add(add_to, g);
                } else {
                    return 1;
                }
            }
        }
        return hit;
    } else if (fmt == 2) {
        if (cov_off + 4 + 6u * cnt > len) {
            return -1;
        }
        for (uint16_t i = 0; i < cnt; ++i) {
            uint16_t s = zr_be16(data + cov_off + 4 + 6u * i);
            uint16_t e = zr_be16(data + cov_off + 4 + 6u * i + 2);
            if (e < s) {
                return -1;
            }
            hb_codepoint_t g = (s > 0) ? (hb_codepoint_t)(s - 1u) : HB_SET_VALUE_INVALID;
            while (hb_set_next(ascii_set, &g) && g <= e) {
                hit = 1;
                if (add_to != NULL) {
                    hb_set_add(add_to, g);
                } else {
                    return 1;
                }
            }
        }
        return hit;
    }
    return -1;
}

// Inspects a single GSUB lookup against `ascii_set` (printable ASCII nominal glyphs).
// Adds to `unsafe_glyphs` every glyph in `ascii_set` that can trigger a substitution when
// the entire string consists solely of glyphs in `ascii_set`. Falls back conservatively to
// `hb_ot_layout_lookup_collect_glyphs` for lookup types/formats not directly analyzed.
static void zr_gsub_collect_ascii_unsafe(
    hb_face_t *face,
    const uint8_t *data,
    unsigned int len,
    unsigned int lookup_index,
    const hb_set_t *ascii_set,
    hb_set_t *unsafe_glyphs
) {
    if (data == NULL || len < 10) {
        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
        return;
    }
    uint32_t list_off = zr_be16(data + 8);
    if (list_off + 2 > len) {
        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
        return;
    }
    uint16_t lcnt = zr_be16(data + list_off);
    if (lookup_index >= lcnt || list_off + 2 + 2u * (lookup_index + 1u) > len) {
        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
        return;
    }
    uint32_t loff = list_off + zr_be16(data + list_off + 2 + 2u * lookup_index);
    if (loff + 6 > len) {
        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
        return;
    }
    uint16_t ltype = zr_be16(data + loff);
    uint16_t sub_count = zr_be16(data + loff + 4);
    if (loff + 6 + 2u * sub_count > len) {
        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
        return;
    }
    for (uint16_t s = 0; s < sub_count; ++s) {
        uint32_t sb = loff + zr_be16(data + loff + 6 + 2u * s);
        uint16_t eff = ltype;
        if (eff == 7) {
            if (sb + 8 > len || zr_be16(data + sb) != 1) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            eff = zr_be16(data + sb + 2);
            uint32_t ext_off = zr_be32(data + sb + 4);
            if (ext_off > len - sb) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            sb += ext_off;
        }
        if (eff == 4) {
            // LigatureSubst Format 1: only mark first_glyph unsafe if ALL components are in ascii_set.
            if (sb + 6 > len || zr_be16(data + sb) != 1) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            uint32_t cov_off = sb + zr_be16(data + sb + 2);
            uint16_t ls_cnt = zr_be16(data + sb + 4);
            if (cov_off + 4 > len || sb + 6 + 2u * ls_cnt > len) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            uint16_t cfmt = zr_be16(data + cov_off);
            uint16_t ccnt = zr_be16(data + cov_off + 2);
            if (cfmt != 1 && cfmt != 2) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            if ((cfmt == 1 && cov_off + 4 + 2u * ccnt > len) || (cfmt == 2 && cov_off + 4 + 6u * ccnt > len)) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            // Iterate glyphs in ascii_set that appear in Coverage via binary/linear lookup.
            for (uint16_t ci = 0; ci < ccnt; ++ci) {
                uint32_t g_start = 0, g_end = 0, idx_base = 0;
                if (cfmt == 1) {
                    g_start = zr_be16(data + cov_off + 4 + 2u * ci);
                    g_end = g_start;
                    idx_base = ci;
                } else {
                    g_start = zr_be16(data + cov_off + 4 + 6u * ci);
                    g_end = zr_be16(data + cov_off + 4 + 6u * ci + 2);
                    idx_base = zr_be16(data + cov_off + 4 + 6u * ci + 4);
                }
                hb_codepoint_t fg = (g_start > 0) ? (hb_codepoint_t)(g_start - 1u) : HB_SET_VALUE_INVALID;
                while (hb_set_next(ascii_set, &fg) && fg <= g_end) {
                    uint32_t cov_idx = idx_base + (fg - g_start);
                    if (cov_idx >= ls_cnt) {
                        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                        return;
                    }
                    uint32_t lsb = sb + zr_be16(data + sb + 6 + 2u * cov_idx);
                    if (lsb + 2 > len) {
                        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                        return;
                    }
                    uint16_t lig_cnt = zr_be16(data + lsb);
                    if (lsb + 2 + 2u * lig_cnt > len) {
                        hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                        return;
                    }
                    for (uint16_t li = 0; li < lig_cnt; ++li) {
                        uint32_t lgb = lsb + zr_be16(data + lsb + 2 + 2u * li);
                        if (lgb + 4 > len) {
                            hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                            return;
                        }
                        uint16_t comp_cnt = zr_be16(data + lgb + 2);
                        if (comp_cnt < 2) {
                            hb_set_add(unsafe_glyphs, fg);
                            break;
                        }
                        if (lgb + 4 + 2u * (comp_cnt - 1u) > len) {
                            hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                            return;
                        }
                        int all_ascii = 1;
                        for (uint16_t c = 0; c < comp_cnt - 1u; ++c) {
                            uint16_t cg = zr_be16(data + lgb + 4 + 2u * c);
                            if (!hb_set_has(ascii_set, cg)) {
                                all_ascii = 0;
                                break;
                            }
                        }
                        if (all_ascii) {
                            hb_set_add(unsafe_glyphs, fg);
                            break;
                        }
                    }
                }
            }
        } else if (eff == 6 && sb + 4 <= len && zr_be16(data + sb) == 3) {
            // ChainingContextSubst Format 3: can only fire if every backtrack/input/lookahead coverage hits ascii_set.
            uint32_t p = sb + 2;
            uint16_t bc = zr_be16(data + p); p += 2;
            if (p + 2u * bc + 2 > len) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            int possible = 1;
            for (uint16_t k = 0; k < bc; ++k) {
                int r = zr_cov_intersect_ascii(data, len, sb + zr_be16(data + p + 2u * k), ascii_set, NULL);
                if (r < 0) { hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL); return; }
                if (r == 0) { possible = 0; }
            }
            p += 2u * bc;
            uint16_t ic = zr_be16(data + p); p += 2;
            if (ic == 0 || p + 2u * ic + 2 > len) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            uint32_t in0_off = sb + zr_be16(data + p);
            for (uint16_t k = 0; k < ic; ++k) {
                int r = zr_cov_intersect_ascii(data, len, sb + zr_be16(data + p + 2u * k), ascii_set, NULL);
                if (r < 0) { hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL); return; }
                if (r == 0) { possible = 0; }
            }
            p += 2u * ic;
            uint16_t lc = zr_be16(data + p); p += 2;
            if (p + 2u * lc > len) {
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                return;
            }
            for (uint16_t k = 0; k < lc; ++k) {
                int r = zr_cov_intersect_ascii(data, len, sb + zr_be16(data + p + 2u * k), ascii_set, NULL);
                if (r < 0) { hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL); return; }
                if (r == 0) { possible = 0; }
            }
            if (possible) {
                int r = zr_cov_intersect_ascii(data, len, in0_off, ascii_set, unsafe_glyphs);
                if (r < 0) {
                    hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
                    return;
                }
            }
        } else {
            hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GSUB, lookup_index, NULL, unsafe_glyphs, NULL, NULL);
            return;
        }
    }
}

// Returns the effective GPOS lookup type (resolving Type 9 ExtensionPos), or 0 on parse error.
static uint16_t zr_gpos_lookup_type(const uint8_t *data, unsigned int len, unsigned int lookup_index) {
    if (data == NULL || len < 10) {
        return 0;
    }
    uint32_t list_off = zr_be16(data + 8);
    if (list_off + 2 > len) {
        return 0;
    }
    uint16_t count = zr_be16(data + list_off);
    if (lookup_index >= count || list_off + 2 + 2u * (lookup_index + 1u) > len) {
        return 0;
    }
    uint32_t loff = list_off + zr_be16(data + list_off + 2 + 2u * lookup_index);
    if (loff + 6 > len) {
        return 0;
    }
    uint16_t ltype = zr_be16(data + loff);
    if (ltype != 9) {
        return ltype;
    }
    uint16_t sub_count = zr_be16(data + loff + 4);
    if (sub_count == 0 || loff + 8 > len) {
        return 0;
    }
    uint16_t ext_type = 0;
    for (uint16_t i = 0; i < sub_count; ++i) {
        if (loff + 6 + 2u * (i + 1u) > len) {
            return 0;
        }
        uint32_t soff = loff + zr_be16(data + loff + 6 + 2u * i);
        if (soff + 4 > len) {
            return 0;
        }
        uint16_t fmt = zr_be16(data + soff);
        if (fmt != 1) {
            return 0;
        }
        uint16_t et = zr_be16(data + soff + 2);
        if (i == 0) {
            ext_type = et;
        } else if (ext_type != et) {
            return 0;
        }
    }
    return ext_type;
}

static int zr_is_default_ltr_feature(hb_tag_t tag) {
    switch (tag) {
        case HB_TAG('a','b','v','m'):
        case HB_TAG('b','l','w','m'):
        case HB_TAG('c','a','l','t'):
        case HB_TAG('c','c','m','p'):
        case HB_TAG('c','l','i','g'):
        case HB_TAG('c','u','r','s'):
        case HB_TAG('d','i','s','t'):
        case HB_TAG('k','e','r','n'):
        case HB_TAG('l','i','g','a'):
        case HB_TAG('l','o','c','l'):
        case HB_TAG('l','t','r','a'):
        case HB_TAG('l','t','r','m'):
        case HB_TAG('m','a','r','k'):
        case HB_TAG('m','k','m','k'):
        case HB_TAG('r','a','n','d'):
        case HB_TAG('r','c','l','t'):
        case HB_TAG('r','l','i','g'):
        case HB_TAG('r','v','r','n'):
            return 1;
        default:
            return 0;
    }
}

static void zr_collect_feature_lookups(
    hb_face_t *face,
    hb_tag_t table_tag,
    unsigned int feature_idx,
    unsigned int var_idx,
    hb_set_t *out_lookups
) {
    unsigned int total = hb_ot_layout_feature_with_variations_get_lookups(
        face, table_tag, feature_idx, var_idx, 0, NULL, NULL
    );
    unsigned int offset = 0;
    while (offset < total) {
        unsigned int buf[64];
        unsigned int cnt = 64;
        hb_ot_layout_feature_with_variations_get_lookups(
            face, table_tag, feature_idx, var_idx, offset, &cnt, buf
        );
        if (cnt == 0) {
            break;
        }
        for (unsigned int i = 0; i < cnt; ++i) {
            hb_set_add(out_lookups, buf[i]);
        }
        offset += cnt;
    }
}

static void zr_collect_active_lookups(
    hb_face_t *face,
    hb_tag_t table_tag,
    const hb_tag_t *sc_tags,
    unsigned int sc_cnt,
    const hb_tag_t *lang_tags,
    unsigned int lang_cnt,
    const int *coords,
    unsigned int num_coords,
    hb_set_t *out_lookups
) {
    unsigned int script_idx = 0;
    hb_tag_t chosen_script = HB_TAG_NONE;
    if (!hb_ot_layout_table_select_script(face, table_tag, sc_cnt, sc_tags, &script_idx, &chosen_script)) {
        return;
    }
    unsigned int lang_idx = HB_OT_LAYOUT_DEFAULT_LANGUAGE_INDEX;
    if (lang_cnt > 0) {
        unsigned int found_lang = HB_OT_LAYOUT_DEFAULT_LANGUAGE_INDEX;
        if (hb_ot_layout_script_select_language(face, table_tag, script_idx, lang_cnt, lang_tags, &found_lang)) {
            lang_idx = found_lang;
        }
    }
    unsigned int var_idx = HB_OT_LAYOUT_NO_VARIATIONS_INDEX;
    if (num_coords > 0 && coords != NULL) {
        unsigned int found_var = HB_OT_LAYOUT_NO_VARIATIONS_INDEX;
        if (hb_ot_layout_table_find_feature_variations(face, table_tag, coords, num_coords, &found_var)) {
            var_idx = found_var;
        }
    }
    unsigned int req_feat = HB_OT_LAYOUT_NO_FEATURE_INDEX;
    if (hb_ot_layout_language_get_required_feature_index(face, table_tag, script_idx, lang_idx, &req_feat)
        && req_feat != HB_OT_LAYOUT_NO_FEATURE_INDEX) {
        zr_collect_feature_lookups(face, table_tag, req_feat, var_idx, out_lookups);
    }
    unsigned int total_feats = hb_ot_layout_language_get_feature_indexes(face, table_tag, script_idx, lang_idx, 0, NULL, NULL);
    unsigned int offset = 0;
    while (offset < total_feats) {
        unsigned int fidxs[64];
        hb_tag_t ftags[64];
        unsigned int cnt1 = 64;
        unsigned int cnt2 = 64;
        hb_ot_layout_language_get_feature_indexes(face, table_tag, script_idx, lang_idx, offset, &cnt1, fidxs);
        hb_ot_layout_language_get_feature_tags(face, table_tag, script_idx, lang_idx, offset, &cnt2, ftags);
        unsigned int cnt = (cnt1 < cnt2) ? cnt1 : cnt2;
        if (cnt == 0) {
            break;
        }
        for (unsigned int i = 0; i < cnt; ++i) {
            if (zr_is_default_ltr_feature(ftags[i])) {
                zr_collect_feature_lookups(face, table_tag, fidxs[i], var_idx, out_lookups);
            }
        }
        offset += cnt;
    }
}

// Classifies printable ASCII 0x20..=0x7E for a fixed (hb_font, script) with default LTR features.
// out_flags[cp - 0x20]:
//   0 = reject (missing glyph, GSUB input, complex GPOS input, GDEF mark, or AAT morx/mort/kerx)
//   1 = safe, no pair kerning on this glyph as first glyph
//   2 = safe, may have pair kerning (GPOS PairPos or legacy kern table)
int32_t zr_hb_ascii_classify(
    uint64_t font_h,
    uint32_t script_tag,
    uint8_t *out_flags,
    size_t out_cap
) {
    if (font_h == 0 || out_flags == NULL || out_cap < 95) {
        return 0;
    }
    memset(out_flags, 0, 95);
    hb_font_t *font = (hb_font_t *)(uintptr_t)font_h;
    hb_face_t *face = hb_font_get_face(font);
    if (face == NULL) {
        return 0;
    }
    // Reject AAT shaping/kerning state machines (morx/mort/kerx); OpenType + trak is handled.
    if (zr_face_has_nonempty_table(face, HB_TAG('m','o','r','x'))
        || zr_face_has_nonempty_table(face, HB_TAG('m','o','r','t'))
        || zr_face_has_nonempty_table(face, HB_TAG('k','e','r','x'))) {
        return 0;
    }
    int has_legacy_kern = zr_face_has_nonempty_table(face, HB_TAG('k','e','r','n'));

    hb_script_t sc = hb_script_from_iso15924_tag(script_tag);
    hb_language_t lang = hb_language_get_default();
    unsigned int sc_cnt = 4;
    hb_tag_t sc_tags[5];
    unsigned int lang_cnt = 4;
    hb_tag_t lang_tags[4];
    hb_ot_tags_from_script_and_language(sc, lang, &sc_cnt, sc_tags, &lang_cnt, lang_tags);
    sc_tags[sc_cnt++] = HB_OT_TAG_DEFAULT_SCRIPT;

    unsigned int num_coords = 0;
    const int *coords = hb_font_get_var_coords_normalized(font, &num_coords);

    hb_set_t *ascii_glyphs = hb_set_create();
    hb_set_t *unsafe_glyphs = hb_set_create();
    hb_set_t *kern_glyphs = hb_set_create();
    hb_set_t *gsub_lookups = hb_set_create();
    hb_set_t *gpos_lookups = hb_set_create();
    if (!hb_set_allocation_successful(ascii_glyphs)
        || !hb_set_allocation_successful(unsafe_glyphs)
        || !hb_set_allocation_successful(kern_glyphs)
        || !hb_set_allocation_successful(gsub_lookups)
        || !hb_set_allocation_successful(gpos_lookups)) {
        hb_set_destroy(ascii_glyphs);
        hb_set_destroy(unsafe_glyphs);
        hb_set_destroy(kern_glyphs);
        hb_set_destroy(gsub_lookups);
        hb_set_destroy(gpos_lookups);
        return 0;
    }

    hb_codepoint_t ascii_gids[95];
    uint8_t ascii_has[95];
    for (uint32_t cp = 0x20u; cp <= 0x7Eu; ++cp) {
        hb_codepoint_t gid = 0;
        if (hb_font_get_nominal_glyph(font, cp, &gid)) {
            ascii_gids[cp - 0x20u] = gid;
            ascii_has[cp - 0x20u] = 1u;
            hb_set_add(ascii_glyphs, gid);
        } else {
            ascii_gids[cp - 0x20u] = 0;
            ascii_has[cp - 0x20u] = 0u;
        }
    }

    zr_collect_active_lookups(face, HB_OT_TAG_GSUB, sc_tags, sc_cnt, lang_tags, lang_cnt, coords, num_coords, gsub_lookups);
    hb_codepoint_t lidx = HB_SET_VALUE_INVALID;
    if (!hb_set_is_empty(gsub_lookups)) {
        hb_blob_t *gsub_blob = hb_face_reference_table(face, HB_OT_TAG_GSUB);
        unsigned int gsub_len = 0;
        const uint8_t *gsub_data = (const uint8_t *)hb_blob_get_data(gsub_blob, &gsub_len);
        while (hb_set_next(gsub_lookups, &lidx)) {
            zr_gsub_collect_ascii_unsafe(face, gsub_data, gsub_len, lidx, ascii_glyphs, unsafe_glyphs);
        }
        hb_blob_destroy(gsub_blob);
    }

    zr_collect_active_lookups(face, HB_OT_TAG_GPOS, sc_tags, sc_cnt, lang_tags, lang_cnt, coords, num_coords, gpos_lookups);
    int gpos_ok = 1;
    if (!hb_set_is_empty(gpos_lookups)) {
        hb_blob_t *gpos_blob = hb_face_reference_table(face, HB_OT_TAG_GPOS);
        unsigned int gpos_len = 0;
        const uint8_t *gpos_data = (const uint8_t *)hb_blob_get_data(gpos_blob, &gpos_len);
        lidx = HB_SET_VALUE_INVALID;
        while (hb_set_next(gpos_lookups, &lidx)) {
            uint16_t lt = zr_gpos_lookup_type(gpos_data, gpos_len, lidx);
            if (lt == 1) {
                // SinglePos: context-free, captured by single-glyph shaping.
            } else if (lt == 2) {
                // PairPos: collect input glyphs into kern_glyphs.
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GPOS, lidx, NULL, kern_glyphs, NULL, NULL);
            } else if (lt == 0) {
                gpos_ok = 0;
                break;
            } else {
                // Cursive, Mark, ContextPos, ChainingContextPos: reject touched glyphs.
                hb_ot_layout_lookup_collect_glyphs(face, HB_OT_TAG_GPOS, lidx, NULL, unsafe_glyphs, NULL, NULL);
            }
        }
        hb_blob_destroy(gpos_blob);
    }

    int32_t any_safe = 0;
    if (gpos_ok) {
        for (uint32_t i = 0; i < 95u; ++i) {
            if (!ascii_has[i]) {
                continue;
            }
            hb_codepoint_t gid = ascii_gids[i];
            if (hb_set_has(unsafe_glyphs, gid)) {
                continue;
            }
            hb_ot_layout_glyph_class_t gc = hb_ot_layout_get_glyph_class(face, gid);
            if (gc == HB_OT_LAYOUT_GLYPH_CLASS_MARK || gc == HB_OT_LAYOUT_GLYPH_CLASS_COMPONENT) {
                continue;
            }
            out_flags[i] = (has_legacy_kern || hb_set_has(kern_glyphs, gid)) ? 2u : 1u;
            any_safe = 1;
        }
    }

    hb_set_destroy(ascii_glyphs);
    hb_set_destroy(unsafe_glyphs);
    hb_set_destroy(kern_glyphs);
    hb_set_destroy(gsub_lookups);
    hb_set_destroy(gpos_lookups);
    return any_safe;
}

uint32_t zr_hb_script_from_iso15924_tag(uint32_t tag) {
    return (uint32_t)hb_script_from_iso15924_tag(tag);
}

size_t zr_hb_version_string(uint8_t *out, size_t out_cap) {
    const char *v = hb_version_string();
    if (v == NULL) {
        return 0;
    }
    size_t n = strlen(v);
    if (out != NULL && out_cap > 0) {
        size_t c = (n < out_cap) ? n : out_cap;
        memcpy(out, v, c);
        return c;
    }
    return n;
}

// ------------------------------------------------------------------ Flat Draw Collector

uint64_t zr_hb_draw_buf_create(void) {
    ZrHbDrawBuf *b = (ZrHbDrawBuf *)calloc(1, sizeof(ZrHbDrawBuf));
    return (uint64_t)(uintptr_t)b;
}

void zr_hb_draw_buf_destroy(uint64_t h) {
    if (h == 0) {
        return;
    }
    ZrHbDrawBuf *b = (ZrHbDrawBuf *)(uintptr_t)h;
    free(b->ops);
    free(b);
}

void zr_hb_draw_buf_clear(uint64_t h) {
    if (h == 0) {
        return;
    }
    ZrHbDrawBuf *b = (ZrHbDrawBuf *)(uintptr_t)h;
    b->len = 0;
    b->status = ZR_HB_OK;
}

int32_t zr_hb_font_draw_glyph_collect(
    uint64_t font_h,
    uint32_t glyph,
    uint64_t draw_buf_h,
    uint32_t max_ops,
    uint32_t *out_count,
    int32_t *out_drew_ok
) {
    if (font_h == 0 || draw_buf_h == 0 || out_count == NULL || out_drew_ok == NULL) {
        return ZR_HB_ERR_ARG;
    }
    ensure_funcs_init();
    ZrHbDrawBuf *b = (ZrHbDrawBuf *)(uintptr_t)draw_buf_h;
    b->len = 0;
    b->status = ZR_HB_OK;
    b->max_ops = (max_ops == 0) ? (1u << 20) : max_ops;
#if HB_VERSION_ATLEAST(11, 2, 0)
    hb_bool_t ok = hb_font_draw_glyph_or_fail((hb_font_t *)(uintptr_t)font_h, glyph, g_draw_funcs, b);
#else
    hb_font_draw_glyph((hb_font_t *)(uintptr_t)font_h, glyph, g_draw_funcs, b);
    hb_bool_t ok = b->len != 0;
#endif
    *out_count = b->len;
    *out_drew_ok = ok ? 1 : 0;
    return b->status;
}

uint32_t zr_hb_draw_buf_count(uint64_t h) {
    if (h == 0) {
        return 0;
    }
    return ((const ZrHbDrawBuf *)(uintptr_t)h)->len;
}

uint32_t zr_hb_draw_buf_copy_ops(uint64_t h, uint32_t start, ZrHbDrawOp *out, size_t out_cap) {
    if (h == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    const ZrHbDrawBuf *b = (const ZrHbDrawBuf *)(uintptr_t)h;
    if (start >= b->len) {
        return 0;
    }
    uint32_t avail = b->len - start;
    uint32_t n = (avail < out_cap) ? avail : (uint32_t)out_cap;
    memcpy(out, b->ops + start, (size_t)n * sizeof(ZrHbDrawOp));
    return n;
}

// ------------------------------------------------------------------ Flat Paint Collector

static void paint_release_images(ZrHbPaintBuf *p) {
    for (uint32_t i = 0; i < p->img_len; ++i) {
        if (p->images[i].blob != NULL) {
            hb_blob_destroy(p->images[i].blob);
            p->images[i].blob = NULL;
        }
    }
    p->img_len = 0;
}

uint64_t zr_hb_paint_buf_create(void) {
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)calloc(1, sizeof(ZrHbPaintBuf));
    return (uint64_t)(uintptr_t)p;
}

void zr_hb_paint_buf_destroy(uint64_t h) {
    if (h == 0) {
        return;
    }
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)(uintptr_t)h;
    paint_release_images(p);
    free(p->images);
    free(p->draw_buf.ops);
    free(p->stops);
    free(p->cmds);
    free(p);
}

void zr_hb_paint_buf_clear(uint64_t h) {
    if (h == 0) {
        return;
    }
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)(uintptr_t)h;
    paint_release_images(p);
    p->cmd_len = 0;
    p->stop_len = 0;
    p->draw_buf.len = 0;
    p->draw_buf.status = ZR_HB_OK;
    p->status = ZR_HB_OK;
}

int32_t zr_hb_font_paint_glyph_collect(
    uint64_t font_h,
    uint32_t glyph,
    uint64_t paint_buf_h,
    uint32_t palette_index,
    uint32_t foreground,
    uint32_t max_segments,
    uint32_t max_cmds,
    uint32_t max_stops,
    int32_t *out_painted
) {
    if (font_h == 0 || paint_buf_h == 0 || out_painted == NULL) {
        return ZR_HB_ERR_ARG;
    }
    ensure_funcs_init();
    ZrHbPaintBuf *p = (ZrHbPaintBuf *)(uintptr_t)paint_buf_h;
    zr_hb_paint_buf_clear(paint_buf_h);
    p->draw_buf.max_ops = (max_segments == 0) ? (1u << 20) : max_segments;
    p->max_cmds = (max_cmds == 0) ? (1u << 16) : max_cmds;
    p->max_stops = (max_stops == 0) ? (1u << 16) : max_stops;
    p->max_images = 4096u;
    hb_font_t *font = (hb_font_t *)(uintptr_t)font_h;
#if HB_VERSION_ATLEAST(11, 2, 0)
    hb_bool_t ok = hb_font_paint_glyph_or_fail(font, glyph, g_paint_funcs, p, palette_index, foreground);
#else
    hb_font_paint_glyph(font, glyph, g_paint_funcs, p, palette_index, foreground);
    hb_bool_t ok = p->cmd_len != 0;
#endif
    *out_painted = ok ? 1 : 0;
    return p->status;
}

uint32_t zr_hb_paint_buf_cmd_count(uint64_t h) {
    return (h == 0) ? 0 : ((const ZrHbPaintBuf *)(uintptr_t)h)->cmd_len;
}

uint32_t zr_hb_paint_buf_copy_cmds(uint64_t h, uint32_t start, ZrHbPaintCmd *out, size_t out_cap) {
    if (h == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    const ZrHbPaintBuf *p = (const ZrHbPaintBuf *)(uintptr_t)h;
    if (start >= p->cmd_len) {
        return 0;
    }
    uint32_t avail = p->cmd_len - start;
    uint32_t n = (avail < out_cap) ? avail : (uint32_t)out_cap;
    memcpy(out, p->cmds + start, (size_t)n * sizeof(ZrHbPaintCmd));
    return n;
}

uint32_t zr_hb_paint_buf_stop_count(uint64_t h) {
    return (h == 0) ? 0 : ((const ZrHbPaintBuf *)(uintptr_t)h)->stop_len;
}

uint32_t zr_hb_paint_buf_copy_stops(uint64_t h, uint32_t start, ZrHbColorStop *out, size_t out_cap) {
    if (h == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    const ZrHbPaintBuf *p = (const ZrHbPaintBuf *)(uintptr_t)h;
    if (start >= p->stop_len) {
        return 0;
    }
    uint32_t avail = p->stop_len - start;
    uint32_t n = (avail < out_cap) ? avail : (uint32_t)out_cap;
    memcpy(out, p->stops + start, (size_t)n * sizeof(ZrHbColorStop));
    return n;
}

uint32_t zr_hb_paint_buf_draw_count(uint64_t h) {
    return (h == 0) ? 0 : ((const ZrHbPaintBuf *)(uintptr_t)h)->draw_buf.len;
}

uint32_t zr_hb_paint_buf_copy_draws(uint64_t h, uint32_t start, ZrHbDrawOp *out, size_t out_cap) {
    if (h == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    const ZrHbPaintBuf *p = (const ZrHbPaintBuf *)(uintptr_t)h;
    if (start >= p->draw_buf.len) {
        return 0;
    }
    uint32_t avail = p->draw_buf.len - start;
    uint32_t n = (avail < out_cap) ? avail : (uint32_t)out_cap;
    memcpy(out, p->draw_buf.ops + start, (size_t)n * sizeof(ZrHbDrawOp));
    return n;
}

uint32_t zr_hb_paint_buf_image_count(uint64_t h) {
    return (h == 0) ? 0 : ((const ZrHbPaintBuf *)(uintptr_t)h)->img_len;
}

int32_t zr_hb_paint_buf_get_image_info(uint64_t h, uint32_t idx, ZrHbImageInfo *out_info) {
    if (h == 0 || out_info == NULL) {
        return 0;
    }
    const ZrHbPaintBuf *p = (const ZrHbPaintBuf *)(uintptr_t)h;
    if (idx >= p->img_len) {
        return 0;
    }
    *out_info = p->images[idx].info;
    return 1;
}

uint32_t zr_hb_paint_buf_image_byte_len(uint64_t h, uint32_t idx) {
    if (h == 0) {
        return 0;
    }
    const ZrHbPaintBuf *p = (const ZrHbPaintBuf *)(uintptr_t)h;
    if (idx >= p->img_len || p->images[idx].blob == NULL) {
        return 0;
    }
    return hb_blob_get_length(p->images[idx].blob);
}

uint32_t zr_hb_paint_buf_copy_image_bytes(uint64_t h, uint32_t idx, uint8_t *out, size_t out_cap) {
    if (h == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    const ZrHbPaintBuf *p = (const ZrHbPaintBuf *)(uintptr_t)h;
    if (idx >= p->img_len || p->images[idx].blob == NULL) {
        return 0;
    }
    unsigned int len = 0;
    const char *data = hb_blob_get_data(p->images[idx].blob, &len);
    if (data == NULL || len == 0) {
        return 0;
    }
    size_t n = (len < out_cap) ? len : out_cap;
    memcpy(out, data, n);
    return (uint32_t)n;
}
#endif
