// The variation coordinates of the CoreText shim (font-features, text v24, docs/decisions/font-features.md): validation, canonical order, key bytes
// and the variation dictionary of the primary face. Included once, by coretext.m (static helpers of that translation unit; not an ABI).
#ifndef ZROW_CORETEXT_VARIATIONS_H
#define ZROW_CORETEXT_VARIATIONS_H
#import <Foundation/Foundation.h>
#include <math.h>
#include <string.h>
#include "coretext.h"

// An OpenType tag: four printable ASCII bytes, the first not a space, a space only as right padding.
static int valid_tag(const uint8_t *t) {
    if (t[0] == ' ') return 0;
    int padding = 0;
    for (int k = 0; k < 4; k++) {
        if (t[k] < 0x20 || t[k] > 0x7e) return 0;
        if (t[k] == ' ') padding = 1;
        else if (padding) return 0;
    }
    return 1;
}

// ZR_CT_OK, ZR_CT_TOO_BIG past the cap, ZR_CT_INVALID for a missing array or a value that is not finite, ZR_CT_FONT for a bad or repeated tag.
static int validate_variations(const zr_ct_font *d) {
    if (d->nvariations > ZR_CT_MAX_VARIATIONS) return ZR_CT_TOO_BIG;
    if (d->nvariations && !d->variations) return ZR_CT_INVALID;
    for (size_t i = 0; i < d->nvariations; i++)
        if (!isfinite(d->variations[i].value)) return ZR_CT_INVALID;
    for (size_t i = 0; i < d->nvariations; i++) {
        if (!valid_tag(d->variations[i].tag)) return ZR_CT_FONT;
        for (size_t j = 0; j < i; j++)
            if (memcmp(d->variations[j].tag, d->variations[i].tag, 4) == 0) return ZR_CT_FONT;
    }
    return ZR_CT_OK;
}

// The coordinates of `d` sorted by tag into `out` (ZR_CT_MAX_VARIATIONS entries), -0 as +0: one coordinate, one key. Sets `canon->variations`.
static void canonical_variations(const zr_ct_font *d, zr_ct_font *canon, zr_ct_variation *out) {
    for (size_t i = 0; i < d->nvariations; i++) {
        zr_ct_variation v = d->variations[i];
        if (v.value == 0) v.value = 0;
        size_t j = i;
        while (j > 0 && memcmp(out[j - 1].tag, v.tag, 4) > 0) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = v;
    }
    canon->variations = d->nvariations ? out : NULL;
}

// The key bytes of canonical coordinates: their count, then each tag and the bits of its value (little-endian). Returns the bytes written.
static size_t variations_key(const zr_ct_font *d, uint8_t *key) {
    size_t n = 0;
    uint32_t count = (uint32_t)d->nvariations;
    memcpy(key + n, &count, 4); n += 4;
    for (size_t i = 0; i < d->nvariations; i++) {
        memcpy(key + n, d->variations[i].tag, 4); n += 4;
        memcpy(key + n, &d->variations[i].value, 4); n += 4;
    }
    return n;
}

// Whether `d` names the optical size axis (`opsz`). CoreText's automatic optical sizing (the font's own, from the point size) replaces an explicit
// opsz that equals the axis default, so an explicit one needs the automatic sizing switched off (coretext.m `font_attributes`).
static int names_opsz(const zr_ct_font *d) {
    for (size_t i = 0; i < d->nvariations; i++)
        if (memcmp(d->variations[i].tag, "opsz", 4) == 0) return 1;
    return 0;
}

// The variation dictionary of the primary face: `base` (a registered variable member's wght for the request, or nil) with the explicit coordinates
// of `d` laid over it. A wght on a registered face is clamped to its declared weight range (`rf`), as the weight is; CoreText clamps every coordinate
// to its axis and ignores a tag the face has no axis for.
static NSDictionary *variation_dictionary(const zr_ct_font *d, const zr_ct_face *rf, NSDictionary *base) {
    NSMutableDictionary *v = base ? [base mutableCopy] : [NSMutableDictionary dictionaryWithCapacity:d->nvariations];
    for (size_t i = 0; i < d->nvariations; i++) {
        const uint8_t *t = d->variations[i].tag;
        const uint32_t tag = (uint32_t)t[0] << 24 | (uint32_t)t[1] << 16 | (uint32_t)t[2] << 8 | (uint32_t)t[3];
        double value = d->variations[i].value;
        if (tag == 0x77676874u && rf) value = value < rf->weight_min ? rf->weight_min : (value > rf->weight_max ? rf->weight_max : value); // 'wght'
        v[@(tag)] = @(value);
    }
    return v;
}

// The variation attributes of the primary face (coretext.m build_font): the coordinates laid over the registered member's (variation_dictionary), and, when
// they name opsz, kCTFontOpticalSizeAttribute "none": CoreText's automatic optical sizing (from the point size) replaces an explicit opsz that equals the
// axis default, at every size above it. Nothing without coordinates.
static void set_variation_attributes(NSMutableDictionary *attrs, const zr_ct_font *d, const zr_ct_face *rf, NSDictionary *base) {
    if (d->nvariations == 0) return;
    attrs[(__bridge NSString *)kCTFontVariationAttribute] = variation_dictionary(d, rf, base);
    if (names_opsz(d)) attrs[(__bridge NSString *)kCTFontOpticalSizeAttribute] = @"none"; // macOS 10.15: switches the automatic sizing off
}

#endif
