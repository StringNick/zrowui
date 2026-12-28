// Text v32 (`textBoxTrim` / `textBoxEdge`) and per-line box metrics helpers, included by coretext.m only.
#pragma once
#import <CoreText/CoreText.h>
#include <math.h>
#include "coretext.h"

typedef struct {
    CGFloat a0, d0, l0, cap0, xh0;
    uint32_t padding;
    float top0, bottom0, first_over, last_under;
} zr_ct_box_metrics;

static zr_ct_box_metrics font_box_metrics(CTFontRef f, uint32_t flags) {
    zr_ct_box_metrics m = {
        .a0 = CTFontGetAscent(f),
        .d0 = CTFontGetDescent(f),
        .l0 = CTFontGetLeading(f),
        .cap0 = CTFontGetCapHeight(f),
        .xh0 = CTFontGetXHeight(f),
        .padding = (flags >> ZR_CT_PARA_FONT_PADDING_SHIFT) & 3u,
    };
    if (m.padding == 2) {
        CGRect bounds = CTFontGetBoundingBox(f);
        m.top0 = ceilf(CGRectGetMaxY(bounds));
        m.bottom0 = ceilf(-CGRectGetMinY(bounds));
    }
    return m;
}

static void padding_run(zr_ct_box_metrics *m, size_t index, CGRect bounds, CGFloat up) {
    if (m->padding != 2) return;
    if (!index) m->first_over = fmaxf(m->first_over, ceilf(CGRectGetMaxY(bounds) + up));
    m->last_under = fmaxf(m->last_under, ceilf(-CGRectGetMinY(bounds) - up));
}

// The box of one line in device pixels (matching standard typographic half-leading line-box geometry). The primary face
// (`a0` ascent, `d0` descent, `lead0` leading: `CTFontGetAscent`, `CTFontGetDescent`, `CTFontGetLeading`) gives the line's base. The line's
// Ascent and Descent are the primary face's raised by the largest ascent and descent of its runs (`lineA`, `lineD`: CTLineGetTypographicBounds,
// fallback faces included), so a line of fallback glyphs is no shorter than the face it stands on. The base height is the pitch `fixed` when it
// is positive, else the primary face's own box with its leading, a0 + d0 + max(lead0, 0). Height = max(base, Ascent + Descent), and the baseline
// is (Height - Ascent - Descent) / 2 + Ascent from the top: the box sits in the line with equal space above and below. A fixed line has no
// leading in it; a natural line with leading has half of it above its box. The first line starts at 0; a line without glyphs passes the
// primary face's metrics as its own (empty-line fallback).
static void line_box(CGFloat a0, CGFloat d0, CGFloat lead0, CGFloat lineA, CGFloat lineD, float fixed, float *a, float *h) {
    float asc = fmaxf((float)a0, (float)lineA), desc = fmaxf((float)d0, (float)lineD);
    float base = fixed > 0 ? fixed : (float)a0 + (float)d0 + fmaxf((float)lead0, 0);
    *h = fmaxf(base, asc + desc);
    *a = (*h - asc - desc) / 2 + asc;
}

// Android Paint.FontMetricsInt rounds signed metrics in device pixels before
// computing pitch. Keep the first ascent and the last visible descent.
static void paragraph_line_box(zr_ct_box_metrics *m, size_t index, CGFloat asc, CGFloat desc, float fixed, float *a, float *h) {
    if (!m->padding) return line_box(m->a0, m->d0, m->l0, asc, desc, fixed, a, h);
    float a0 = -floorf(-m->a0 + 0.5f), d0 = floorf(m->d0 + 0.5f);
    float over = -floorf(-fmaxf(m->a0, asc) + 0.5f), under = floorf(fmaxf(m->d0, desc) + 0.5f);
    line_box(a0, d0, floorf(m->l0 + 0.5f), over, under, fixed, a, h);
    if (!index) m->first_over = fmaxf(m->top0, over);
    m->last_under = fmaxf(m->bottom0, under);
}

static void trim_lines(zr_ct_line *lines, size_t n, uint32_t flags, zr_ct_box_metrics m, float *height) {
    uint32_t trim = (flags >> ZR_CT_PARA_BOX_TRIM_SHIFT) & 3u;
    if ((!trim && !m.padding) || n == 0) return;
    uint32_t edge = (flags >> ZR_CT_PARA_BOX_EDGE_SHIFT) & 3u;
    float over = (float)m.a0, under = (float)m.d0;
    if (edge == 1u) { // cap alphabetic
        over = (float)(m.cap0 > 0 ? m.cap0 : m.a0);
        under = 0.0f;
    } else if (edge == 2u) { // ex alphabetic
        over = (float)(m.xh0 > 0 ? m.xh0 : m.a0 * 0.5);
        under = 0.0f;
    }
    float trim_top = 0.0f, trim_bot = 0.0f;
    if (!trim) {
        // Signed: padding can grow the box. Interior baseline distances are unchanged.
        trim_top = lines[0].baseline - m.first_over;
        trim_bot = *height - lines[n - 1].baseline - m.last_under;
    }
    if (trim & 1u) {
        trim_top = fmaxf(lines[0].baseline - over, 0.0f);
        trim_top = fminf(trim_top, lines[0].height);
    }
    if (trim & 2u) {
        zr_ct_line *last = &lines[n - 1];
        float below = (last->top + last->height) - last->baseline;
        trim_bot = fmaxf(below - under, 0.0f);
        float avail = n == 1 ? fmaxf(last->height - trim_top, 0.0f) : last->height;
        trim_bot = fminf(trim_bot, avail);
    }
    lines[0].baseline -= trim_top;
    lines[0].height -= (n == 1 ? trim_top + trim_bot : trim_top);
    for (size_t i = 1; i < n; i++) {
        lines[i].top -= trim_top;
        lines[i].baseline -= trim_top;
    }
    if (n > 1) lines[n - 1].height -= trim_bot;
    *height = fmaxf(*height - trim_top - trim_bot, 0.0f);
}
