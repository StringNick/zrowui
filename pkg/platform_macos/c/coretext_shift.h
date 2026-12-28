// run-styles-v5 (docs/decisions/run-styles-v5.md): a rich text run's baseline shift in the CoreText shim, included by coretext.m only. One rule with
// the portable engine (core/richtext.zig `Run.shiftPx`): the shift moves the run's glyphs, and a line with a shifted run takes its runs' fonts each
// moved by its shift (ascent + shift, descent - shift) in a natural line box. kCTBaselineOffsetAttributeName is not used: whether
// CTLineGetTypographicBounds includes it is undocumented, and both engines must produce the same box.
#pragma once
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#include "coretext.h"

// The shape in progress's attributes, their scale and the base size (device pixels); `on` when one of them has a baseline shift. Borrowed for the shape.
typedef struct {
    const zr_ct_attribute *attrs;
    size_t n;
    float scale, base_size;
    int on;
} zr_ct_shift;

// The baseline shift of the glyph run with attributes `attrs`, device pixels up: 0 without a shifted attribute. A super or sub run moves by a fraction
// of its own font size (its size bit, else the base's), a points run by its points.
static CGFloat zr_ct_run_shift(const zr_ct_shift *s, CFDictionaryRef attrs) {
    if (!s->on || !attrs) return 0;
    NSNumber *attribute = [(__bridge NSDictionary *)attrs objectForKey:@"zrow.attribute"];
    if (!attribute) return 0;
    size_t ai = attribute.unsignedIntValue;
    if (ai == 0 || ai > s->n) return 0;
    const zr_ct_attribute *a = &s->attrs[ai - 1];
    if (!(a->mask & ZR_CT_RUN_BASELINE_SHIFT)) return 0;
    const float size = (a->mask & 2) ? a->size * s->scale : s->base_size;
    return a->shift_kind == 1 ? ZR_CT_SUPER_EM * size : a->shift_kind == 2 ? -ZR_CT_SUB_EM * size : a->shift * s->scale;
}

// A line's ascent and descent from its runs' fonts each moved by its shift, when a run of `runs` is shifted (else *asc, *desc are left as they are:
// CTLineGetTypographicBounds). Only for a natural line box: a fixed line height keeps the unshifted bounds.
static void zr_ct_shifted_bounds(const zr_ct_shift *s, CFArrayRef runs, CGFloat *asc, CGFloat *desc) {
    if (!s->on) return;
    CGFloat sa = 0, sd = 0;
    int shifted = 0;
    for (CFIndex r = 0; r < CFArrayGetCount(runs); r++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, r);
        if (CTRunGetGlyphCount(run) == 0) continue;
        CFDictionaryRef attrs = CTRunGetAttributes(run);
        CTFontRef f = attrs ? (CTFontRef)CFDictionaryGetValue(attrs, kCTFontAttributeName) : NULL;
        if (!f) continue;
        const CGFloat shift = zr_ct_run_shift(s, attrs);
        shifted |= shift != 0;
        sa = fmax(sa, CTFontGetAscent(f) + shift);
        sd = fmax(sd, CTFontGetDescent(f) - shift);
    }
    if (shifted) {
        *asc = sa;
        *desc = sd;
    }
}

// Checks attribute `a`'s baseline shift words and notes that the shape has one (0: invalid).
static int zr_ct_shift_note(zr_ct_shift *s, const zr_ct_attribute *a) {
    if (!(a->mask & ZR_CT_RUN_BASELINE_SHIFT)) return 1;
    if (a->shift_kind > 2 || !isfinite(a->shift) || fabsf(a->shift) > 64) return 0;
    s->on = 1;
    return 1;
}

// A run's own variation coordinates (ZR_CT_RUN_VARIATIONS, `run_fonts` from the Zig side) in place of the base's: 0 when they do not describe the run.
static int zr_ct_run_variations(const zr_ct_run_font *f, const zr_ct_run_fonts *run_fonts, const zr_ct_variation **out, size_t *n) {
    if (f->variations_first > run_fonts->nvariations || f->variations_count > run_fonts->nvariations - f->variations_first || f->variations_count > ZR_CT_MAX_VARIATIONS) return 0;
    if (f->variations_count && !run_fonts->variations) return 0;
    *out = f->variations_count ? run_fonts->variations + f->variations_first : NULL;
    *n = f->variations_count;
    return 1;
}
