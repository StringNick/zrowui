// Glyph horizontal band helper (zr_ct_glyph_band); included by coretext.m only, after `zr_ct`.
#pragma once

// Horizontal ink band (`bandX`) on a glyph's outline: the left and right of the parts of the segments within lo <= y <= hi. The outline is walked with
// CGPathApply, and each curve is flattened into 16 linear segments.
typedef struct {
    double lo, hi, px, py, sx, sy, a, b;
    int found;
} band_walk;

static void band_segment(band_walk *w, double x0, double y0, double x1, double y1) {
    double t0 = 0, t1 = 1;
    double dy = y1 - y0;
    if (dy == 0) {
        if (y0 < w->lo || y0 > w->hi) return;
    } else {
        double ta = (w->lo - y0) / dy, tb = (w->hi - y0) / dy;
        if (ta > tb) {
            double t = ta;
            ta = tb;
            tb = t;
        }
        if (ta > t0) t0 = ta;
        if (tb < t1) t1 = tb;
        if (t0 > t1) return;
    }
    double xa = x0 + (x1 - x0) * t0, xb = x0 + (x1 - x0) * t1;
    double l = xa < xb ? xa : xb, r = xa < xb ? xb : xa;
    if (!w->found || l < w->a) w->a = l;
    if (!w->found || r > w->b) w->b = r;
    w->found = 1;
}

static void band_line(band_walk *w, double x, double y) {
    band_segment(w, w->px, w->py, x, y);
    w->px = x;
    w->py = y;
}

static void band_apply(void *info, const CGPathElement *el) {
    band_walk *w = info;
    switch (el->type) {
    case kCGPathElementMoveToPoint:
        w->px = w->sx = el->points[0].x;
        w->py = w->sy = el->points[0].y;
        break;
    case kCGPathElementAddLineToPoint:
        band_line(w, el->points[0].x, el->points[0].y);
        break;
    case kCGPathElementAddQuadCurveToPoint: {
        double x0 = w->px, y0 = w->py, x1 = el->points[0].x, y1 = el->points[0].y, x2 = el->points[1].x, y2 = el->points[1].y;
        for (int k = 1; k <= 16; k++) {
            double t = k / 16.0, u = 1 - t;
            band_line(w, u * u * x0 + 2 * u * t * x1 + t * t * x2, u * u * y0 + 2 * u * t * y1 + t * t * y2);
        }
        break;
    }
    case kCGPathElementAddCurveToPoint: {
        double x0 = w->px, y0 = w->py, x1 = el->points[0].x, y1 = el->points[0].y;
        double x2 = el->points[1].x, y2 = el->points[1].y, x3 = el->points[2].x, y3 = el->points[2].y;
        for (int k = 1; k <= 16; k++) {
            double t = k / 16.0, u = 1 - t;
            band_line(w, u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3,
                      u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3);
        }
        break;
    }
    case kCGPathElementCloseSubpath:
        band_line(w, w->sx, w->sy);
        break;
    }
}

int zr_ct_glyph_band(zr_ct *c, uint32_t fid, uint32_t glyph, double lo, double hi, double out[2], int *found) {
    if (!c || !out || !found || glyph > 0xFFFF || !isfinite(lo) || !isfinite(hi) || lo > hi) return ZR_CT_INVALID;
    *found = 0;
    if (fid >= c->nfonts) return ZR_CT_FONT;
    band_walk w = {.lo = lo, .hi = hi};
    @autoreleasepool {
        // The outline comes out in the font's matrix (device pixels at a scale above 1). The band is in points and the caller scales it
        // once, so the inverse of the matrix brings the outline back to points.
        CTFontRef font = c->fonts[fid];
        CGAffineTransform back = CGAffineTransformInvert(CTFontGetMatrix(font));
        CGPathRef path = CTFontCreatePathForGlyph(font, (CGGlyph)glyph, &back);
        if (path) {
            CGPathApply(path, &w, band_apply);
            CGPathRelease(path);
        }
    }
    if (w.found) {
        out[0] = w.a;
        out[1] = w.b;
        *found = 1;
    }
    return ZR_CT_OK;
}
