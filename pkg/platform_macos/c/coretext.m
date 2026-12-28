// CoreText/CoreGraphics shim, ARC for Objective-C objects; Core Foundation
// objects are released explicitly. Every entry point runs in its own autorelease pool.
#import <TargetConditionals.h>
#import <CoreText/CoreText.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#include <limits.h>
#include <math.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "coretext_shift.h" // (includes coretext.h) run-styles-v5 baseline shifts
#include "coretext_edges.h"
#include "coretext_paragraph.h"
#include "coretext_trim.h"
#include "coretext_variations.h"

#define MAX_FONTS ZR_CT_MAX_FONTS // faces x sizes x fallbacks per context
#define ZR_CT_KEY_BYTES 1536      // canonical descriptor key: 24 + 8 * (4 + 128) + 4 + 32 * 8 + 4 (the face epoch) + 4 + 16 * 8 = 1476 bytes

typedef struct {
    CTLineRef line; // retained
    CFIndex start;  // UTF-16 index where the line starts
    uint8_t truncated;
} kept_line;

typedef struct {
    float x, adv;
    int32_t cluster; // UTF-16 index of the first character of the glyph's cluster
    uint8_t rtl;
} caret_glyph;

typedef struct {
    size_t first, count; // glyphs of one run, in caret_glyph storage
    int32_t end;         // UTF-16 index where the run's text ends (within the line's caret text)
} caret_seg;

typedef struct {
    float x0, x1;
    int32_t first, runes; // rune position in the line and rune count
    uint8_t rtl;
} caret_cluster;

// A resolved descriptor kept by the context: its canonical key, the retained face, the fallback report and the cell metrics
// of the face (computed on the first query). The device size is part of the key, so a scale is part of the entry.
typedef struct {
    uint32_t keylen;
    uint8_t key[ZR_CT_KEY_BYTES];
    CTFontRef font; // retained by the cache
    uint32_t fallback;
    uint64_t used;  // cache clock of the last use (least recently used is evicted)
    uint64_t serial; // this resolution's identity in the context (zr_ct_ascii_serial): never reused, a rebuilt entry gets a new one
    int cell_ready;
    zr_ct_cell cell;
} font_entry;

// Bumped by the font manager's registered-fonts notification (one process observer, any thread): a context whose cache was filled
// before a bump drops the cache before its next lookup, so newly installed families are seen. `zr_ct_font_epoch` reads it.
static _Atomic uint32_t font_epoch;

struct zr_ct {
    CTFontRef fonts[MAX_FONTS]; // retained; id = index
    uint8_t thick[MAX_FONTS];   // 1: the id's glyphs are drawn with the strongest font smoothing (Font.thicken)
    zr_ct_cell fcell[MAX_FONTS]; // the id's metrics (zr_ct_font_cell), valid when fcell_ready
    uint8_t fcell_ready[MAX_FONTS];
    uint32_t nfonts;
    int shape_thicken; zr_ct_shift shift; // the shape in progress thickens its non-color glyph fonts; its baseline shifts (run-styles-v5)
    font_entry cache[ZR_CT_MAX_CACHED_FONTS];
    uint32_t ncache;
    uint64_t cache_clock;
    uint64_t entry_serial;
    uint32_t seen_epoch;        // font_epoch when the cache was last known to match the system's fonts
    zr_ct_glyph *glyphs;
    size_t nglyphs, cap_glyphs;
    zr_ct_line *lines;
    size_t nlines, cap_lines;
    // Request-only: the UTF-16 range of every line of the last shape, filled only while want_ranges is set (zr_ct_want_ranges).
    zr_ct_range *ranges;
    size_t nranges, cap_ranges;
    int want_ranges;
    zr_ct_visual_run *visual_runs;
    size_t nvisual_runs, cap_visual_runs;
    zr_ct_edge *visual_edges;
    size_t nvisual_edges, cap_visual_edges;
    zr_ct_visual_edge_line *visual_edge_lines;
    size_t nvisual_edge_lines, cap_visual_edge_lines;
    int want_visual_runs;
    int want_glyph_meta;        // zr_ct_want_glyph_meta: a plain shape reports each glyph's advance (none for a truncation token, as attributed) and rune
    int visual_runs_ready;
    size_t visual_work_budget;
    size_t visual_existing_clusters;
    size_t visual_existing_attributes;
    int visual_attributes;
    float wrap_indent;          // device pixels off the wrap width of every continuation line (zr_ct_wrap_indent)
    zr_ct_paragraph para;       // the paragraph options of the next shapes (zr_ct_set_paragraph); para_set: any differs from the default
    int para_set;
    zr_ct_edge *edges;
    zr_ct_edge_line *edge_lines;
#ifdef ZR_TEST_HOOKS
    int visual_invalid_index;
    int visual_fail_after;
    int visual_fail_allocation;
    int edge_fail_allocation;
    int edge_fail_truncation;
    int edge_range_failure;
    zr_ct_edge_observer edge_observer;
    void *edge_observer_user;
    zr_ct_edge_observer visual_observer;
    void *visual_observer_user;
#endif
    CGColorSpaceRef gray, rgb;
    CTParagraphStyleRef style_ltr, style_rtl; // base writing direction
    // Caret mode: the lines of the last zr_ct_shape_caret call (retained), the table built from them, and the word breaks.
    kept_line *kept;
    size_t nkept, cap_kept;
    int trailing_empty_line; // a final hard newline added one more, empty line that has no CTLine
    zr_ct_stop *stops;
    size_t nstops, cap_stops;
    zr_ct_cline *clines;
    size_t nclines_caret, cap_clines;
    uint32_t *wbreaks;
    size_t nwbreaks, cap_wbreaks;
    // Scratch of the caret stop build (one line at a time).
    uint16_t *text16;
    size_t cap_text16;
    CFIndex *run_idx;
    CGPoint *run_pos;
    CGSize *run_adv;
    size_t cap_run_idx, cap_run_pos, cap_run_adv;
    caret_glyph *glyph;
    size_t nglyph, cap_glyph;
    caret_seg *seg;
    size_t nseg, cap_seg;
    caret_cluster *cluster;
    size_t ncluster, cap_cluster;
    int32_t *starts, *ord;
    size_t cap_starts, cap_ord;
    float *down, *up;
    uint8_t *isset;
    size_t cap_down, cap_up, cap_isset;
    float token_left, token_right; // the ellipsis token of the line line_carets built last (its x, as the carets'); FLT_MAX when none
    // Size-only measures of plain wrapped text (zr_ct_measure): retained typesetters with a few memoized widths each.
    struct measure_entry *mtab;
    size_t msets, mcount;
    uint64_t mclock;
    size_t mbytes;
    size_t mcursor;
    uint64_t typesetters; // CTTypesetters made (zr_ct_test_typesetters): a plain shape after a measure of the same text makes none
};

static void edge_clear(zr_ct *c);

static void drop_kept(zr_ct *c) {
    for (size_t i = 0; i < c->nkept; i++) CFRelease(c->kept[i].line);
    c->nkept = 0;
    c->trailing_empty_line = 0;
}

// Releases every resolved descriptor (faces and their cell metrics). The registry's ids are not touched: they stay valid.
static void drop_measure_cache(zr_ct *c);

static void drop_font_cache(zr_ct *c) {
    drop_measure_cache(c); // a retained typesetter holds the face it was made with
    for (uint32_t i = 0; i < c->ncache; i++) CFRelease(c->cache[i].font);
    c->ncache = 0;
}

// A font change, whoever noticed it: the epoch moves once and the listeners (the font service's parked `changes` requests) are told. Any thread.
static void font_bump(void);

// The font manager's change notification (process and session scope): runs on whatever thread posted it.
static void fonts_changed(CFNotificationCenterRef center, void *observer, CFNotificationName name, const void *object, CFDictionaryRef info) {
    (void)center; (void)observer; (void)name; (void)object; (void)info;
    font_bump();
}

int zr_ct_create(zr_ct **out) {
    if (!out) return ZR_CT_INVALID;
    *out = NULL;
    zr_ct *c = calloc(1, sizeof *c);
    if (!c) return ZR_CT_NOMEM;
    c->gray = CGColorSpaceCreateDeviceGray();
    c->rgb = CGColorSpaceCreateDeviceRGB();
    for (int rtl = 0; rtl < 2; rtl++) {
        CTWritingDirection d = rtl ? kCTWritingDirectionRightToLeft : kCTWritingDirectionLeftToRight;
        CTParagraphStyleSetting set = {kCTParagraphStyleSpecifierBaseWritingDirection, sizeof d, &d};
        CTParagraphStyleRef st = CTParagraphStyleCreate(&set, 1);
        if (rtl) c->style_rtl = st; else c->style_ltr = st;
    }
    if (!c->gray || !c->rgb || !c->style_ltr || !c->style_rtl) {
        zr_ct_destroy(c);
        return ZR_CT_FAILED;
    }
    zr_ct_set_paragraph(c, NULL);
    c->seen_epoch = atomic_load_explicit(&font_epoch, memory_order_acquire);
    zr_ct_font_watch_start();
    *out = c;
    return ZR_CT_OK;
}

void zr_ct_destroy(zr_ct *c) {
    if (!c) return;
    for (uint32_t i = 0; i < c->nfonts; i++) CFRelease(c->fonts[i]);
    drop_font_cache(c);
    free(c->mtab);
    drop_kept(c);
    free(c->kept);
    free(c->stops);
    free(c->clines);
    free(c->wbreaks);
    free(c->text16);
    free(c->run_idx);
    free(c->run_pos);
    free(c->run_adv);
    free(c->glyph);
    free(c->seg);
    free(c->cluster);
    free(c->starts);
    free(c->ord);
    free(c->down);
    free(c->up);
    free(c->isset);
    free(c->glyphs);
    free(c->lines);
    free(c->ranges);
    free(c->visual_runs);
    free(c->visual_edges);
    free(c->visual_edge_lines);
    free(c->edges);
    free(c->edge_lines);
    if (c->style_ltr) CFRelease(c->style_ltr);
    if (c->style_rtl) CFRelease(c->style_rtl);
    if (c->gray) CGColorSpaceRelease(c->gray);
    if (c->rgb) CGColorSpaceRelease(c->rgb);
    free(c);
}

uint32_t zr_ct_font_count(const zr_ct *c) {
    return c ? c->nfonts : 0;
}

void zr_ct_reset_fonts(zr_ct *c) {
    if (!c) return;
    drop_measure_cache(c);
    edge_clear(c);
    for (uint32_t i = 0; i < c->nfonts; i++) CFRelease(c->fonts[i]);
    c->nfonts = 0;
    c->nglyphs = 0; // the last shape's glyphs carry ids that no longer exist
    c->nlines = 0;
    c->nvisual_runs = 0;
    c->visual_runs_ready = 0;
}

// Id of a font in the registry (adds it, retaining), or UINT32_MAX when full. `thick` is part of the identity: the same face
// drawn thickened is another id, so the glyph atlases keyed by id never mix the two.
static uint32_t font_id(zr_ct *c, CTFontRef f, int thick) {
    for (uint32_t i = 0; i < c->nfonts; i++)
        if ((c->fonts[i] == f || CFEqual(c->fonts[i], f)) && c->thick[i] == (uint8_t)thick) return i;
    if (c->nfonts == MAX_FONTS) return UINT32_MAX;
    c->fonts[c->nfonts] = (CTFontRef)CFRetain(f);
    c->thick[c->nfonts] = (uint8_t)thick;
    c->fcell_ready[c->nfonts] = 0;
    return c->nfonts++;
}

static int grow(void **p, size_t *cap, size_t need, size_t elem) {
    if (need <= *cap) return 1;
    size_t n = *cap ? *cap : 64;
    while (n < need) n *= 2;
    void *q = realloc(*p, n * elem);
    if (!q) return 0;
    *p = q;
    *cap = n;
    return 1;
}

// Empty scratch buffers from the previous shape can be released without moving live observations.
static void visual_free_empty(zr_ct *c) {
    if (!c->nvisual_runs) { free(c->visual_runs); c->visual_runs = NULL; c->cap_visual_runs = 0; }
    if (!c->nvisual_edges) { free(c->visual_edges); c->visual_edges = NULL; c->cap_visual_edges = 0; }
    if (!c->nvisual_edge_lines) { free(c->visual_edge_lines); c->visual_edge_lines = NULL; c->cap_visual_edge_lines = 0; }
}

// Logical allocated bytes, not RSS. During growth both old and new allocations must fit; use indices, never pointers, across this call.
// Includes the per-glyph source-index copy owned by the Zig adapter. 0 succeeds, -2 is OOM, -3 is budget refusal.
static int visual_grow(zr_ct *c, void **p, size_t *cap, size_t count, size_t need, size_t elem, size_t projected_glyphs, int kind) {
#ifndef ZR_TEST_HOOKS
    (void)kind;
#endif
    for (int pass = 0; pass < 2; pass++) {
        size_t used = c->cap_visual_runs * sizeof *c->visual_runs + c->cap_visual_edges * sizeof *c->visual_edges +
                      c->cap_visual_edge_lines * sizeof *c->visual_edge_lines;
        if (c->visual_existing_clusters > (SIZE_MAX - used) / sizeof(uint32_t)) return -3;
        used += c->visual_existing_clusters * sizeof(uint32_t);
        if (projected_glyphs > c->visual_existing_clusters) {
            if (projected_glyphs > (SIZE_MAX - used) / sizeof(uint32_t)) return -3;
            used += projected_glyphs * sizeof(uint32_t);
        }
        if (c->visual_attributes) {
            const size_t elem_attributes = 3 * sizeof(uint32_t);
            if (c->visual_existing_attributes > (SIZE_MAX - used) / elem_attributes) return -3;
            used += c->visual_existing_attributes * elem_attributes;
            if (projected_glyphs > c->visual_existing_attributes) {
                if (projected_glyphs > (SIZE_MAX - used) / elem_attributes) return -3;
                used += projected_glyphs * elem_attributes;
            }
        }
        if (used <= c->visual_work_budget) {
            if (need <= *cap) return 0;
            size_t max_capacity = (c->visual_work_budget - used) / elem;
            if (need <= max_capacity) {
#ifdef ZR_TEST_HOOKS
                if (c->visual_fail_allocation == kind || c->visual_fail_allocation == 4) return -2;
#endif
                size_t next = *cap ? *cap : 64;
                while (next < need && next <= max_capacity / 2) next *= 2;
                if (next < need) next = need;
                if (next > max_capacity) next = need;
                void *replacement = malloc(next * elem);
                if (!replacement) return -2;
                if (count) memcpy(replacement, *p, count * elem);
                free(*p);
                *p = replacement;
                *cap = next;
                return 0;
            }
        }
        if (pass == 0) visual_free_empty(c);
    }
    return -3;
}

// CSS weight 100..900 to the CoreText weight trait (-1..1), NSFontWeight values.
static CGFloat weight_trait(uint32_t w) {
    // The CoreText weight trait for a CSS weight (100..900), calibrated against AppKit NSFont faces across 100..900 in steps of 50
    // (the NSFontWeight scale differs from kCTFontWeightTrait: e.g. weight 150 maps to Thin via -0.6 in the CoreText trait table).
    static const CGFloat t[9] = {-0.8, -0.6, -0.4, 0.0, 0.23, 0.3, 0.4, 0.56, 0.62};
    uint32_t i = w < 100 ? 0 : (w > 900 ? 8 : (w + 50) / 100 - 1);
    return t[i];
}

// Descriptor validation: ZR_CT_OK, ZR_CT_INVALID for a numeric field, ZR_CT_TOO_BIG for a cap, or ZR_CT_FONT for a malformed or
// repeated name or tag (the facade reports those as a bad font, before any face is made).
static int validate_descriptor(const zr_ct_font *d) {
    if (!d || d->family > 2 || !(d->size > 0) || !isfinite(d->size) || !(d->scale > 0) || !isfinite(d->scale) || d->italic > 2 || d->thicken > 1 || !isfinite(d->letter_spacing)) return ZR_CT_INVALID;
    if (d->nnames > ZR_CT_MAX_NAMES || d->nfeatures > ZR_CT_MAX_FEATURES) return ZR_CT_TOO_BIG;
    if ((d->nnames && !d->names) || (d->nfeatures && !d->features)) return ZR_CT_INVALID;
    const int vrc = validate_variations(d); // text v24 (coretext_variations.h)
    if (vrc != ZR_CT_OK) return vrc;
    if (d->nfaces && (d->nfaces != d->nnames || !d->faces)) return ZR_CT_INVALID;
    for (size_t i = 0; i < d->nfaces; i++) { // a name without a registered face (`face` NULL) carries no range to check
        const zr_ct_face *f = &d->faces[i];
        if (f->face && (f->weight_min < 1 || f->weight_max > 1000 || f->weight_min > f->weight_max || f->italic > 1)) return ZR_CT_INVALID;
    }
    for (size_t i = 0; i < d->nnames; i++) {
        const zr_ct_name *n = &d->names[i];
        if (n->len > ZR_CT_MAX_NAME_BYTES) return ZR_CT_TOO_BIG;
        if (!n->utf8 || n->len == 0) return ZR_CT_FONT;
        for (size_t k = 0; k < n->len; k++)
            if (n->utf8[k] < 0x20 || n->utf8[k] == 0x7f) return ZR_CT_FONT;
    }
    for (size_t i = 0; i < d->nfeatures; i++) {
        const uint8_t *t = d->features[i].tag;
        if (t[0] == ' ') return ZR_CT_FONT;
        int padding = 0;
        for (int k = 0; k < 4; k++) {
            if (t[k] < 0x20 || t[k] > 0x7e) return ZR_CT_FONT;
            if (t[k] == ' ') padding = 1;
            else if (padding) return ZR_CT_FONT;
        }
        for (size_t j = 0; j < i; j++)
            if (memcmp(d->features[j].tag, t, 4) == 0) return ZR_CT_FONT; // a tag set twice is ambiguous
    }
    return ZR_CT_OK;
}

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// The descriptor in canonical order: the features and the variations sorted by tag, so the key and the face do not depend on the caller's
// order. `features` and `variations` are the caller's storage for the sorted copies (ZR_CT_MAX_FEATURES and ZR_CT_MAX_VARIATIONS entries);
// the input is validated and distinct.
static void canonical_descriptor(const zr_ct_font *d, zr_ct_font *out, zr_ct_feature *features, zr_ct_variation *variations) {
    *out = *d;
    canonical_variations(d, out, variations);
    for (size_t i = 0; i < d->nfeatures; i++) {
        zr_ct_feature f = d->features[i];
        size_t j = i;
        while (j > 0 && memcmp(features[j - 1].tag, f.tag, 4) > 0) {
            features[j] = features[j - 1];
            j--;
        }
        features[j] = f;
    }
    out->features = features;
}

// Canonical key of a canonical descriptor: every field that changes the face (thicken does not: it is a registry property).
static size_t descriptor_key(const zr_ct_font *d, uint8_t *key) {
    size_t n = 0;
    uint32_t size_bits;
    memcpy(&size_bits, &d->size, sizeof size_bits);
    put_u32(key + n, size_bits); n += 4;
    uint32_t scale_bits;
    memcpy(&scale_bits, &d->scale, sizeof scale_bits);
    put_u32(key + n, scale_bits); n += 4;
    put_u32(key + n, d->weight); n += 4;
    put_u32(key + n, d->family); n += 4;
    put_u32(key + n, d->italic); n += 4;
    put_u32(key + n, (uint32_t)d->nnames); n += 4;
    for (size_t i = 0; i < d->nnames; i++) {
        put_u32(key + n, (uint32_t)d->names[i].len); n += 4;
        memcpy(key + n, d->names[i].utf8, d->names[i].len);
        n += d->names[i].len;
    }
    put_u32(key + n, (uint32_t)d->nfeatures); n += 4;
    for (size_t i = 0; i < d->nfeatures; i++) {
        memcpy(key + n, d->features[i].tag, 4); n += 4;
        put_u32(key + n, d->features[i].value); n += 4;
    }
    put_u32(key + n, d->faces_epoch); n += 4; // ABI 47: the registry's face epoch (the faces a name resolves to)
    n += variations_key(d, key + n); // text v24: the explicit coordinates, in tag order
    return n;
}

// The symbolic traits a request asks of a family: the weight trait (CSS 400 is the face's own) and the italic bit. Empty for a
// plain request. Every face and cascade entry carries these in its descriptor, never as a copy of a built face.
static NSDictionary *trait_attributes(const zr_ct_font *d) {
    NSMutableDictionary *t = [NSMutableDictionary dictionary];
    if (d->weight != 400) t[(__bridge NSString *)kCTFontWeightTrait] = @(weight_trait(d->weight));
    if (d->italic) t[(__bridge NSString *)kCTFontSymbolicTrait] = @(kCTFontItalicTrait);
    return t;
}

// Whether a face is bold: its symbolic bold trait, or a weight trait at CoreText's bold weight (0.4) or above.
static BOOL face_is_bold(CTFontRef f) {
    if (CTFontGetSymbolicTraits(f) & kCTFontBoldTrait) return YES;
    NSDictionary *t = (__bridge_transfer NSDictionary *)CTFontCopyTraits(f);
    NSNumber *w = t[(__bridge NSString *)kCTFontWeightTrait];
    return w && w.doubleValue >= 0.4;
}

// System monospace face (equivalent to `[NSFont monospacedSystemFontOfSize:weight:]`, plus italic trait): the system's `.AppleSystemUIFontMonospaced`
// family, one member per weight and style. CoreText does not select those members by a weight trait (the request for a bold trait on
// the regular member gives its semibold), so the member is chosen here: of the requested style (italic or upright), the one whose weight
// trait is nearest the request's (`weight_trait`). Matched against AppKit PostScript names across weights 100..900, upright and italic.
// NULL when the family does not list members: the caller falls back to Menlo.
static CTFontRef monospaced_system_face(CGFloat dip, uint32_t weight, int italic) {
    CTFontDescriptorRef query = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)@{(__bridge NSString *)kCTFontFamilyNameAttribute : @".AppleSystemUIFontMonospaced"});
    if (!query) return NULL;
    CFArrayRef members = CTFontDescriptorCreateMatchingFontDescriptors(query, NULL);
    CFRelease(query);
    if (!members) return NULL;
    CTFontDescriptorRef best = NULL;
    CGFloat best_distance = 0;
    const CGFloat want = weight_trait(weight);
    for (CFIndex i = 0; i < CFArrayGetCount(members); i++) {
        CTFontDescriptorRef m = (CTFontDescriptorRef)CFArrayGetValueAtIndex(members, i);
        NSDictionary *traits = (__bridge_transfer NSDictionary *)CTFontDescriptorCopyAttribute(m, kCTFontTraitsAttribute);
        NSNumber *w = traits[(__bridge NSString *)kCTFontWeightTrait];
        const BOOL is_italic = ([traits[(__bridge NSString *)kCTFontSymbolicTrait] unsignedIntValue] & kCTFontItalicTrait) != 0;
        if (!w || is_italic != (italic != 0)) continue;
        const CGFloat distance = fabs(w.doubleValue - want);
        if (!best || distance < best_distance) {
            best = m;
            best_distance = distance;
        }
    }
    CTFontRef face = best ? CTFontCreateWithFontDescriptor(best, dip, NULL) : NULL;
    CFRelease(members);
    return face;
}

// ABI 47: a font face made from font bytes (`zr_ct_face_make`). A file holds one or more members (a collection holds several). Each member
// the face may serve is kept with the CSS weight range it serves: a static member its own weight (from its traits), a variable member its wght
// axis (set through the variation to the request clamped to the declared range). A member is eligible when its style is the declared one and,
// for a variable member, its axis meets the declared range; the others are refused by `zr_ct_face_make` (rather than registering every
// member of a collection unconditionally). Owned by its resource; freed by `zr_ct_face_free`.
typedef struct {
    CTFontDescriptorRef desc; // retained
    uint32_t lo, hi;          // the CSS weights the member serves (a variable member: its axis, whole weights)
    int variable;             // it has a wght axis
} zr_ct_member;

typedef struct {
    zr_ct_member *members;
    size_t n;
} zr_ct_face_obj;

static const uint32_t zr_ct_wght_tag = 0x77676874u; // 'wght'

// The CSS weight of a CoreText weight trait (-1..1): the nearest of the nine weights `weight_trait` maps.
static uint32_t css_weight_of_trait(CGFloat t) {
    uint32_t best = 400;
    CGFloat dist = 1e9;
    for (uint32_t w = 100; w <= 900; w += 100) {
        CGFloat d = fabs(t - weight_trait(w));
        if (d < dist) {
            dist = d;
            best = w;
        }
    }
    return best;
}

// The CSS order of the weights 1..1000 for a wanted weight (the same groups as `weightRank` in core/font.zig): the first group that the range
// `lo..hi` meets, and the distance of the weight CSS reaches first in it. A lower group is better, then a lower distance. Group 3 is none.
typedef struct {
    uint32_t group, distance;
} css_rank;

static css_rank rank_of(uint32_t want, uint32_t lo, uint32_t hi) {
    uint32_t from[3], to[3];
    int asc[3];
    if (want >= 400 && want <= 500) {
        from[0] = want; to[0] = 500; asc[0] = 1;
        from[1] = 1; to[1] = want - 1; asc[1] = 0;
        from[2] = 501; to[2] = 1000; asc[2] = 1;
    } else if (want < 400) {
        from[0] = 1; to[0] = want; asc[0] = 0;
        from[1] = want + 1; to[1] = 1000; asc[1] = 1;
        from[2] = 1001; to[2] = 0; asc[2] = 1;
    } else {
        from[0] = want; to[0] = 1000; asc[0] = 1;
        from[1] = 1; to[1] = want - 1; asc[1] = 0;
        from[2] = 1001; to[2] = 0; asc[2] = 1;
    }
    for (uint32_t i = 0; i < 3; i++) {
        uint32_t a = from[i] > lo ? from[i] : lo;
        uint32_t b = to[i] < hi ? to[i] : hi;
        if (a > b) continue;
        uint32_t at = asc[i] ? a : b;
        css_rank r = { i, at >= want ? at - want : want - at };
        return r;
    }
    css_rank none = { 3, 0 };
    return none;
}

// Describes a descriptor as a member: its retained descriptor, the CSS weights it serves (from its traits; a variable member: its wght axis,
// rounded inwards) and its italic trait. 0 when CoreText cannot make a font of it (the member is skipped), else 1.
static int describe_member(CTFontDescriptorRef desc, zr_ct_member *m, int *italic) {
    CTFontRef probe = CTFontCreateWithFontDescriptor(desc, 12, NULL);
    if (!probe) return 0;
    *italic = (CTFontGetSymbolicTraits(probe) & kCTFontItalicTrait) != 0;
    NSDictionary *traits = (__bridge_transfer NSDictionary *)CTFontCopyTraits(probe);
    NSNumber *w = traits[(__bridge NSString *)kCTFontWeightTrait];
    NSArray *axes = (__bridge_transfer NSArray *)CTFontCopyVariationAxes(probe);
    CFRelease(probe);
    uint32_t css = w ? css_weight_of_trait(w.doubleValue) : 400;
    m->desc = (CTFontDescriptorRef)CFRetain(desc);
    m->lo = css;
    m->hi = css;
    m->variable = 0;
    for (NSDictionary *axis in axes) {
        NSNumber *tag = axis[(__bridge NSString *)kCTFontVariationAxisIdentifierKey];
        if (!tag || tag.unsignedIntValue != zr_ct_wght_tag) continue;
        NSNumber *amin = axis[(__bridge NSString *)kCTFontVariationAxisMinimumValueKey];
        NSNumber *amax = axis[(__bridge NSString *)kCTFontVariationAxisMaximumValueKey];
        double lo = amin ? ceil(fmax(1, fmin(1000, amin.doubleValue))) : 1;
        double hi = amax ? floor(fmax(1, fmin(1000, amax.doubleValue))) : 1000;
        m->variable = 1;
        m->lo = (uint32_t)lo;
        m->hi = (uint32_t)hi;
    }
    return 1;
}

// A member serves a face of style `italic` and the weight range `wmin..wmax` when its style is that style and, if it is variable, its axis
// meets the range (a static member's weight is the file's, not refused by the range: the declared range names what the face serves).
static int eligible(const zr_ct_member *m, int member_italic, int italic, uint32_t wmin, uint32_t wmax) {
    if (member_italic != italic) return 0;
    if (!m->variable) return 1;
    return m->lo <= m->hi && m->lo <= wmax && m->hi >= wmin;
}

int zr_ct_face_make(const uint8_t *bytes, size_t len, uint32_t weight_min, uint32_t weight_max, int italic, const void **out) {
    *out = NULL;
    if (!bytes || len == 0) return ZR_CT_FONT;
    @autoreleasepool {
        NSData *data = [NSData dataWithBytes:bytes length:len];
        CFArrayRef descs = CTFontManagerCreateFontDescriptorsFromData((__bridge CFDataRef)data);
        if (!descs) return ZR_CT_FONT;
        CFIndex count = CFArrayGetCount(descs);
        if (count == 0) {
            CFRelease(descs);
            return ZR_CT_FONT;
        }
        zr_ct_face_obj *o = calloc(1, sizeof *o);
        zr_ct_member *ms = calloc((size_t)count, sizeof *ms);
        if (!o || !ms) {
            free(o);
            free(ms);
            CFRelease(descs);
            return ZR_CT_NOMEM;
        }
        size_t n = 0;
        for (CFIndex i = 0; i < count; i++) {
            zr_ct_member m;
            int member_italic = 0;
            if (!describe_member((CTFontDescriptorRef)CFArrayGetValueAtIndex(descs, i), &m, &member_italic)) continue;
            if (!eligible(&m, member_italic, italic != 0, weight_min, weight_max)) {
                CFRelease(m.desc);
                continue;
            }
            ms[n++] = m;
        }
        CFRelease(descs);
        if (n == 0) {
            free(ms);
            free(o);
            return ZR_CT_FONT; // no member of the declared style (or whose axis meets the declared range): not a face of it
        }
        o->members = ms;
        o->n = n;
        *out = o;
        return ZR_CT_OK;
    }
}

void zr_ct_face_free(const void *face) {
    zr_ct_face_obj *o = (zr_ct_face_obj *)face;
    if (!o) return;
    for (size_t i = 0; i < o->n; i++) CFRelease(o->members[i].desc);
    free(o->members);
    free(o);
}

// The member a request takes from a registered file: the one whose range the CSS order reaches first. A variable member's range is its axis
// within the declared range (the request is clamped to it by the variation). Every member here is eligible (`eligible`).
static const zr_ct_member *pick_member(const zr_ct_face_obj *o, const zr_ct_face *f, uint32_t want) {
    const zr_ct_member *best = &o->members[0];
    css_rank br = rank_of(want, best->lo, best->hi);
    for (size_t i = 1; i < o->n; i++) {
        const zr_ct_member *m = &o->members[i];
        uint32_t lo = m->variable && m->lo < f->weight_min ? f->weight_min : m->lo;
        uint32_t hi = m->variable && m->hi > f->weight_max ? f->weight_max : m->hi;
        css_rank r = rank_of(want, lo, hi);
        if (r.group < br.group || (r.group == br.group && r.distance < br.distance)) {
            best = m;
            br = r;
        }
    }
    return best;
}

// The variation a registered face takes for a request: a variable face's wght axis is set to the weight clamped to its declared range.
// Empty for a static face (nothing to set).
static NSDictionary *face_attributes(const zr_ct_member *m, const zr_ct_face *f, uint32_t weight) {
    if (!m->variable) return @{};
    uint32_t w = weight < f->weight_min ? f->weight_min : (weight > f->weight_max ? f->weight_max : weight);
    return @{ (__bridge NSString *)kCTFontVariationAttribute : @{ @(zr_ct_wght_tag) : @(w) } };
}

// Whether an installed family with this name exists (the same test as the system names of a list).
static int family_installed(CFStringRef name) {
    NSDictionary *query = @{(__bridge NSString *)kCTFontFamilyNameAttribute : (__bridge NSString *)name};
    CTFontDescriptorRef want = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)query);
    CTFontDescriptorRef got = want ? CTFontDescriptorCreateMatchingFontDescriptor(want, NULL) : NULL;
    if (want) CFRelease(want);
    if (got) CFRelease(got);
    return got != NULL;
}

// Whether an installed family has this name (UTF-8, ASCII case ignored by CoreText's match). Any thread. 1 yes, 0 no or not a valid string.
// Used by `zrowui_font_available`; the same test the system names of a family list go through.
int zr_ct_family_installed(const uint8_t *name, size_t len) {
    if (!name || len == 0) return 0;
    @autoreleasepool {
        CFStringRef s = CFStringCreateWithBytes(NULL, name, (CFIndex)len, kCFStringEncodingUTF8, false);
        if (!s) return 0;
        int ok = family_installed(s);
        CFRelease(s);
        return ok;
    }
}

// The serif generic (wire family 2): the first of these that is installed is the base when no name of the list is.
static const char *const zr_ct_serif_names[] = { "Times New Roman", "Times", "Georgia" };

// A face for a canonical, validated descriptor, retained for the caller. The first resolvable name is the primary: a registered face (its
// descriptor with the variation for the weight) or an installed family. Every later resolvable name is a cascade entry in order, a
// registered face's descriptor or a family's descriptor with the request's traits. The primary's descriptor holds the cascade list and
// the feature settings, so the face it creates has them all. With no resolvable name the base is the generic: the serif families above,
// or the system monospace face (a member of its family, chosen by weight and style; Menlo when the family lists none), or the system's UI
// face, whose bold and italic faces are selected by symbolic traits first (see below).
// A request for bold (weight 600 or more) that the face is not bold, or an italic it has no italic face for, is reported
// (ZR_CT_FALLBACK_BOLD, ZR_CT_FALLBACK_ITALIC) and the face is the regular one. NULL with *rc set: ZR_CT_FONT when no face results,
// ZR_CT_INVALID for a name Core Foundation refuses, ZR_CT_NOMEM.
static CTFontRef build_font(const zr_ct_font *d, uint32_t *fallback, int *rc) {
    uint32_t mask = 0;
    int have = 0;                       // a primary is chosen (a system name or a registered face)
    CFStringRef primary = NULL;         // the primary system family, when it is one
    CTFontDescriptorRef pdesc = NULL;   // the primary registered face's descriptor (variation applied), when it is one
    const zr_ct_face *pface = NULL;     // its declared face (style and weight range)
    CTFontRef base = NULL, f = NULL;
    NSMutableDictionary *attrs = nil;   // declared before any goto (ARC forbids jumping past an initialized object)
    NSDictionary *pvar = nil;           // the primary registered face's own variation (its wght for the weight), when it has one
    NSDictionary *traits = trait_attributes(d);
    const CGFloat dip = (CGFloat)d->size / (CGFloat)d->scale; // the point size the face is laid out at (optical size follows it)
    CFMutableArrayRef cascade = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    if (!cascade) {
        *rc = ZR_CT_NOMEM;
        return NULL;
    }
    for (size_t i = 0; i < d->nnames; i++) {
        const zr_ct_face *rf = (d->faces && i < d->nfaces && d->faces[i].face) ? &d->faces[i] : NULL;
        if (rf) {
            const zr_ct_face_obj *o = (const zr_ct_face_obj *)rf->face;
            const zr_ct_member *m = pick_member(o, rf, d->weight);
            NSDictionary *va = face_attributes(m, rf, d->weight);
            CTFontDescriptorRef rd = CTFontDescriptorCreateCopyWithAttributes(m->desc, (__bridge CFDictionaryRef)va);
            if (!rd) {
                *rc = ZR_CT_NOMEM;
                goto done;
            }
            if (!have) {
                pdesc = rd; // the reference moves to `pdesc`
                pface = rf;
                pvar = va[(__bridge NSString *)kCTFontVariationAttribute];
                have = 1;
                continue;
            }
            CFArrayAppendValue(cascade, rd);
            CFRelease(rd);
            continue;
        }
        CFStringRef name = CFStringCreateWithBytes(NULL, d->names[i].utf8, (CFIndex)d->names[i].len, kCFStringEncodingUTF8, false);
        if (!name) {
            *rc = ZR_CT_INVALID;
            goto done;
        }
        // Installed means the family matches by name: CTFontCreateWithName would substitute a face for a missing one.
        if (!family_installed(name)) {
            mask |= 1u << i;
            CFRelease(name);
            continue;
        }
        if (!have) {
            primary = name; // the reference moves to `primary`
            have = 1;
            continue;
        }
        NSMutableDictionary *entry = [NSMutableDictionary dictionaryWithObject:(__bridge NSString *)name forKey:(__bridge NSString *)kCTFontFamilyNameAttribute];
        if (traits.count > 0) entry[(__bridge NSString *)kCTFontTraitsAttribute] = traits;
        CTFontDescriptorRef cd = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)entry);
        CFRelease(name);
        if (!cd) {
            *rc = ZR_CT_FONT;
            goto done;
        }
        CFArrayAppendValue(cascade, cd);
        CFRelease(cd);
    }
    if (!have && d->family == 2) {
        for (size_t k = 0; k < sizeof zr_ct_serif_names / sizeof zr_ct_serif_names[0] && !primary; k++) {
            CFStringRef name = CFStringCreateWithCString(NULL, zr_ct_serif_names[k], kCFStringEncodingUTF8);
            if (!name) continue;
            if (family_installed(name)) primary = name;
            else CFRelease(name);
        }
    }
    // The monospace member of the system family, when no name resolves: the weight and style are its own, so no trait goes on top of it.
    if (!have && d->family == 1) base = monospaced_system_face(dip, d->weight, d->italic != 0);
    // One attribute descriptor for everything the face needs: the family and traits (system primary only; a registered face carries its
    // own identity and weight; a monospace member carries its own), the cascade list and the feature settings.
    attrs = [NSMutableDictionary dictionary];
    if (primary) attrs[(__bridge NSString *)kCTFontFamilyNameAttribute] = (__bridge NSString *)primary;
    if (traits.count > 0 && !pdesc && !base) attrs[(__bridge NSString *)kCTFontTraitsAttribute] = traits; // a registered face's weight is its variation
    if (CFArrayGetCount(cascade) > 0) attrs[(__bridge NSString *)kCTFontCascadeListAttribute] = (__bridge NSArray *)cascade;
    if (d->nfeatures > 0) {
        NSMutableArray *settings = [NSMutableArray arrayWithCapacity:d->nfeatures];
        for (size_t i = 0; i < d->nfeatures; i++) {
            NSString *tag = [[NSString alloc] initWithBytes:d->features[i].tag length:4 encoding:NSASCIIStringEncoding];
            if (!tag) {
                *rc = ZR_CT_INVALID;
                goto done;
            }
            [settings addObject:@{(__bridge NSString *)kCTFontOpenTypeFeatureTag : tag, (__bridge NSString *)kCTFontOpenTypeFeatureValue : @(d->features[i].value)}];
        }
        attrs[(__bridge NSString *)kCTFontFeatureSettingsAttribute] = settings;
    }
    // Text v24: the explicit coordinates on the primary face (a registered face's own wght merged under them: the attribute replaces the whole
    // variation of the descriptor it is copied onto). The system's fallback faces keep their own coordinates, as they keep their features.
    set_variation_attributes(attrs, d, pface, pvar);
    if (pdesc) {
        CTFontDescriptorRef fd = CTFontDescriptorCreateCopyWithAttributes(pdesc, (__bridge CFDictionaryRef)attrs);
        f = fd ? CTFontCreateWithFontDescriptor(fd, dip, NULL) : NULL;
        if (fd) CFRelease(fd);
        if (f) {
            if (d->italic == 1 && !pface->italic) mask |= ZR_CT_FALLBACK_ITALIC;
            if (d->weight >= 600 && pface->weight_max < 600) mask |= ZR_CT_FALLBACK_BOLD;
        }
    } else {
        CTFontDescriptorRef ad = attrs.count > 0 ? CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attrs) : NULL;
        if (primary) {
            f = ad ? CTFontCreateWithFontDescriptor(ad, dip, NULL) : NULL;
        } else {
            // No resolvable name: the monospace member (`base` above), else the system's UI face of the requested kind (fixed pitch for
            // the Menlo fallback). The UI face's bold and italic faces are its family's, selected by symbolic traits first; the weight and
            // feature attributes then go on that face (a face without the bold trait stays regular and is reported below). A member is
            // already the weight and style asked for: no trait is applied to it.
            const int member = base != NULL;
            if (!member) base = CTFontCreateUIFontForLanguage(d->family == 1 ? kCTFontUIFontUserFixedPitch : kCTFontUIFontSystem, dip, NULL);
            CTFontSymbolicTraits want = member ? 0 : (CTFontSymbolicTraits)((d->weight >= 600 ? kCTFontBoldTrait : 0) | (d->italic ? kCTFontItalicTrait : 0));
            CTFontRef styled = (base && want) ? CTFontCreateCopyWithSymbolicTraits(base, dip, NULL, want, want) : NULL;
            CTFontRef from = styled ? styled : base;
            if (from && ad) f = CTFontCreateCopyWithAttributes(from, dip, NULL, ad);
            else if (from) f = (CTFontRef)CFRetain(from);
            if (styled) CFRelease(styled);
        }
        if (ad) CFRelease(ad);
        if (f) {
            if (d->italic == 1 && !(CTFontGetSymbolicTraits(f) & kCTFontItalicTrait)) mask |= ZR_CT_FALLBACK_ITALIC; // upright, reported
            if (d->weight >= 600 && !face_is_bold(f)) mask |= ZR_CT_FALLBACK_BOLD; // regular, reported
        }
    }
    const CGFloat skew = (f && d->italic == 2 && (pdesc ? !pface->italic : !(CTFontGetSymbolicTraits(f) & kCTFontItalicTrait))) ? 0.24932800284318068 : 0;
    if (f && (d->scale != 1 || skew != 0)) {
        // CoreText font matrix CTM: the face is drawn and measured at `scale` device pixels per point, from its design at the point size.
        CGAffineTransform m = CGAffineTransformMake(d->scale, 0, skew * d->scale, d->scale, 0, 0);
        CTFontRef scaled = CTFontCreateCopyWithAttributes(f, dip, &m, NULL);
        CFRelease(f);
        f = scaled;
    }
    if (!f) {
        *rc = ZR_CT_FONT;
        goto done;
    }
    *fallback = mask;
    *rc = ZR_CT_OK;
done:
    if (base) CFRelease(base);
    if (primary) CFRelease(primary);
    if (pdesc) CFRelease(pdesc);
    CFRelease(cascade);
    if (*rc != ZR_CT_OK) {
        if (f) CFRelease(f);
        return NULL;
    }
    return f;
}

// The cache entry of a validated descriptor: from the cache, or built and cached (the least recently used entry is released when the
// cache is full). A registry change since the last lookup empties the cache first. NULL with *rc set. The entry stays valid until the
// next lookup that inserts, or an invalidation.
static font_entry *entry_for(zr_ct *c, const zr_ct_font *d, int *rc) {
    uint32_t now = atomic_load_explicit(&font_epoch, memory_order_acquire);
    if (now != c->seen_epoch) {
        drop_font_cache(c);
        c->seen_epoch = now;
    }
    zr_ct_font canon;
    zr_ct_feature features[ZR_CT_MAX_FEATURES];
    zr_ct_variation variations[ZR_CT_MAX_VARIATIONS];
    canonical_descriptor(d, &canon, features, variations);
    uint8_t key[ZR_CT_KEY_BYTES];
    size_t n = descriptor_key(&canon, key);
    c->cache_clock++;
    for (uint32_t i = 0; i < c->ncache; i++) {
        font_entry *e = &c->cache[i];
        if (e->keylen == n && memcmp(e->key, key, n) == 0) {
            e->used = c->cache_clock;
            *rc = ZR_CT_OK;
            return e;
        }
    }
    uint32_t fb = 0;
    CTFontRef f = build_font(&canon, &fb, rc);
    if (!f) return NULL;
    font_entry *slot;
    if (c->ncache < ZR_CT_MAX_CACHED_FONTS) {
        slot = &c->cache[c->ncache++];
    } else {
        slot = &c->cache[0];
        for (uint32_t i = 1; i < c->ncache; i++)
            if (c->cache[i].used < slot->used) slot = &c->cache[i];
        CFRelease(slot->font);
    }
    slot->keylen = (uint32_t)n;
    memcpy(slot->key, key, n);
    slot->font = f; // the build's reference is the cache's
    slot->serial = ++c->entry_serial;
    slot->fallback = fb;
    slot->used = c->cache_clock;
    slot->cell_ready = 0;
    *rc = ZR_CT_OK;
    return slot;
}

// The retained face of a validated descriptor (see entry_for). The caller releases its reference. NULL with *rc set.
static CTFontRef resolve_font(zr_ct *c, const zr_ct_font *d, uint32_t *fallback, int *rc) {
    font_entry *e = entry_for(c, d, rc);
    if (!e) return NULL;
    *fallback = e->fallback;
    return (CTFontRef)CFRetain(e->font);
}

// Ink envelope of a line: the union of the bounding boxes of its runs' fonts. A run with glyphs whose font
// reports a null, empty or nonfinite box leaves nothing known about its glyphs' ink, so the line's ink is unknown
// (-INFINITY/INFINITY: no culling); {0, 0} only for a line without glyphs.
typedef struct {
    CGRect box;
    int unknown;
} ink_acc;

static void ink_add(ink_acc *a, CGRect box) {
    if (!isfinite(box.origin.x) || !isfinite(box.origin.y) || !isfinite(box.size.width) || !isfinite(box.size.height) ||
        CGRectIsEmpty(box))
        a->unknown = 1;
    else
        a->box = CGRectUnion(a->box, box);
}

// Font boxes are y up from the baseline; the layout is y down, so `top` is -maxY and `bottom` is -minY, rounded outward.
static void ink_finish(const ink_acc *a, float *left, float *right, float *top, float *bottom) {
    if (a->unknown) {
        *left = *top = -INFINITY;
        *right = *bottom = INFINITY;
    } else if (CGRectIsNull(a->box)) {
        *left = *right = *top = *bottom = 0;
    } else {
        *left = (float)floor(CGRectGetMinX(a->box));
        *right = (float)ceil(CGRectGetMaxX(a->box));
        *top = (float)floor(-CGRectGetMaxY(a->box));
        *bottom = (float)ceil(-CGRectGetMinY(a->box));
    }
}

void zr_ct_ink_envelope(const double *boxes, size_t n, float *left, float *right, float *top, float *bottom) {
    ink_acc a = {.box = CGRectNull};
    for (size_t i = 0; i < n; i++) ink_add(&a, CGRectMake(boxes[4 * i], boxes[4 * i + 1], boxes[4 * i + 2], boxes[4 * i + 3]));
    ink_finish(&a, left, right, top, bottom);
}

// Appends a line; returns its height, or -1 font, -2 allocation, -3 glyph limit.
// The device scale of a run: CoreText reports its glyph positions in the font's unmatrixed space (the point size), while its advances,
// widths and metrics include the font matrix (zr_ct_font.scale). A device position is the position times the run font's matrix.
// Fallback runs carry the matrix of the font they fall back from, so every run of a shape has the same scale.
static CGFloat run_scale(CTRunRef run) {
    CFDictionaryRef attrs = CTRunGetAttributes(run);
    CTFontRef f = attrs ? (CTFontRef)CFDictionaryGetValue(attrs, kCTFontAttributeName) : NULL;
    return f ? CTFontGetMatrix(f).a : 1;
}

// The code point of the character at UTF-16 index i of text, a surrogate pair being one code point; 0 when there is none.
static uint32_t rune_at(CFStringRef text, CFIndex i) {
    CFIndex n = CFStringGetLength(text);
    if (i < 0 || i >= n) return 0;
    UniChar u = CFStringGetCharacterAtIndex(text, i);
    if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
        UniChar lo = CFStringGetCharacterAtIndex(text, i + 1);
        if (lo >= 0xDC00 && lo <= 0xDFFF) return 0x10000 + (((uint32_t)u - 0xD800) << 10) + ((uint32_t)lo - 0xDC00);
    }
    return u;
}

#ifdef ZR_CARET_PROBE
extern void zr_caret_probe_line(CTLineRef line, const zr_ct_glyph *glyphs, size_t count, const zr_ct_line *metrics);
#endif

// add_line's flag (never reported): the line's trailing spaces take room (white-space: break-spaces): in its width, and an RTL line's glyphs move right by
// them so they sit in the line's box (CoreText hangs them left of its origin).
#define LINE_KEEP_SPACES 0x100u

static int add_line(zr_ct *c, CTLineRef line, CFStringRef text, float *top, uint32_t glyph_limit, zr_ct_box_metrics *bm, float fixed, float x, uint32_t flags, bool fitted) {
    const int keep_spaces = (flags & LINE_KEEP_SPACES) != 0;
    flags &= ~LINE_KEEP_SPACES;
    CFIndex count = CTLineGetGlyphCount(line);
    // CoreText's line creation is indivisible; reject before our buffers or font registry grow.
    if (count < 0 || c->nglyphs > glyph_limit || (size_t)count > glyph_limit - c->nglyphs) return -3;
    CGFloat asc, desc, lead;
    double tw = CTLineGetTypographicBounds(line, &asc, &desc, &lead);
    double trailing = CTLineGetTrailingWhitespaceWidth(line);
    CFArrayRef runs = CTLineGetGlyphRuns(line); if (!(fixed > 0)) zr_ct_shifted_bounds(&c->shift, runs, &asc, &desc); // a natural box holds shifted runs
    float a, h;
    paragraph_line_box(bm, c->nlines, asc, desc, fixed, &a, &h);
    size_t first = c->nglyphs;
    ink_acc ink = {.box = CGRectNull};
    for (CFIndex r = 0; r < CFArrayGetCount(runs); r++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, r);
        CFIndex n = CTRunGetGlyphCount(run);
        if (n == 0) continue;
        CFDictionaryRef attrs = CTRunGetAttributes(run);
        CTFontRef f = (CTFontRef)CFDictionaryGetValue(attrs, kCTFontAttributeName);
        // Thickened text: every non-color face of the shape, the fallbacks included, is its own registry id.
        int thick = f && c->shape_thicken && !(CTFontGetSymbolicTraits(f) & kCTFontTraitColorGlyphs);
        uint32_t id = f ? font_id(c, f, thick) : UINT32_MAX;
        if (id == UINT32_MAX) return -1;
        if (!grow((void **)&c->glyphs, &c->cap_glyphs, c->nglyphs + (size_t)n, sizeof *c->glyphs)) return -2;
        CGGlyph *gl = malloc(sizeof(CGGlyph) * n);
        CGPoint *pos = malloc(sizeof(CGPoint) * n);
        CFIndex *idx = malloc(sizeof(CFIndex) * n);
        if (!gl || !pos || !idx) {
            free(gl);
            free(pos);
            free(idx);
            return -2;
        }
        CTRunGetGlyphs(run, CFRangeMake(0, 0), gl);
        CTRunGetPositions(run, CFRangeMake(0, 0), pos);
        const CGFloat run_k = run_scale(run);
        const CGFloat run_y_scale = CTFontGetMatrix(f).d, run_up = zr_ct_run_shift(&c->shift, attrs); // run_up: run-styles-v5 baseline shift
        // The font's own box encloses every glyph box zr_ct_raster sizes bitmaps from. O(1) per run: the union of the
        // run's glyph boxes cost more than typesetting the line (470 us for 8184 glyphs, M1 Pro).
        CGFloat min_y = 0, max_y = 0;
        CTRunGetStringIndices(run, CFRangeMake(0, 0), idx);
        NSNumber *attribute = [(__bridge NSDictionary *)attrs objectForKey:@"zrow.attribute"];
        BOOL synthetic = [(__bridge NSDictionary *)attrs objectForKey:@"zrow.synthetic"] != nil;
        if (c->want_visual_runs) {
            CFRange source = CTRunGetStringRange(run);
            CFIndex total = CFStringGetLength(text);
            if (source.location < 0 || source.length <= 0 || source.location > total || source.length > total - source.location || total > (CFIndex)UINT32_MAX) {
                free(gl); free(pos); free(idx);
                return -4;
            }
            if (!synthetic) for (CFIndex i = 0; i < n; i++) {
#ifdef ZR_TEST_HOOKS
                if (c->visual_invalid_index && i == 0) idx[i] = c->visual_invalid_index == 1 ? -1 : total;
#endif
                if (idx[i] < 0 || idx[i] >= total) {
                    free(gl); free(pos); free(idx);
                    return -4;
                }
            }
#ifdef ZR_TEST_HOOKS
            if (c->visual_fail_after > 0 && c->nvisual_runs >= (size_t)c->visual_fail_after) {
                free(gl); free(pos); free(idx);
                return -2;
            }
#endif
            int admission = visual_grow(c, (void **)&c->visual_runs, &c->cap_visual_runs, c->nvisual_runs, c->nvisual_runs + 1,
                                        sizeof *c->visual_runs, c->nglyphs + (size_t)n, 1);
            if (admission) {
                free(gl); free(pos); free(idx);
                return admission;
            }
            CTRunStatus status = CTRunGetStatus(run);
            double token_left = INFINITY, token_right = -INFINITY;
            if (synthetic) for (CFIndex i = 0; i < n; i++) {
                CGSize advance;
                CTRunGetAdvances(run, CFRangeMake(i, 1), &advance);
                double left = pos[i].x * run_k, right = left + advance.width;
                if (!isfinite(left) || !isfinite(right) || right < left) {
                    free(gl); free(pos); free(idx); return -4;
                }
                token_left = fmin(token_left, left);
                token_right = fmax(token_right, right);
            }
            c->visual_runs[c->nvisual_runs++] = (zr_ct_visual_run){
                .line = (uint32_t)c->nlines, .glyph_first = (uint32_t)c->nglyphs, .glyph_count = (uint32_t)n,
                .source_start = synthetic ? UINT32_MAX : (uint32_t)source.location,
                .source_end = synthetic ? UINT32_MAX : (uint32_t)(source.location + source.length),
                .flags = ((status & kCTRunStatusRightToLeft) ? ZR_CT_VISUAL_RTL : 0) |
                         (synthetic ? ZR_CT_VISUAL_SYNTHETIC : 0) |
                         ((status & kCTRunStatusNonMonotonic) ? ZR_CT_VISUAL_NONMONOTONIC : 0),
                .token_start = synthetic ? (uint32_t)source.location : 0,
                .token_end = synthetic ? (uint32_t)(source.location + source.length) : 0,
                .token_left = synthetic ? token_left : 0,
                .token_right = synthetic ? token_right : 0,
            };
        }
        for (CFIndex i = 0; i < n; i++) {
            CGSize advance = CGSizeZero;
            if (fitted || attribute || c->want_visual_runs || (c->want_glyph_meta && !synthetic)) CTRunGetAdvances(run, CFRangeMake(i, 1), &advance);
            CGFloat glyph_y_up = pos[i].y * run_y_scale + run_up;
            if (!isfinite(glyph_y_up) || !isfinite((float)glyph_y_up)) {
                free(gl); free(pos); free(idx);
                return -4;
            }
            min_y = fmin(min_y, glyph_y_up);
            max_y = fmax(max_y, glyph_y_up);
            // A truncation token's glyphs name no character of the text: UINT32_MAX.
            uint32_t cluster = !synthetic && idx[i] >= 0 && idx[i] < (CFIndex)UINT32_MAX ? (uint32_t)idx[i] : UINT32_MAX;
            // The rune is for decorations (skip-ink, whitespace at a line's ends): attributed runs and a plain shape that asks (zr_ct_want_glyph_meta).
            uint32_t rune = (attribute || c->want_glyph_meta) && cluster != UINT32_MAX ? rune_at(text, idx[i]) : 0;
            c->glyphs[c->nglyphs++] = (zr_ct_glyph){.glyph = gl[i], .font = id, .x = (float)(pos[i].x * run_k), .y = (float)-glyph_y_up, .cluster = cluster,
                .attribute = attribute.unsignedIntValue, .advance = (float)advance.width, .rune = rune};
        }
        CGRect font_box = CTFontGetBoundingBox(f);
        padding_run(bm, c->nlines, font_box, fixed > 0 ? 0 : run_up);
        ink_add(&ink, CGRectOffset(font_box, 0, min_y));
        if (max_y != min_y) ink_add(&ink, CGRectOffset(font_box, 0, max_y));
        free(gl);
        free(pos);
        free(idx);
    }
    if (keep_spaces && (flags & ZR_CT_LINE_RTL) && trailing > 0)
        for (size_t g = first; g < c->nglyphs; g++) c->glyphs[g].x += (float)trailing;
    if (!grow((void **)&c->lines, &c->cap_lines, c->nlines + 1, sizeof *c->lines)) return -2;
    float ink_left, ink_right, ink_top, ink_bottom;
    ink_finish(&ink, &ink_left, &ink_right, &ink_top, &ink_bottom);
    c->lines[c->nlines++] = (zr_ct_line){.first = (uint32_t)first, .count = (uint32_t)(c->nglyphs - first), .top = *top,
                                         .baseline = *top + a, .width = (float)(keep_spaces ? tw : tw - trailing), .height = h,
                                         .ink_left = ink_left, .ink_right = ink_right, .ink_top = ink_top, .ink_bottom = ink_bottom, .x = x, .flags = flags};
#ifdef ZR_CARET_PROBE
    zr_caret_probe_line(line, c->nglyphs == first ? NULL : c->glyphs + first, c->nglyphs - first, &c->lines[c->nlines - 1]);
#endif
    *top += h;
    return (int)h;
}

static int build_caret(zr_ct *c, NSString *s, const zr_ct_pos *pos, size_t npos, const zr_ct_para *paras, size_t npara);

// Foundation consumes an initial UTF-8 BOM; a sentinel makes it ordinary text without changing later offsets.
static NSString *decode_text(const char *utf8, size_t len) {
    if (len >= 3 && memcmp(utf8, "\xef\xbb\xbf", 3) == 0) {
        NSMutableData *bytes = [NSMutableData dataWithBytes:" " length:1];
        [bytes appendBytes:utf8 length:len];
        NSString *s = [[NSString alloc] initWithData:bytes encoding:NSUTF8StringEncoding];
        return s ? [s substringFromIndex:1] : nil;
    }
    return [[NSString alloc] initWithBytes:utf8 length:len encoding:NSUTF8StringEncoding];
}

static int word_space(unichar ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }

// UTF-16 length of the grapheme (composed character sequence) starting at `at`, at least 1 for a nonempty string.
static CFIndex grapheme_length(NSString *s, CFIndex at) {
    NSRange r = [s rangeOfComposedCharacterSequenceAtIndex:(NSUInteger)at];
    return r.length > 0 ? (CFIndex)r.length : 1;
}

// The face of a styled range: the base descriptor with the range's size, weight and italic overrides, its own features (ZR_CT_RUN_VARIANT) and its
// own family (mask 1, text-styles S4b: a FONT_FAMILY handle the Zig side resolved into `run_fonts`: the family's generic, names and registered faces,
// replacing the base's). The base's thickening, letter spacing and italic (unless the range sets it) stay. False for run fonts that do not describe
// the range (absent, or a range outside their arrays).
static int run_descriptor(const zr_ct_font *base, const zr_ct_attribute *a, size_t ai, float attribute_scale, const zr_ct_run_fonts *run_fonts, zr_ct_font *out) {
    *out = *base;
    if (a->mask & 2) out->size = a->size * attribute_scale;
    if (a->mask & 4) out->weight = a->weight;
    if (a->mask & 8) out->italic = a->italic;
    if (!(a->mask & (1u | ZR_CT_RUN_VARIANT | ZR_CT_RUN_FEATURES | ZR_CT_RUN_VARIATIONS))) return 1;
    if (!run_fonts || !run_fonts->fonts) return 0;
    const zr_ct_run_font *f = &run_fonts->fonts[ai]; if ((a->mask & ZR_CT_RUN_VARIATIONS) && !zr_ct_run_variations(f, run_fonts, &out->variations, &out->nvariations)) return 0;
    if (a->mask & (ZR_CT_RUN_VARIANT | ZR_CT_RUN_FEATURES)) { // the run's own fontVariant or features replace the base's (the Zig side expanded them)
        if (f->features_first > run_fonts->nfeatures || f->features_count > run_fonts->nfeatures - f->features_first || f->features_count > ZR_CT_MAX_FEATURES) return 0;
        if (f->features_count && !run_fonts->features) return 0;
        out->features = run_fonts->features + f->features_first;
        out->nfeatures = f->features_count;
    }
    if (a->mask & 1) {
        if (f->generic > 2 || f->names_first > run_fonts->nnames || f->names_count > run_fonts->nnames - f->names_first || f->names_count > ZR_CT_MAX_NAMES) return 0;
        if (f->names_count && !run_fonts->names) return 0;
        out->family = f->generic;
        out->names = f->names_count ? run_fonts->names + f->names_first : NULL;
        out->nnames = f->names_count;
        out->faces = run_fonts->faces && f->names_count ? run_fonts->faces + f->names_first : NULL;
        out->nfaces = run_fonts->faces ? f->names_count : 0;
        out->faces_epoch = run_fonts->faces_epoch;
    }
    return 1;
}

// An inline object (docs/decisions/text-atoms.md): a text field's atom is one U+FFFC whose advance the field reserves. A CTRunDelegate gives
// the character that width, with the base face's ascent and descent so the line box is the text's own.
typedef struct {
    CGFloat ascent, descent, width;
} zr_ct_box;
static void box_dealloc(void *ref) { free(ref); }
static CGFloat box_ascent(void *ref) { return ((zr_ct_box *)ref)->ascent; }
static CGFloat box_descent(void *ref) { return ((zr_ct_box *)ref)->descent; }
static CGFloat box_width(void *ref) { return ((zr_ct_box *)ref)->width; }

// Marks [range) as an inline object `width` points wide (already scaled). False when the delegate cannot be made.
static int add_inline_object(NSMutableAttributedString *as, NSRange range, CTFontRef font, CGFloat width) {
    zr_ct_box *box = malloc(sizeof *box);
    if (!box) return 0;
    *box = (zr_ct_box){.ascent = CTFontGetAscent(font), .descent = CTFontGetDescent(font), .width = width};
    CTRunDelegateCallbacks cb = {.version = kCTRunDelegateCurrentVersion, .dealloc = box_dealloc, .getAscent = box_ascent,
                                 .getDescent = box_descent, .getWidth = box_width};
    CTRunDelegateRef d = CTRunDelegateCreate(&cb, box);
    if (!d) {
        free(box);
        return 0;
    }
    [as addAttribute:(__bridge NSString *)kCTRunDelegateAttributeName value:(__bridge id)d range:range];
    CFRelease(d);
    return 1;
}

typedef struct {
    size_t edges, lines;
    int available;
} edge_build;

static void edge_clear(zr_ct *c) {
    if (!c) return;
    free(c->edges); c->edges = NULL;
    free(c->edge_lines); c->edge_lines = NULL;
}

#ifdef ZR_TEST_HOOKS
void zr_ct_test_visual(zr_ct *c, int invalid_index, int fail_after) {
    if (!c) return;
    c->visual_invalid_index = invalid_index;
    c->visual_fail_after = fail_after;
}

void zr_ct_test_visual_allocation(zr_ct *c, int kind) {
    if (c) c->visual_fail_allocation = kind;
}

void zr_ct_test_visual_observer(zr_ct *c, void (*observer)(const void *, size_t, void *), void *user) {
    if (!c) return;
    c->visual_observer = observer;
    c->visual_observer_user = user;
}

void zr_ct_test_edges(zr_ct *c, int fail_allocation, zr_ct_edge_observer observer, void *user) {
    if (!c) return;
    c->edge_fail_allocation = fail_allocation;
    c->edge_observer = observer;
    c->edge_observer_user = user;
}

void zr_ct_test_edge_range(zr_ct *c, int mode) {
    if (c) c->edge_range_failure = mode;
}

void zr_ct_test_truncation_failure(zr_ct *c, int fail) {
    if (c) c->edge_fail_truncation = fail;
}
#endif

static void edge_line(zr_ct *c, edge_build *b, CTLineRef line, CFIndex text_length) {
    if (!b || !b->available) return;
    if (b->lines == ZR_CT_EDGE_LINE_LIMIT) { b->available = 0; return; }
    CFRange range = CTLineGetStringRange(line);
#ifdef ZR_TEST_HOOKS
    if (b->lines == 0) switch (c->edge_range_failure) {
        case 1: range.location = -1; break;
        case 2: range.length = -1; break;
        case 3: range.location = text_length + 1; break;
        case 4: range.length = text_length + 1; break;
        case 5: range.location = LONG_MAX; range.length = LONG_MAX; break;
    }
#endif
    if (text_length < 0 || range.location < 0 || range.length < 0 ||
        range.location > text_length || range.length > text_length - range.location) {
        b->available = 0; return;
    }
    const size_t first = b->edges;
    __block size_t count = b->edges;
    __block int valid = 1;
    CTLineEnumerateCaretOffsets(line, ^(double offset, CFIndex index, bool leading, bool *stop) {
        if (count == ZR_CT_EDGE_LIMIT || !isfinite(offset) || index < 0 || index > text_length) {
            valid = 0; *stop = true; return;
        }
        c->edges[count++] = (zr_ct_edge){ .offset = offset, .char_index = (int64_t)index, .leading = leading };
    });
    if (!valid) { b->available = 0; return; }
    c->edge_lines[b->lines] = (zr_ct_edge_line){ .first = (uint32_t)first, .count = (uint32_t)(count - first),
        .utf16_start = (int64_t)range.location, .utf16_length = (int64_t)range.length };
#ifdef ZR_TEST_HOOKS
    if (c->edge_observer) c->edge_observer(line, b->lines, c->edge_observer_user);
#endif
    b->edges = count;
    b->lines++;
}

// Records raw observations for one line of the ordinary shape. These are not grapheme cells or resolved bidi affinities.
static int visual_edge_line(zr_ct *c, CTLineRef line, CFIndex source_start, CFIndex source_end, CFIndex text_length, uint32_t flags) {
    if (!c->want_visual_runs) return 0;
    if (source_start < 0 || source_end < source_start || source_end > text_length || text_length > (CFIndex)UINT32_MAX ||
        c->nvisual_edges > UINT32_MAX || c->nvisual_edge_lines > UINT32_MAX) return -4;
    const size_t first = c->nvisual_edges;
    __block int failure = 0;
    if (line) CTLineEnumerateCaretOffsets(line, ^(double offset, CFIndex index, bool leading, bool *stop) {
        // -1 is preserved as a raw unavailable source index; it does not identify a synthetic token.
        if (!isfinite(offset) || index < -1 || index > text_length || c->nvisual_edges == UINT32_MAX) {
            failure = -4; *stop = true; return;
        }
        int admission = visual_grow(c, (void **)&c->visual_edges, &c->cap_visual_edges, c->nvisual_edges, c->nvisual_edges + 1,
                                    sizeof *c->visual_edges, c->nglyphs, 2);
        if (admission) { failure = admission; *stop = true; return; }
        c->visual_edges[c->nvisual_edges++] = (zr_ct_edge){ .offset = offset, .char_index = (int64_t)index, .leading = leading };
    });
    if (failure) return failure;
    int admission = visual_grow(c, (void **)&c->visual_edge_lines, &c->cap_visual_edge_lines, c->nvisual_edge_lines, c->nvisual_edge_lines + 1,
                                sizeof *c->visual_edge_lines, c->nglyphs, 3);
    if (admission) return admission;
    c->visual_edge_lines[c->nvisual_edge_lines++] = (zr_ct_visual_edge_line){ .first = (uint32_t)first,
        .count = (uint32_t)(c->nvisual_edges - first), .source_start = (uint32_t)source_start,
        .source_end = (uint32_t)source_end, .flags = flags };
#ifdef ZR_TEST_HOOKS
    if (line && c->visual_observer) c->visual_observer(line, c->nvisual_edge_lines - 1, c->visual_observer_user);
#endif
    return 0;
}

// Appends the UTF-16 range of `line` to the ranges of the shape in progress. The ranges must tile [0, text_length) in line order: a
// line whose range is out of the text or does not start where the previous one ended is a refusal, never a wrong answer.
// 1 stored, 0 out of memory, -1 the range is not a valid continuation.
static int push_range(zr_ct *c, CTLineRef line, CFIndex text_length) {
    CFRange r = CTLineGetStringRange(line);
    CFIndex expected = c->nranges ? (CFIndex)c->ranges[c->nranges - 1].end : 0;
    if (r.location < 0 || r.length < 0 || r.location != expected || r.length > text_length - r.location || text_length > (CFIndex)UINT32_MAX) return -1;
    if (!grow((void **)&c->ranges, &c->cap_ranges, c->nranges + 1, sizeof *c->ranges)) return 0;
    c->ranges[c->nranges++] = (zr_ct_range){.start = (uint32_t)r.location, .end = (uint32_t)(r.location + r.length)};
    return 1;
}

// The typesetter and string zr_ct_measure retained for these exact text bytes and descriptor (see "Size-only measures"), or 0 (both NULL).
static int measure_typesetter(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *fd, CTTypesetterRef *ts, CFStringRef *str);
#include "coretext_ellipsis.h"

#include "coretext_icons.h"

static int shape_impl(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *fd, float max_width, float line_height,
                      uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_glyph **glyphs, size_t *nglyphs,
                      const zr_ct_line **lines, size_t *nlines, float *width, float *height, uint32_t *fallback_out, int caret,
                      const zr_ct_pos *pos, size_t npos, const zr_ct_para *paras, size_t npara,
                      const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale, int min_content, edge_build *edges) {
    if (c) c->visual_runs_ready = 0;
    if (!c || !fd || (npara && !paras) || (len && !utf8) || !glyphs || !nglyphs || !lines || !nlines || !width || !height || !fallback_out)
        return ZR_CT_INVALID;
    if (!isfinite(line_height) || line_height < 0) return ZR_CT_INVALID;
    if (ellipsis < 0 || ellipsis > 3) return ZR_CT_INVALID; // 0 none, 1 end, 2 start (head), 3 middle
    int drc = validate_descriptor(fd);
    if (drc != ZR_CT_OK) return drc;
    c->shape_thicken = fd->thicken; c->shift = (zr_ct_shift){.attrs = attributes, .n = attributes ? nattributes : 0, .scale = attribute_scale, .base_size = fd->size};
    *fallback_out = 0;
    c->nglyphs = 0;
    c->nlines = 0;
    c->nvisual_runs = 0;
    c->nvisual_edges = 0;
    c->nvisual_edge_lines = 0;
    drop_kept(c);
    c->nstops = 0;
    c->nclines_caret = 0;
    c->nranges = 0;
    *glyphs = c->glyphs;
    *lines = c->lines;
    *nglyphs = 0;
    *nlines = 0;
    *width = 0;
    *height = 0;
    if (len == 0) {
        if (edges) edges->available = 0;
        // Empty text is one empty line, plain and caret shapes alike: the primary face's box, or the pitch.
        @autoreleasepool {
            int frc = ZR_CT_OK;
            CTFontRef font = resolve_font(c, fd, fallback_out, &frc);
            if (!font) return frc;
            zr_ct_box_metrics bm = font_box_metrics(font, c->para.flags);
            float box_a, box_h;
            paragraph_line_box(&bm, 0, bm.a0, bm.d0, line_height, &box_a, &box_h);
            CFRelease(font);
            if (!grow((void **)&c->lines, &c->cap_lines, 1, sizeof *c->lines) ||
                !grow((void **)&c->clines, &c->cap_clines, 1, sizeof *c->clines) ||
                !grow((void **)&c->stops, &c->cap_stops, 1, sizeof *c->stops)) return ZR_CT_NOMEM;
            c->lines[0] = (zr_ct_line){.baseline = box_a, .height = box_h, .x = isfinite(c->para.indent) ? c->para.indent : 0, .flags = npara && paras[0].rtl ? ZR_CT_LINE_RTL : 0};
            trim_lines(c->lines, 1, c->para.flags, bm, &box_h);
            if (c->want_ranges) {
                if (!grow((void **)&c->ranges, &c->cap_ranges, 1, sizeof *c->ranges)) return ZR_CT_NOMEM;
                c->ranges[c->nranges++] = (zr_ct_range){0};
            }
            c->clines[0] = (zr_ct_cline){.count = 1};
            c->stops[0] = (zr_ct_stop){0};
            c->nlines = c->nclines_caret = c->nstops = 1;
            int visual = visual_edge_line(c, NULL, 0, 0, 0, ZR_CT_VISUAL_LINE_EMPTY);
            if (visual) return visual == -3 ? ZR_CT_TOO_BIG : (visual == -2 ? ZR_CT_NOMEM : ZR_CT_FAILED);
            *lines = c->lines;
            *nlines = 1;
            *height = box_h;
            return ZR_CT_OK;
        }
    }
    int rc = ZR_CT_OK;
    @autoreleasepool {
        // Plain text (no styled ranges, not min-content) builds exactly the attributed string zr_ct_measure builds: the face, the font's letter
        // spacing and the paragraph directions, which are a function of the text. A typesetter that a measure of the same text and descriptor
        // retained is therefore this shape's own, and is taken instead of typesetting the text again (the layout measures a label, then paint
        // shapes it: one typesetter, not two). Resolved after the face, so a font change has emptied the retained typesetters first.
        int frc = ZR_CT_OK;
        CTFontRef font = resolve_font(c, fd, fallback_out, &frc);
        CTTypesetterRef kept_ts = NULL;
        CFStringRef kept_str = NULL;
        // Not under a tab size or a forced direction of its own: those change the attributed string a measure built (`paragraph_styles`).
        if (font && nattributes == 0 && !min_content && c->para.tab_size == 8 && !(c->para.flags & ZR_CT_PARA_FORCED_DIRECTION)) measure_typesetter(c, utf8, len, fd, &kept_ts, &kept_str);
        NSString *s = kept_str ? (__bridge NSString *)kept_str : decode_text(utf8, len);
        if (!s) {
            rc = ZR_CT_INVALID;
            if (font) CFRelease(font);
        } else {
            if (!font) {
                rc = frc;
            } else {
                NSDictionary *attrs = @{(__bridge NSString *)kCTFontAttributeName : (__bridge id)font};
                // The base direction of every paragraph is the caller's, not CoreText's guess.
                NSMutableAttributedString *as = kept_ts ? nil : [[NSMutableAttributedString alloc] initWithString:s attributes:attrs];
                CFIndex total_chars = (CFIndex)s.length;
                // The font's letter spacing goes on the whole string first; a run with its own spacing (mask 128) replaces it below.
                if (as && fd->letter_spacing != 0) [as addAttribute:(__bridge NSString *)kCTKernAttributeName value:@(fd->letter_spacing) range:NSMakeRange(0, (NSUInteger)total_chars)];
                // Apply ranges before creating ONE typesetter: line breaks, fallback and bidi see the whole string.
                uint32_t previous = 0;
                if (nattributes > 2048 || (nattributes && !attributes) || !isfinite(attribute_scale) || attribute_scale <= 0) rc = ZR_CT_INVALID;
                uint32_t run_fallback = 0; // a range's face reports nothing: the base descriptor's report is the shape's
                for (size_t ai = 0; ai < nattributes && rc == ZR_CT_OK; ai++) {
                    const zr_ct_attribute *a = &attributes[ai];
                    if (a->start < previous || a->start >= a->end || a->end > s.length || a->mask == 0 || (a->mask & ~ZR_CT_RUN_MASK_ALL)) { rc = ZR_CT_INVALID; break; } // (2048, an inline object, is checked below) the paint-only bits are the header's (zr_ct_attribute)
                    previous = a->end;
                    NSRange range = NSMakeRange(a->start, a->end - a->start);
                    if (a->mask & 2048u) { // an inline object: one cluster, `spacing` points of advance, nothing else set
                        if (a->mask != (2048u | 128u) || a->end - a->start < 1 || !isfinite(a->spacing) || a->spacing < 0) { rc = ZR_CT_INVALID; break; }
                        // The first character of the cluster (the U+FFFC) takes the width. The combining marks that joined it must draw and advance nothing, and
                        // CoreText would shape a mark of its own (a Devanagari vowel sign has an advance) whatever delegate it is given, so they are replaced, unit
                        // for unit, by U+2060 WORD JOINER: no glyph, no advance, no line break between the box and the rest of its cluster. The string the caller
                        // indexes (clusters, runes, caret stops) is the original; only the typesetter's copy changes.
                        if (range.length > 1) {
                            NSMutableString *joiners = [NSMutableString stringWithCapacity:range.length - 1];
                            for (NSUInteger u = 1; u < range.length; u++) [joiners appendString:@"\u2060"];
                            [as replaceCharactersInRange:NSMakeRange(range.location + 1, range.length - 1) withString:joiners];
                        }
                        if (!add_inline_object(as, NSMakeRange(range.location, 1), font, a->spacing * attribute_scale)) { rc = ZR_CT_NOMEM; break; }
                        [as addAttribute:@"zrow.attribute" value:@(ai + 1) range:range];
                        continue;
                    }
                    if (!isfinite(a->spacing) || a->italic > 2 || !zr_ct_shift_note(&c->shift, a)) { rc = ZR_CT_INVALID; break; } // (shift: coretext_shift.h)
                    zr_ct_font rd;
                    if (!run_descriptor(fd, a, ai, attribute_scale, run_fonts, &rd) || !isfinite(rd.size) || rd.size <= 0) { rc = ZR_CT_INVALID; break; }
                    int vrc = validate_descriptor(&rd); // the run's names and faces are the Zig side's, checked as a base descriptor's
                    if (vrc != ZR_CT_OK) { rc = vrc; break; }
                    int frc = ZR_CT_OK;
                    CTFontRef f = resolve_font(c, &rd, &run_fallback, &frc);
                    if (!f) { rc = frc; break; }
                    [as addAttribute:(__bridge NSString *)kCTFontAttributeName value:(__bridge id)f range:range];
                    CFRelease(f);
                    [as addAttribute:@"zrow.attribute" value:@(ai + 1) range:range];
                    if (a->mask & 128) {
                        float sp = (a->mask & ZR_CT_RUN_LETTER_SPACING_EM) ? a->spacing * rd.size : a->spacing * attribute_scale;
                        // Explicit zero kern disables the face's pair kerning. Resetting spacing must restore it.
                        if (sp == 0) [as removeAttribute:(__bridge NSString *)kCTKernAttributeName range:range];
                        else [as addAttribute:(__bridge NSString *)kCTKernAttributeName value:@(sp) range:range];
                    }
                }
                if (rc == ZR_CT_OK) rc = paragraph_styles(c->style_ltr, c->style_rtl, as, s, memchr(utf8, '\t', len) != NULL, font, fd->letter_spacing, c->para.tab_size, paras, npara);
                // The paragraph options (zr_ct_set_paragraph): an indent and a tab size the engine takes, opportunities for exactly this text.
                if (rc == ZR_CT_OK && (!isfinite(c->para.indent) || c->para.tab_size > 32 || (c->para.breaks && c->para.nbreaks != (size_t)total_chars + 1))) rc = ZR_CT_INVALID;
                if (rc != ZR_CT_OK) {
                    CFRelease(font);
                    if (kept_ts) CFRelease(kept_ts);
                    if (kept_str) CFRelease(kept_str);
                    *glyphs = c->glyphs;
                    *lines = c->lines;
                    return rc;
                }
                zr_ct_box_metrics bm = font_box_metrics(font, c->para.flags);
                CTTypesetterRef ts = kept_ts;
                if (!ts) {
                    ts = CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)as);
                    c->typesetters++;
                }
                if (!ts) rc = ZR_CT_FAILED;
                if (ts && nattributes) {
                    NSMutableAttributedString *adjusted = nil;
                    rc = icon_directions(ts, as, s, attributes, nattributes, &adjusted);
                    if (rc == ZR_CT_OK && adjusted) {
                        CFRelease(ts);
                        as = adjusted;
                        ts = CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)as);
                        c->typesetters++;
                        if (!ts) rc = ZR_CT_FAILED;
                    }
                }
                CFIndex total = (CFIndex)s.length, start = 0;
                // A line limit with an ellipsis truncates to the box whatever its width (A7, CONTRACT "Text truncation"): a width of 0 or less is then a box
                // with no room, not "never wrap", so a zero-wide box cuts its text to what fits of the token instead of laying out every glyph.
                bool boxed = max_width > 0 || (ellipsis && max_lines && !min_content);
                float box_w = max_width > 0 ? max_width : 0;
                float top = 0, wrap = boxed ? box_w : 1e9f, maxw = 0;
                size_t para_i = 0; // the paragraph of the line's start (its direction)
                float para_wrap = wrap; // the wrap the current paragraph breaks at (`paragraph_wrap`)
                bool fitted = false;
                while (start < total && rc == ZR_CT_OK) {
                    if (min_content) {
                        while (start < total && word_space([s characterAtIndex:start])) start++;
                        if (start == total) break;
                    }
                    bool last = !min_content && max_lines && c->nlines + 1 == max_lines;
                    CFIndex n = 0;
                    float line_wrap = wrap;
                    bool para_first = true;
                    if (min_content) {
                        n = min_content_length(&c->para, s, start, total);
                    } else {
                        // A paragraph's first line (start of text, or after a hard break) breaks at the wrap less the paragraph indent (text-paragraph); every
                        // line that continues it at the wrap less the hanging indent. A wrap not wider than an indent leaves one grapheme a line. Balance and
                        // pretty choose the paragraph's own wrap when it starts (`paragraph_wrap`).
                        para_first = start == 0 || hard_terminator([s characterAtIndex:start - 1]);
                        if (para_first) para_wrap = max_width > 0 && !(ellipsis && max_lines) && (c->para.flags & (ZR_CT_PARA_BALANCE | ZR_CT_PARA_PRETTY)) ? (float)paragraph_wrap(&c->para, c->wrap_indent, ts, s, start, block_end(s, start, total), total, wrap) : wrap;
                        // Where the line breaks (the paragraph's wrap), and its room (the real wrap's: justification and truncation).
                        const float break_wrap = max_width > 0 ? (float)line_wrap_of(&c->para, c->wrap_indent, para_wrap, para_first) : wrap;
                        if (max_width > 0) line_wrap = (float)line_wrap_of(&c->para, c->wrap_indent, wrap, para_first);
                        n = break_wrap > 0 ? next_break(&c->para, ts, s, start, total, break_wrap) : 0;
                    }
                    // Nothing fits: the line takes one whole grapheme, never one UTF-16 unit (half of an astral pair).
                    if (n <= 0) n = grapheme_length(s, start);
                    // Even a forced cluster break must move the marker to the
                    // next line, or take its first grapheme on an empty line.
                    if (nattributes && start + n < total && [s characterAtIndex:start + n - 1] == 0xfffc) {
                        const zr_ct_attribute *icon = icon_before(attributes, nattributes, start + n);
                        if (icon && !hard_terminator([s characterAtIndex:start + n])) {
                            if (icon->start > start) n = icon->start - start;
                            else n += grapheme_length(s, start + n);
                        }
                    }
                    CFIndex visual_source_end = start + n;
                    CTLineRef line = NULL;
                    bool truncated = false;
                    bool more = start + n < total;
                    if (last && !more && ellipsis && boxed) {
                        // The last line holds all the text left but may still be wider than the box: one grapheme wider than it (a forced break),
                        // or any text in a zero-wide box. It is cut like a longer remainder (A7: a truncating text never paints past its box).
                        line = CTTypesetterCreateLine(ts, CFRangeMake(start, n));
                        if (line && CTLineGetTypographicBounds(line, NULL, NULL, NULL) - CTLineGetTrailingWhitespaceWidth(line) > line_wrap + 1e-3) {
                            CFRelease(line);
                            line = NULL;
                            more = true;
                        }
                    }
                    if (line) {
                        // the last line fits: kept as it is
                    } else if (last && more && ellipsis && boxed) {
                        // Truncate the whole remainder to the width with an ellipsis at its end, start or middle (React Native's ellipsizeMode tail, head,
                        // middle). CoreText cuts between glyph clusters and gives the token's run the string range of the text it stands for. The width is
                        // the line's own (a continuation line is narrowed by the hanging indent).
                        CTLineTruncationType type = ellipsis == 2 ? kCTLineTruncationStart : ellipsis == 3 ? kCTLineTruncationMiddle : kCTLineTruncationEnd;
                        CTLineRef rest = CTTypesetterCreateLine(ts, CFRangeMake(start, total - start));
                        NSMutableDictionary *token_attrs = [attrs mutableCopy];
                        token_attrs[@"zrow.synthetic"] = @YES;
                        CTLineRef token = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:@"…" attributes:token_attrs]);
#ifdef ZR_TEST_HOOKS
                        if (!c->edge_fail_truncation)
#endif
                            if (rest && token) {
                                line = CTLineCreateTruncatedLine(rest, line_wrap, type, token);
                                if (line) line = keep_cut_spaces(c, line, token, type, line_wrap, as, s, start, font, fd->letter_spacing, paras, npara);
                                // Neither side of the token may split an icon
                                // from its first grapheme. Bound retries for
                                // middle cuts that redistribute space.
                                if (line && nattributes) {
                                    double budget = line_wrap;
                                    for (int attempt = 0; line; attempt++) {
                                        CFIndex a, b;
                                        if (!token_range(line, &a, &b)) break;
                                        const zr_ct_attribute *prefix = a > start ? icon_before(attributes, nattributes, a) : NULL;
                                        const zr_ct_attribute *suffix = b < total ? icon_before(attributes, nattributes, b) : NULL;
                                        if (!prefix && !suffix) break;
                                        // Drop the marker on the left or force
                                        // one fewer kept cluster on the right.
                                        double shrink = prefix ? prefix->spacing * attribute_scale : 0;
                                        budget = fmin(budget, CTLineGetTypographicBounds(line, NULL, NULL, NULL)) - fmax(0.01, shrink);
                                        CFRelease(line);
                                        line = attempt < 2 && budget > 0 ? CTLineCreateTruncatedLine(rest, budget, type, token) : NULL;
                                    }
                                }
                                if (line && (c->para.flags & ZR_CT_PARA_FIT_ELLIPSIS) && max_lines == 1 && !nattributes &&
                                    npara <= 1 && !(npara && paras[0].rtl))
                                    line = fit_cut(c, line, rest, token, type, line_wrap, as, s, font, fd->letter_spacing, paras, npara, &fitted);
                                // CoreText answers NULL exactly when the width cannot hold the token (a box narrower than "…", or zero wide). The line is
                                // then the token alone, standing for all the text left, and the painter clips it to the box: what fits of the token, never
                                // the untruncated text (A7). Asking at the token's own width gives the same token run (synthetic, with the source range)
                                // as any other cut.
                                if (!line) line = CTLineCreateTruncatedLine(rest, (double)CTLineGetTypographicBounds(token, NULL, NULL, NULL) + 1e-3, type, token);
                            }
                        truncated = line != NULL;
                        if (truncated) visual_source_end = total;
                        // Only a failing CoreText (or the test hook) gets here: the line as broken, which the painter clips to the box.
                        if (!line) line = CTTypesetterCreateLine(ts, CFRangeMake(start, n));
                        if (rest) CFRelease(rest);
                        if (token) CFRelease(token);
                        n = total - start; // the truncated line stands for everything left
                    } else {
                        line = CTTypesetterCreateLine(ts, CFRangeMake(start, n));
                        // Justify a line ending in a soft break (its paragraph goes on) to its room (`justified_line`).
                        if (line && (c->para.flags & ZR_CT_PARA_JUSTIFY) && max_width > 0 && !min_content && more && !hard_terminator([s characterAtIndex:start + n - 1]))
                            line = justified_line(line, line_wrap);
                    }
                    if (!line) {
                        rc = ZR_CT_FAILED;
                        break;
                    }
                    while (para_i + 1 < npara && (CFIndex)paras[para_i + 1].utf16 <= start) para_i++;
                    const float line_x = para_first && !min_content ? c->para.indent : 0; // the paragraph indent (`zr_ct_line.x`)
                    const uint32_t line_flags = (npara && paras[para_i].rtl ? ZR_CT_LINE_RTL : 0) | ((c->para.flags & ZR_CT_PARA_BREAK_SPACES) ? LINE_KEEP_SPACES : 0);
                    int h = add_line(c, line, (__bridge CFStringRef)s, &top, glyph_limit, &bm, line_height, line_x, line_flags, fitted);
                    if (h >= 0 && c->want_visual_runs) {
                        bool hard_break = !truncated && visual_source_end > start &&
                            ([s characterAtIndex:visual_source_end - 1] == '\n' || [s characterAtIndex:visual_source_end - 1] == '\r');
                        uint32_t flags = (truncated ? ZR_CT_VISUAL_LINE_TRUNCATED : 0) | (hard_break ? ZR_CT_VISUAL_LINE_HARD_BREAK : 0);
                        int vr = visual_edge_line(c, line, start, visual_source_end, total, flags);
                        if (vr) h = vr;
                    }
                    if (h >= 0 && c->want_ranges) {
                        int pr = push_range(c, line, total);
                        if (pr == 0) h = -2;
                        else if (pr < 0) h = -4;
                    }
                    if (h >= 0 && caret) {
                        // Keep the line (with its start and whether it ends in the ellipsis) for the caret stops.
                        if (grow((void **)&c->kept, &c->cap_kept, c->nkept + 1, sizeof *c->kept)) {
                            c->kept[c->nkept++] = (kept_line){.line = (CTLineRef)CFRetain(line), .start = start, .truncated = truncated};
                        } else {
                            h = -2;
                        }
                    }
                    if (h >= 0 && edges && edges->available) {
                        if (last && more) edges->available = 0;
                        else edge_line(c, edges, line, total);
                    }
                    CFRelease(line);
                    if (h < 0) {
                        rc = h == -3 ? ZR_CT_TOO_BIG : (h == -2 ? ZR_CT_NOMEM : (h == -4 ? ZR_CT_FAILED : ZR_CT_FONT));
                        break;
                    }
                    maxw = fmaxf(maxw, c->lines[c->nlines - 1].x + c->lines[c->nlines - 1].width);
                    start += n;
                    if (last) break;
                }
                if (ts) CFRelease(ts);
                if (rc == ZR_CT_OK) {
                    // A trailing hard newline starts one more, empty line.
                    unichar lastch = [s characterAtIndex:total - 1];
                    if (!min_content && (lastch == '\n' || lastch == '\r') && !(max_lines && c->nlines >= max_lines)) {
                        if (edges) edges->available = 0;
                        float empty_a, empty_h;
                        paragraph_line_box(&bm, c->nlines, bm.a0, bm.d0, line_height, &empty_a, &empty_h);
                        if (grow((void **)&c->lines, &c->cap_lines, c->nlines + 1, sizeof *c->lines) &&
                            (!c->want_ranges || grow((void **)&c->ranges, &c->cap_ranges, c->nranges + 1, sizeof *c->ranges))) {
                            if (c->want_ranges) c->ranges[c->nranges++] = (zr_ct_range){.start = (uint32_t)total, .end = (uint32_t)total};
                            c->trailing_empty_line = 1;
                            c->lines[c->nlines++] = (zr_ct_line){.first = (uint32_t)c->nglyphs, .count = 0, .top = top, .baseline = top + empty_a, .width = 0, .height = empty_h, .x = c->para.indent, .flags = npara && paras[npara - 1].rtl ? ZR_CT_LINE_RTL : 0};
                            top += empty_h;
                            int vr = visual_edge_line(c, NULL, total, total, total, ZR_CT_VISUAL_LINE_EMPTY);
                            if (vr) rc = vr == -3 ? ZR_CT_TOO_BIG : (vr == -2 ? ZR_CT_NOMEM : ZR_CT_FAILED);
                        } else {
                            rc = ZR_CT_NOMEM;
                        }
                    }
                    *width = maxw;
                    *height = top;
                    trim_lines(c->lines, c->nlines, c->para.flags, bm, height);
                    if (caret && rc == ZR_CT_OK) rc = build_caret(c, s, pos, npos, paras, npara);
                    if (fitted && rc == ZR_CT_OK) rc = fit_cut_geometry(c, fd->letter_spacing, box_w - c->lines[0].x, width);
                }
                CFRelease(font);
            }
        }
        if (kept_str) CFRelease(kept_str);
    }
    *glyphs = c->glyphs;
    *lines = c->lines;
    *nglyphs = c->nglyphs;
    *nlines = c->nlines;
    return rc;
}

static int push_stop(zr_ct *c, zr_ct_stop st) {
    if (!grow((void **)&c->stops, &c->cap_stops, c->nstops + 1, sizeof *c->stops)) return 0;
    c->stops[c->nstops++] = st;
    return 1;
}

// Length of the line terminator that ends [lstart, lend) (a CRLF pair counts as one), 0 for a soft wrap.
static CFIndex terminator_len(const uint16_t *u16, CFIndex lstart, CFIndex lend) {
    if (lend <= lstart) return 0;
    uint16_t ch = u16[lend - 1];
    if (ch == '\n') return (lend - 1 > lstart && u16[lend - 2] == '\r') ? 2 : 1;
    if (ch == '\r' || ch == 0x2028 || ch == 0x2029 || ch == 0x85 || ch == 0x0B || ch == 0x0C) return 1;
    return 0;
}

// First index i in the ascending pos[0..n) with pos[i].utf16 >= x.
static size_t lower_bound16(const zr_ct_pos *pos, size_t n, uint32_t x) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (pos[mid].utf16 < x) lo = mid + 1; else hi = mid;
    }
    return lo;
}

static int cmp_i32(const void *a, const void *b) {
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

// ---- Caret x of a line (pen advances, downstream cluster stops, and visual upstream stops),
// computed operation for operation in float32 for deterministic caret placement. ----

// Where k Unicode scalar values land inside a cluster, in downstream (lineCarets) and upstream (visualStops) form.
static float cluster_down(const caret_cluster *k, int32_t n) {
    float f = (float)n / (float)k->runes;
    return k->rtl ? k->x1 - (k->x1 - k->x0) * f : k->x0 + (k->x1 - k->x0) * f;
}
static float cluster_up(const caret_cluster *k, int32_t n) {
    float f = (float)n, r = (float)k->runes;
    return k->rtl ? k->x1 - (k->x1 - k->x0) * f / r : k->x0 + (k->x1 - k->x0) * f / r;
}

// penAdvances: room Core Text leaves ahead of the pen between letters of one direction goes to the advance of the
// letter before, so carets follow the pen; marks placed back over their letter and right-to-left runs keep theirs.
static void pen_advances(caret_glyph *g, size_t n) {
    caret_glyph *prev = NULL;
    float pen = 0;
    for (size_t i = 0; i < n; i++) {
        if (prev && !prev->rtl && !g[i].rtl) {
            float gap = g[i].x - pen;
            if (gap > 1e-3f) {
                prev->adv += gap;
                pen += gap;
            }
        } else {
            pen = g[i].x;
        }
        pen += g[i].adv;
        prev = &g[i];
    }
}

static int is_token_run(CTRunRef run) {
    return CFDictionaryGetValue(CTRunGetAttributes(run), CFSTR("zrow.synthetic")) != NULL;
}

// The UTF-16 range the ellipsis token of a truncated line stands for (the string range CoreText gives its run): 0 when the line has none.
static int token_range(CTLineRef line, CFIndex *a, CFIndex *b) {
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    for (CFIndex i = 0; i < CFArrayGetCount(runs); i++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, i);
        if (!is_token_run(run)) continue;
        CFRange r = CTRunGetStringRange(run);
        *a = r.location;
        *b = r.location + r.length;
        return 1;
    }
    return 0;
}

// Fills c->down / c->up (per rune position of [lstart, cend), nr + 1 of them) for the text [lstart, cend) of `line`, leaving out the text
// [hole_a, hole_b) a head or middle ellipsis stands for (an empty hole: none). Glyphs of the dropped text (terminator, ellipsis token) are not part
// of it; the token's left and right x are c->token_left / c->token_right.
static int line_carets(zr_ct *c, CTLineRef line, const uint16_t *u16, CFIndex lstart, CFIndex cend, CFIndex hole_a, CFIndex hole_b, int truncated, int rtl_para,
                       size_t *nr_out) {
    CFIndex units = cend - lstart;
    if (!grow((void **)&c->ord, &c->cap_ord, (size_t)units + 2, sizeof *c->ord)) return ZR_CT_NOMEM;
    int32_t nr = 0;
    for (CFIndex u = 0; u < units; u++) {
        c->ord[u] = nr;
        if (u16[lstart + u] >= 0xD800 && u16[lstart + u] < 0xDC00 && u + 1 < units && u16[lstart + u + 1] >= 0xDC00 && u16[lstart + u + 1] < 0xE000) {
            c->ord[++u] = nr;
        }
        nr++;
    }
    c->ord[units] = nr;
    *nr_out = (size_t)nr;

    // Glyphs of the runs in visual order, with their run's segment.
    c->nglyph = 0;
    c->nseg = 0;
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    CFIndex nruns = CFArrayGetCount(runs);
    float token_x = 3.4028234663852886e38f, token_r = -3.4028234663852886e38f; // the token's left and right edges
    for (CFIndex r = 0; r < nruns; r++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, r);
        CFRange rr = CTRunGetStringRange(run);
        size_t g = (size_t)CTRunGetGlyphCount(run);
        if (g == 0) continue;
        if (truncated && is_token_run(run)) {
            // The ellipsis token is not source text, but the visual line origin is the leftmost glyph, ellipsis included.
            for (size_t j = 0; j < g; j++) {
                CGPoint p;
                CGSize a;
                CTRunGetPositions(run, CFRangeMake((CFIndex)j, 1), &p);
                CTRunGetAdvances(run, CFRangeMake((CFIndex)j, 1), &a);
                float x = (float)(p.x * run_scale(run));
                if (x < token_x) token_x = x;
                if (x + (float)a.width > token_r) token_r = x + (float)a.width;
            }
            continue;
        }
        if (!grow((void **)&c->run_idx, &c->cap_run_idx, g, sizeof *c->run_idx) ||
            !grow((void **)&c->run_pos, &c->cap_run_pos, g, sizeof *c->run_pos) ||
            !grow((void **)&c->run_adv, &c->cap_run_adv, g, sizeof *c->run_adv) ||
            !grow((void **)&c->glyph, &c->cap_glyph, c->nglyph + g, sizeof *c->glyph) ||
            !grow((void **)&c->seg, &c->cap_seg, c->nseg + 1, sizeof *c->seg))
            return ZR_CT_NOMEM;
        CTRunGetStringIndices(run, CFRangeMake(0, 0), c->run_idx);
        CTRunGetPositions(run, CFRangeMake(0, 0), c->run_pos);
        CTRunGetAdvances(run, CFRangeMake(0, 0), c->run_adv);
        const CGFloat run_k = run_scale(run);
        for (size_t j = 0; j < g; j++) c->run_pos[j].x *= run_k;
        int rtl = (CTRunGetStatus(run) & kCTRunStatusRightToLeft) != 0;
        size_t first = c->nglyph;
        for (size_t j = 0; j < g; j++) {
            CFIndex idx = c->run_idx[j];
            if (idx < lstart || idx >= cend || (idx >= hole_a && idx < hole_b)) continue;
            c->glyph[c->nglyph++] = (caret_glyph){.x = (float)c->run_pos[j].x, .adv = (float)c->run_adv[j].width, .cluster = (int32_t)idx, .rtl = (uint8_t)rtl};
        }
        CFIndex run_end = rr.location + rr.length;
        c->seg[c->nseg++] = (caret_seg){.first = first, .count = c->nglyph - first, .end = (int32_t)(run_end < cend ? run_end : cend)};
    }
    pen_advances(c->glyph, c->nglyph);
    float x0 = 3.4028234663852886e38f, width = 0;
    for (size_t i = 0; i < c->nglyph; i++) {
        if (c->glyph[i].x < x0) x0 = c->glyph[i].x;
        width += c->glyph[i].adv;
    }
    if (token_x < x0) x0 = token_x;
    if (c->nglyph == 0 && token_x == 3.4028234663852886e38f) x0 = 0;
    if (width < 0) width = 0;
    for (size_t i = 0; i < c->nglyph; i++) c->glyph[i].x -= x0;
    c->token_left = token_x == 3.4028234663852886e38f ? token_x : token_x - x0;
    c->token_right = token_x == 3.4028234663852886e38f ? token_x : token_r - x0;

    // Clusters: the glyphs of a run that share a first character, up to the next cluster start of the run.
    c->ncluster = 0;
    for (size_t s = 0; s < c->nseg; s++) {
        caret_seg *sg = &c->seg[s];
        if (sg->count == 0) continue;
        if (!grow((void **)&c->starts, &c->cap_starts, sg->count, sizeof *c->starts)) return ZR_CT_NOMEM;
        size_t ns = 0;
        int asc = 1, desc = 1;
        for (size_t j = 0; j < sg->count; j++) {
            int32_t v = c->glyph[sg->first + j].cluster;
            if (j && v < c->glyph[sg->first + j - 1].cluster) asc = 0;
            if (j && v > c->glyph[sg->first + j - 1].cluster) desc = 0;
            c->starts[ns++] = v;
        }
        int mode = 0; // 1: the glyphs ascend through starts, 2: they descend through it, 0: any order
        if (desc && !asc) {
            for (size_t a = 0, b = ns - 1; a < b; a++, b--) { int32_t t = c->starts[a]; c->starts[a] = c->starts[b]; c->starts[b] = t; }
            mode = 2;
        } else if (!asc) {
            qsort(c->starts, ns, sizeof *c->starts, cmp_i32);
        } else {
            mode = 1;
        }
        size_t m = 0;
        for (size_t j = 0; j < ns; j++) if (m == 0 || c->starts[j] != c->starts[m - 1]) c->starts[m++] = c->starts[j];
        ns = m;
        size_t si = mode == 2 ? ns - 1 : 0; // the start of the group being read, in the monotone modes
        for (size_t j = 0; j < sg->count;) {
            const caret_glyph *g0 = &c->glyph[sg->first + j];
            int32_t next = sg->end;
            size_t at;
            if (mode) {
                at = si;
            } else {
                size_t lo = 0, hi = ns;
                while (lo < hi) { size_t mid = lo + (hi - lo) / 2; if (c->starts[mid] <= g0->cluster) lo = mid + 1; else hi = mid; }
                at = lo - 1;
            }
            if (at + 1 < ns) next = c->starts[at + 1];
            if (mode == 1) si++;
            else if (mode == 2 && si > 0) si--;
            int32_t span = next - g0->cluster;
            if (span < 1) span = 1;
            float cx0 = g0->x, cx1 = g0->x + g0->adv;
            size_t e = j + 1;
            for (; e < sg->count; e++) {
                const caret_glyph *g1 = &c->glyph[sg->first + e];
                if (g1->cluster != g0->cluster) break;
                if (g1->x < cx0) cx0 = g1->x;
                if (g1->x + g1->adv > cx1) cx1 = g1->x + g1->adv;
            }
            j = e;
            int32_t from = g0->cluster - (int32_t)lstart, to = from + span;
            if (to > units) to = (int32_t)units;
            if (from < 0 || from >= units || to <= from) continue;
            int32_t runes = c->ord[to] - c->ord[from];
            if (runes <= 0) continue;
            if (!grow((void **)&c->cluster, &c->cap_cluster, c->ncluster + 1, sizeof *c->cluster)) return ZR_CT_NOMEM;
            c->cluster[c->ncluster++] = (caret_cluster){.x0 = cx0, .x1 = cx1, .first = c->ord[from], .runes = runes, .rtl = g0->rtl};
        }
    }

    // lineCarets (downstream), then visualStops' upstream edges.
    size_t n = (size_t)nr + 1;
    if (!grow((void **)&c->down, &c->cap_down, n, sizeof *c->down) || !grow((void **)&c->up, &c->cap_up, n, sizeof *c->up) ||
        !grow((void **)&c->isset, &c->cap_isset, n, sizeof *c->isset))
        return ZR_CT_NOMEM;
    memset(c->isset, 0, n);
    for (size_t i = 0; i < c->ncluster; i++) {
        const caret_cluster *k = &c->cluster[i];
        for (int32_t m = 0; m < k->runes; m++) {
            int32_t at = k->first + m;
            if (at >= 0 && (size_t)at < n) { c->down[at] = cluster_down(k, m); c->isset[at] = 1; }
        }
    }
    for (size_t i = 0; i < c->ncluster; i++) {
        const caret_cluster *k = &c->cluster[i];
        int32_t at = k->first + k->runes;
        if (at >= 0 && (size_t)at < n && !c->isset[at]) { c->down[at] = cluster_down(k, k->runes); c->isset[at] = 1; }
    }
    float end = rtl_para ? 0.0f : width;
    for (size_t i = n; i-- > 0;) {
        if (c->isset[i]) continue;
        c->down[i] = end;
        if (i + 1 < n && c->isset[i + 1]) c->down[i] = c->down[i + 1];
        c->isset[i] = 1;
    }
    memcpy(c->up, c->down, n * sizeof *c->up);
    for (size_t i = 0; i < c->ncluster; i++) {
        const caret_cluster *k = &c->cluster[i];
        int32_t at = k->first + k->runes;
        if (at >= 0 && (size_t)at < n) c->up[at] = cluster_up(k, k->runes);
    }
    return ZR_CT_OK;
}

// Paragraph of the UTF-16 index `at`: the last whose start is not after it.
static int para_rtl_at(const zr_ct_para *paras, size_t npara, CFIndex at) {
    int rtl = 0;
    for (size_t i = 0; i < npara && (CFIndex)paras[i].utf16 <= at; i++) rtl = paras[i].rtl != 0;
    return rtl;
}

static int build_caret(zr_ct *c, NSString *s, const zr_ct_pos *pos, size_t npos, const zr_ct_para *paras, size_t npara) {
    if (pos[npos - 1].utf16 != (uint32_t)s.length) return ZR_CT_INVALID;
    size_t total16 = (size_t)s.length;
    if (!grow((void **)&c->text16, &c->cap_text16, total16 + 1, sizeof *c->text16)) return ZR_CT_NOMEM;
    [s getCharacters:c->text16 range:NSMakeRange(0, total16)];
    size_t nlines = c->nkept + (c->trailing_empty_line ? 1 : 0);
    for (size_t li = 0; li < nlines; li++) {
        zr_ct_cline cl = {.first = (uint32_t)c->nstops};
        if (li >= c->nkept) { // the empty line after a final newline: its only stop is the end of the text
            cl.rtl = (uint8_t)para_rtl_at(paras, npara, (CFIndex)total16);
            if (!push_stop(c, (zr_ct_stop){.utf16 = pos[npos - 1].utf16, .utf8 = pos[npos - 1].utf8, .lead = 0, .trail = 0})) return ZR_CT_NOMEM;
        } else {
            kept_line *k = &c->kept[li];
            CFRange r = CTLineGetStringRange(k->line);
            CFIndex lstart = r.location, lend = r.location + r.length;
            CFIndex term = k->truncated ? 0 : terminator_len(c->text16, lstart, lend);
            CFIndex cend = lend - term;
            cl.rtl = (uint8_t)para_rtl_at(paras, npara, lstart);
            cl.truncated = k->truncated;
            // The carets are on the kept text. The run of the ellipsis token spans the text it stands for: [ta, tb). At the end (tail) the stops
            // stop where the token begins; at the start (head) or in the middle there is a hole: the kept text on both sides has its stops, the
            // hole's ends are snapped out to grapheme boundaries and have one stop each, `ta` at the token's left edge, `tb` leading at the kept
            // text after it and trailing at the token's left edge too, so the token is no character (no box, no hit) and a caret in the hole sits
            // before it.
            CFIndex ta = lend, tb = lend;
            if (k->truncated && token_range(k->line, &ta, &tb)) {
                if (ta < lstart) ta = lstart;
                if (tb > lend) tb = lend;
                if (tb < ta) tb = ta;
            } else if (k->truncated) {
                ta = tb = lend; // no token run (CoreText kept everything): nothing is dropped
            }
            int hole = k->truncated && tb < lend;
            if (k->truncated && !hole) cend = ta;
            if (hole) {
                // Grapheme-safe ends: the last boundary at or before ta, the first at or after tb.
                size_t ja = lower_bound16(pos, npos, (uint32_t)ta);
                if (ja >= npos || (CFIndex)pos[ja].utf16 != ta) ja = ja > 0 ? ja - 1 : 0;
                if ((CFIndex)pos[ja].utf16 < lstart) ja = lower_bound16(pos, npos, (uint32_t)lstart);
                size_t jb = lower_bound16(pos, npos, (uint32_t)tb);
                if (jb >= npos) jb = npos - 1;
                ta = (CFIndex)pos[ja].utf16;
                tb = (CFIndex)pos[jb].utf16;
                if (tb > cend) tb = cend;
            }
            size_t nr = 0;
            int rc = line_carets(c, k->line, c->text16, lstart, cend, hole ? ta : lend, hole ? tb : lend, k->truncated, cl.rtl, &nr);
            if (rc != ZR_CT_OK) return rc;
            float tok = c->token_left == 3.4028234663852886e38f ? 0 : c->token_left;
            size_t j = lower_bound16(pos, npos, (uint32_t)lstart);
            for (; j < npos && (CFIndex)pos[j].utf16 <= cend; j++) {
                CFIndex u = (CFIndex)pos[j].utf16;
                if (hole && u > ta && u < tb) continue; // dropped text: no stop
                int32_t at = c->ord[u - lstart];
                if (u == cend) at = (int32_t)nr;
                zr_ct_stop st = {.utf16 = pos[j].utf16, .utf8 = pos[j].utf8, .lead = c->down[at], .trail = c->up[at]};
                if (hole && u == ta) st.lead = st.trail = tok;
                else if (hole && u == tb) st.trail = tok;
                if (!push_stop(c, st)) return ZR_CT_NOMEM;
            }
            if (c->nstops == cl.first) { // a line start that is not a boundary (cannot happen for CoreText's breaks)
                size_t b = j < npos ? j : npos - 1;
                if (!push_stop(c, (zr_ct_stop){.utf16 = pos[b].utf16, .utf8 = pos[b].utf8, .lead = c->down[0], .trail = c->up[0]})) return ZR_CT_NOMEM;
            }
        }
        cl.count = (uint32_t)(c->nstops - cl.first);
        if (!grow((void **)&c->clines, &c->cap_clines, c->nclines_caret + 1, sizeof *c->clines)) return ZR_CT_NOMEM;
        c->clines[c->nclines_caret++] = cl;
    }
    return ZR_CT_OK;
}

// UTF-8 bytes of the UTF-16 units [0, units) of the valid UTF-8 text, advancing the cursor (*b, *u).
static void advance_utf16(const char *p, size_t len, size_t *b, CFIndex *u, CFIndex target) {
    while (*u < target && *b < len) {
        unsigned char lead = (unsigned char)p[*b];
        size_t n = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        *b += n;
        *u += n == 4 ? 2 : 1;
    }
}

int zr_ct_word_breaks(zr_ct *c, const char *utf8, size_t len, const uint32_t **out, size_t *n) {
    if (!c || (len && !utf8) || !out || !n || len > UINT32_MAX) return ZR_CT_INVALID;
    c->nwbreaks = 0;
    int rc = ZR_CT_OK;
    @autoreleasepool {
        NSString *s = len ? decode_text(utf8, len) : @"";
        if (!s) {
            rc = ZR_CT_INVALID;
        } else if (!grow((void **)&c->wbreaks, &c->cap_wbreaks, 1, sizeof *c->wbreaks)) {
            rc = ZR_CT_NOMEM;
        } else {
            c->wbreaks[c->nwbreaks++] = 0;
            if (len) {
                CFStringTokenizerRef t = CFStringTokenizerCreate(NULL, (__bridge CFStringRef)s, CFRangeMake(0, (CFIndex)s.length),
                                                                 kCFStringTokenizerUnitWordBoundary, NULL);
                if (!t) {
                    rc = ZR_CT_FAILED;
                } else {
                    size_t b = 0;
                    CFIndex u = 0;
                    // Tokens come in text order. A token is a word or the gap (spaces, punctuation) between words; both
                    // of its ends are boundaries, and so is the end of the text.
                    while (rc == ZR_CT_OK && CFStringTokenizerAdvanceToNextToken(t) != kCFStringTokenizerTokenNone) {
                        CFRange r = CFStringTokenizerGetCurrentTokenRange(t);
                        CFIndex ends[2] = {r.location, r.location + r.length};
                        for (int e = 0; e < 2 && rc == ZR_CT_OK; e++) {
                            if (ends[e] < u) continue;
                            advance_utf16(utf8, len, &b, &u, ends[e]);
                            if (b > c->wbreaks[c->nwbreaks - 1]) {
                                if (!grow((void **)&c->wbreaks, &c->cap_wbreaks, c->nwbreaks + 1, sizeof *c->wbreaks)) rc = ZR_CT_NOMEM;
                                else c->wbreaks[c->nwbreaks++] = (uint32_t)b;
                            }
                        }
                    }
                    CFRelease(t);
                    if (rc == ZR_CT_OK && c->wbreaks[c->nwbreaks - 1] != len) {
                        if (!grow((void **)&c->wbreaks, &c->cap_wbreaks, c->nwbreaks + 1, sizeof *c->wbreaks)) rc = ZR_CT_NOMEM;
                        else c->wbreaks[c->nwbreaks++] = (uint32_t)len;
                    }
                }
            }
        }
    }
    *out = c->wbreaks;
    *n = rc == ZR_CT_OK ? c->nwbreaks : 0;
    return rc;
}

void zr_ct_set_paragraph(zr_ct *c, const zr_ct_paragraph *p) {
    if (!c) return;
    c->para = p ? *p : (zr_ct_paragraph){.tab_size = 8, .balance_max = 10};
    c->para_set = c->para.indent != 0 || c->para.tab_size != 8 || c->para.flags != 0 || c->para.breaks != NULL;
}

void zr_ct_wrap_indent(zr_ct *c, float indent) {
    if (c) c->wrap_indent = isfinite(indent) && indent > 0 ? indent : 0;
}

void zr_ct_want_ranges(zr_ct *c, int want) {
    if (c) c->want_ranges = want != 0;
}

void zr_ct_line_ranges(const zr_ct *c, const zr_ct_range **ranges, size_t *n) {
    *ranges = c ? c->ranges : NULL;
    *n = c ? c->nranges : 0;
}

void zr_ct_want_glyph_meta(zr_ct *c, int want) { if (c) c->want_glyph_meta = want != 0; }
void zr_ct_want_visual_runs(zr_ct *c, int want, size_t work_budget, size_t existing_clusters) {
    if (!c) return;
    c->want_visual_runs = want != 0;
    c->visual_work_budget = want ? work_budget : 0;
    c->visual_existing_clusters = want ? existing_clusters : 0;
    c->visual_attributes = 0;
    c->visual_existing_attributes = 0;
}

void zr_ct_want_visual_attributes(zr_ct *c, size_t existing_capacity) {
    if (!c) return;
    c->visual_attributes = 1;
    c->visual_existing_attributes = existing_capacity;
}

void zr_ct_visual_runs(const zr_ct *c, const zr_ct_visual_run **runs, size_t *n) {
    *runs = c && c->visual_runs_ready ? c->visual_runs : NULL;
    *n = c && c->visual_runs_ready ? c->nvisual_runs : 0;
}

void zr_ct_visual_edges(const zr_ct *c, const zr_ct_edge **edges, size_t *edge_count,
                        const zr_ct_visual_edge_line **lines, size_t *line_count) {
    *edges = c && c->visual_runs_ready ? c->visual_edges : NULL;
    *edge_count = c && c->visual_runs_ready ? c->nvisual_edges : 0;
    *lines = c && c->visual_runs_ready ? c->visual_edge_lines : NULL;
    *line_count = c && c->visual_runs_ready ? c->nvisual_edge_lines : 0;
}

int zr_ct_shape(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_para *paras, size_t npara,
                const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale, int min_content, const zr_ct_glyph **glyphs, size_t *nglyphs,
                const zr_ct_line **lines, size_t *nlines, float *width, float *height, uint32_t *fallback) {
    if (c) c->visual_runs_ready = 0;
    edge_clear(c);
    if (!fallback) return ZR_CT_INVALID;
    uint32_t fb = 0;
    int rc = shape_impl(c, utf8, len, font, max_width, line_height, max_lines, glyph_limit, ellipsis, glyphs, nglyphs, lines, nlines, width,
                        height, &fb, 0, NULL, 0, paras, npara, attributes, nattributes, run_fonts, attribute_scale, min_content, NULL);
    if (c && c->want_visual_runs && rc == ZR_CT_OK) c->visual_runs_ready = 1;
    *fallback = rc == ZR_CT_OK ? fb : 0;
    return rc;
}

void zr_ct_last_shape_copy(const zr_ct *c, zr_ct_glyph *out_glyphs, size_t glyphs_cap,
                           zr_ct_line *out_lines, size_t lines_cap) {
    if (!c) return;
    if (out_glyphs && c->glyphs && c->nglyphs > 0) {
        size_t ng = c->nglyphs < glyphs_cap ? c->nglyphs : glyphs_cap;
        memcpy(out_glyphs, c->glyphs, ng * sizeof(zr_ct_glyph));
    }
    if (out_lines && c->lines && c->nlines > 0) {
        size_t nl = c->nlines < lines_cap ? c->nlines : lines_cap;
        memcpy(out_lines, c->lines, nl * sizeof(zr_ct_line));
    }
}


// ---- Size-only measures (zr_ct_measure) -------------------------------------------------------------------------------------------------------------
//
// Layout asks for the height of a paragraph at every width it tries (a window or splitter drag changes the width of all of them each frame) and needs no
// glyphs for it. Shaping once and breaking lines again is what a width change costs in principle: the typesetter of a (text, face) is kept, a new width is
// `CTTypesetterSuggestLineBreak` plus one `CTLine` per line (about 3 us for a 30 word paragraph against 16 us to make the typesetter and 100 us for the
// whole glyph-collecting shape), and the last few widths of an entry are remembered (a drag back and forth, the height and then the ink at the same
// width). The result is what zr_ct_shape reports as width and height for the same arguments (the same typesetter, line loop and `line_box`; a test
// compares them). Keyed by the exact text bytes and the canonical descriptor key, never by a hash alone. Bounded: entries (4-way sets, least recently
// used) and retained text bytes; emptied with the font cache.

enum { MEASURE_INIT_SETS = 32, MEASURE_SETS = 1024, MEASURE_WAYS = 4, MEASURE_MEMO = 8 };
#define MEASURE_MAX_TEXT (256u * 1024u)          // longer text is measured without being retained
#define MEASURE_MAX_BYTES ((size_t)24u << 20)    // retained text bytes (x ~40 for the typesetter's own storage)

typedef struct {
    uint32_t wrap_bits, line_height_bits, max_lines;
    float w, h, first, last;
    uint8_t used;
} measure_memo;

typedef struct measure_entry {
    uint64_t hash; // 0: empty
    uint64_t used;
    CTTypesetterRef ts;
    CFStringRef str;
    uint8_t *blob; // the text bytes, then the key bytes
    uint32_t tlen, klen;
    CGFloat a0, d0, l0;
    measure_memo memo[MEASURE_MEMO];
    uint32_t next_memo;
} measure_entry;

static uint64_t hash64(const uint8_t *p, size_t n, uint64_t h) {
    while (n >= 8) {
        uint64_t v;
        memcpy(&v, p, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
        p += 8;
        n -= 8;
    }
    uint64_t v = 0;
    memcpy(&v, p, n);
    h = (h ^ v ^ ((uint64_t)n << 56)) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 32;
    return h;
}

static void measure_free(zr_ct *c, measure_entry *e) {
    if (!e->hash) return;
    if (e->ts) CFRelease(e->ts);
    if (e->str) CFRelease(e->str);
    c->mbytes -= e->tlen;
    if (c->mcount) c->mcount--;
    free(e->blob);
    memset(e, 0, sizeof *e);
}

static void drop_measure_cache(zr_ct *c) {
    if (!c->mtab) return;
    for (size_t i = 0; i < c->msets * MEASURE_WAYS; i++) measure_free(c, &c->mtab[i]);
    c->mcount = 0;
}

// The key of a measure entry: the canonical descriptor key and the letter spacing, and the hash of it with the text. `key` holds
// ZR_CT_KEY_BYTES + 4 bytes; returns the key's length.
static size_t measure_key(const char *utf8, size_t len, const zr_ct_font *fd, uint8_t *key, uint64_t *hash) {
    zr_ct_font canon;
    zr_ct_feature features[ZR_CT_MAX_FEATURES];
    zr_ct_variation variations[ZR_CT_MAX_VARIATIONS];
    canonical_descriptor(fd, &canon, features, variations);
    size_t klen = descriptor_key(&canon, key);
    uint32_t spacing_bits;
    memcpy(&spacing_bits, &fd->letter_spacing, sizeof spacing_bits);
    put_u32(key + klen, spacing_bits);
    klen += 4;
    *hash = hash64(key, klen, hash64((const uint8_t *)utf8, len, 0x243F6A8885A308D3ull)) | 1;
    return klen;
}

static measure_entry *measure_set(zr_ct *c, uint64_t h) {
    return &c->mtab[((h >> 24) % c->msets) * MEASURE_WAYS];
}

static void measure_grow(zr_ct *c) {
    if (c->msets >= MEASURE_SETS) return;
    size_t nsets = c->msets * 2;
    if (nsets > MEASURE_SETS) nsets = MEASURE_SETS;
    measure_entry *ntab = calloc(nsets * MEASURE_WAYS, sizeof *ntab);
    if (!ntab) return;
    size_t old_total = c->msets * MEASURE_WAYS;
    for (size_t i = 0; i < old_total; i++) {
        if (!c->mtab[i].hash) continue;
        measure_entry *dst = &ntab[((c->mtab[i].hash >> 24) % nsets) * MEASURE_WAYS];
        for (int w = 0; w < MEASURE_WAYS; w++) {
            if (!dst[w].hash) { dst[w] = c->mtab[i]; break; }
        }
    }
    free(c->mtab);
    c->mtab = ntab;
    c->msets = nsets;
}

// The entry of exactly these text and key bytes in `set` (a hash alone never matches), or NULL.
static measure_entry *measure_match(measure_entry *set, uint64_t h, const char *utf8, size_t len, const uint8_t *key, size_t klen) {
    for (int i = 0; i < MEASURE_WAYS; i++) {
        measure_entry *w = &set[i];
        if (w->hash == h && w->tlen == len && w->klen == klen && memcmp(w->blob, utf8, len) == 0 && memcmp(w->blob + len, key, klen) == 0) return w;
    }
    return NULL;
}

// For shape_impl (declared above it): the entry's typesetter and string, each retained for the caller, and the entry marked used. The caller
// resolved the descriptor first, so the epoch check has run.
static int measure_typesetter(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *fd, CTTypesetterRef *ts, CFStringRef *str) {
    *ts = NULL;
    *str = NULL;
    if (!c->mtab || len == 0 || len > MEASURE_MAX_TEXT) return 0;
    uint8_t key[ZR_CT_KEY_BYTES + 4];
    uint64_t h;
    size_t klen = measure_key(utf8, len, fd, key, &h);
    measure_entry *e = measure_match(measure_set(c, h), h, utf8, len, key, klen);
    if (!e) return 0;
    e->used = ++c->mclock;
    *ts = (CTTypesetterRef)CFRetain(e->ts);
    *str = (CFStringRef)CFRetain(e->str);
    return 1;
}

// ---- Printable ASCII without a typesetter (zr_ct_ascii_*, the Zig adapter's fast path; text/ascii_shaper.zig) --------------------------------------
//
// What a plain shape of printable ASCII text in one face reads from the face, so that the adapter can lay a run out from its character map and
// advances when the face's layout tables cannot change it: the glyphs and advances, the registry id the run's glyphs carry, the face's line metrics
// and ink box (add_line's, for a line of this face alone), and whether the face has what the adapter cannot reason about (AAT layout or tracking
// tables, no table directory) or must check itself (an fvar table: its axes). The tables themselves are read with zr_ct_face_table.

static font_entry *ascii_entry(zr_ct *c, const zr_ct_font *fd, int *rc) {
    if (!c || !fd) {
        *rc = ZR_CT_INVALID;
        return NULL;
    }
    *rc = validate_descriptor(fd);
    if (*rc != ZR_CT_OK) return NULL;
    return entry_for(c, fd, rc);
}

int zr_ct_ascii_serial(zr_ct *c, const zr_ct_font *fd, uint64_t *serial) {
    if (!serial) return ZR_CT_INVALID;
    @autoreleasepool {
        int rc;
        font_entry *e = ascii_entry(c, fd, &rc);
        if (!e) return rc;
        *serial = e->serial;
        return ZR_CT_OK;
    }
}

static int has_tag(CFArrayRef tags, CTFontTableTag want) {
    for (CFIndex i = 0; tags && i < CFArrayGetCount(tags); i++)
        if ((CTFontTableTag)(uintptr_t)CFArrayGetValueAtIndex(tags, i) == want) return 1;
    return 0;
}

int zr_ct_ascii_face(zr_ct *c, const zr_ct_font *fd, zr_ct_ascii_metrics *out) {
    if (!out) return ZR_CT_INVALID;
    @autoreleasepool {
        int rc;
        font_entry *e = ascii_entry(c, fd, &rc);
        if (!e) return rc;
        CTFontRef font = e->font;
        memset(out, 0, sizeof *out);
        out->serial = e->serial;
        UniChar chars[ZR_CT_ASCII_COUNT];
        CGGlyph glyphs[ZR_CT_ASCII_COUNT];
        CGSize adv[ZR_CT_ASCII_COUNT];
        for (int i = 0; i < ZR_CT_ASCII_COUNT; i++) chars[i] = (UniChar)(0x20 + i);
        CTFontGetGlyphsForCharacters(font, chars, glyphs, ZR_CT_ASCII_COUNT); // false when some are missing; those are 0
        CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, glyphs, adv, ZR_CT_ASCII_COUNT);
        for (int i = 0; i < ZR_CT_ASCII_COUNT; i++) {
            out->glyphs[i] = glyphs[i];
            out->advances[i] = adv[i].width;
        }
        out->ascent = CTFontGetAscent(font);
        out->descent = CTFontGetDescent(font);
        out->leading = CTFontGetLeading(font);
        ink_acc ink = {.box = CGRectNull};
        ink_add(&ink, CTFontGetBoundingBox(font));
        ink_finish(&ink, &out->ink_left, &out->ink_right, &out->ink_top, &out->ink_bottom);
        int thick = fd->thicken && !(CTFontGetSymbolicTraits(font) & kCTFontTraitColorGlyphs);
        out->font = font_id(c, font, thick);
        // The table directory, not CTFontCopyVariationAxes: that copy builds a localized dictionary per axis and took 2-3 ms per call for the system UI
        // face (four sizes and weights of a transcript cost 9 ms of its first layout), while the adapter reads the axes from `fvar` itself
        // (ascii.variationsInert) in microseconds. AAT refuses the face first, and then nothing else is read.
        CFArrayRef tags = CTFontCopyAvailableTables(font, kCTFontTableOptionNoOptions);
        if (!tags) {
            out->flags |= ZR_CT_ASCII_NO_TABLES;
            return ZR_CT_OK;
        }
        // Tracking (trak) moves every glyph by one amount per size, which the adapter's probe of the face at its size sees bit for bit; the AAT tables that
        // can rearrange, substitute or kern by context are refused.
        static const CTFontTableTag aat[] = {kCTFontTableMorx, kCTFontTableMort, kCTFontTableKerx, kCTFontTableKern};
        for (size_t i = 0; i < sizeof aat / sizeof aat[0]; i++)
            if (has_tag(tags, aat[i])) out->flags |= ZR_CT_ASCII_AAT;
        if (has_tag(tags, kCTFontTableTrak)) out->flags |= ZR_CT_ASCII_TRAK;
        if (has_tag(tags, kCTFontTableFvar)) out->flags |= ZR_CT_ASCII_FVAR;
        CFRelease(tags);
        return ZR_CT_OK;
    }
}

#include "coretext_advances.h" // zr_ct_face_table, zr_ct_glyph_advances (they need ascii_entry above)

#ifdef ZR_TEST_HOOKS
int zr_ct_test_api_opsz(zr_ct *c, const zr_ct_font *fd, int *opsz) {
    if (!opsz) return ZR_CT_INVALID;
    *opsz = 0;
    int rc;
    font_entry *e = ascii_entry(c, fd, &rc);
    if (!e) return rc;
    CFArrayRef axes = CTFontCopyVariationAxes(e->font);
    for (CFIndex i = 0; axes && i < CFArrayGetCount(axes); i++) {
        CFDictionaryRef axis = CFArrayGetValueAtIndex(axes, i);
        CFNumberRef id = CFDictionaryGetValue(axis, kCTFontVariationAxisIdentifierKey);
        int64_t tag = 0;
        if (id && CFNumberGetValue(id, kCFNumberSInt64Type, &tag) && tag == 0x6F70737A) *opsz = 1; // 'opsz'
    }
    if (axes) CFRelease(axes);
    return ZR_CT_OK;
}

uint64_t zr_ct_test_typesetters(const zr_ct *c) {
    return c ? c->typesetters : 0;
}
#endif

int zr_ct_measure(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *fd, float max_width, float line_height, uint32_t max_lines,
                  const zr_ct_para *paras, size_t npara, int have_paras, float *width, float *height, float *first, float *last) {
    if (!c || !fd || !utf8 || len == 0 || !width || !height || !first || !last || (npara && !paras)) return ZR_CT_INVALID;
    if (!isfinite(line_height) || line_height < 0 || !isfinite(max_width)) return ZR_CT_INVALID;
    if (c->wrap_indent > 0 || c->want_ranges || c->para_set) return ZR_CT_INVALID; // features of zr_ct_shape only
    int drc = validate_descriptor(fd);
    if (drc != ZR_CT_OK) return drc;
    uint32_t epoch = atomic_load_explicit(&font_epoch, memory_order_acquire);
    if (epoch != c->seen_epoch) {
        drop_font_cache(c);
        c->seen_epoch = epoch;
    }
    uint8_t key[ZR_CT_KEY_BYTES + 4];
    uint64_t h;
    size_t klen = measure_key(utf8, len, fd, key, &h);
    if (!c->mtab) {
        c->mtab = calloc((size_t)MEASURE_INIT_SETS * MEASURE_WAYS, sizeof *c->mtab);
        if (!c->mtab) return ZR_CT_NOMEM;
        c->msets = MEASURE_INIT_SETS;
    }
    measure_entry *set = measure_set(c, h);
    measure_entry *e = measure_match(set, h, utf8, len, key, klen);
    uint32_t wrap_bits, lh_bits;
    memcpy(&wrap_bits, &max_width, sizeof wrap_bits);
    memcpy(&lh_bits, &line_height, sizeof lh_bits);
    if (e) {
        e->used = ++c->mclock;
        for (int i = 0; i < MEASURE_MEMO; i++) {
            measure_memo *m = &e->memo[i];
            if (m->used && m->wrap_bits == wrap_bits && m->line_height_bits == lh_bits && m->max_lines == max_lines) {
                *width = m->w; *height = m->h;
                *first = m->first; *last = m->last;
                return ZR_CT_OK;
            }
        }
    } else if (!have_paras) {
        return ZR_CT_NEED_PARAS;
    }
    int rc = ZR_CT_OK;
    @autoreleasepool {
        CTTypesetterRef ts = NULL;
        NSString *s = nil;
        CGFloat a0 = 0, d0 = 0, l0 = 0;
        if (e) {
            ts = (CTTypesetterRef)CFRetain(e->ts);
            s = (__bridge NSString *)e->str;
            a0 = e->a0;
            d0 = e->d0;
            l0 = e->l0;
        } else {
            s = decode_text(utf8, len);
            int frc = ZR_CT_OK;
            uint32_t fallback = 0;
            CTFontRef font = s ? resolve_font(c, fd, &fallback, &frc) : NULL;
            if (!s) {
                rc = ZR_CT_INVALID;
            } else if (!font) {
                rc = frc;
            } else {
                // The attributed string of zr_ct_shape: the face, the font's letter spacing, and the base direction of every paragraph.
                NSDictionary *attrs = @{(__bridge NSString *)kCTFontAttributeName : (__bridge id)font};
                NSMutableAttributedString *as = [[NSMutableAttributedString alloc] initWithString:s attributes:attrs];
                CFIndex total_chars = (CFIndex)s.length;
                if (fd->letter_spacing != 0) [as addAttribute:(__bridge NSString *)kCTKernAttributeName value:@(fd->letter_spacing) range:NSMakeRange(0, (NSUInteger)total_chars)];
                rc = paragraph_styles(c->style_ltr, c->style_rtl, as, s, memchr(utf8, '\t', len) != NULL, font, fd->letter_spacing, 8, paras, npara); // a measure is of the default paragraph options
                if (rc == ZR_CT_OK) {
                    ts = CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)as);
                    c->typesetters++;
                    if (!ts) rc = ZR_CT_FAILED;
                }
                a0 = CTFontGetAscent(font);
                d0 = CTFontGetDescent(font);
                l0 = CTFontGetLeading(font);
            }
            if (font) CFRelease(font);
        }
        float mw = 0, mh = 0, mf = 0, ml = 0;
        if (rc == ZR_CT_OK) rc = measure_lines(ts, s, a0, d0, l0, max_width, line_height, max_lines, &mw, &mh, &mf, &ml);
        if (rc == ZR_CT_OK) {
            if (!e && len <= MEASURE_MAX_TEXT) {
                if (c->msets < MEASURE_SETS &&
                    (c->mcount >= (c->msets * MEASURE_WAYS) / 2 || (set[0].hash && set[1].hash && set[2].hash && set[3].hash))) {
                    measure_grow(c);
                    set = measure_set(c, h);
                }
                // Retain the typesetter: the least recently used way of the set goes (and other entries while the text bytes are over the cap).
                measure_entry *v = &set[0];
                for (int i = 0; i < MEASURE_WAYS; i++) {
                    if (!set[i].hash) { v = &set[i]; break; }
                    if (set[i].used < v->used) v = &set[i];
                }
                measure_free(c, v);
                while (c->mbytes + len > MEASURE_MAX_BYTES) {
                    measure_entry *o = &c->mtab[c->mcursor++ % (c->msets * MEASURE_WAYS)];
                    if (o != v) measure_free(c, o);
                }
                uint8_t *blob = malloc(len + klen);
                if (blob) {
                    memcpy(blob, utf8, len);
                    memcpy(blob + len, key, klen);
                    *v = (measure_entry){.hash = h, .used = ++c->mclock, .ts = (CTTypesetterRef)CFRetain(ts), .str = (CFStringRef)CFRetain((__bridge CFTypeRef)s),
                                         .blob = blob, .tlen = (uint32_t)len, .klen = (uint32_t)klen, .a0 = a0, .d0 = d0, .l0 = l0};
                    c->mbytes += len;
                    c->mcount++;
                    e = v;
                }
            }
            if (e) {
                e->memo[e->next_memo++ % MEASURE_MEMO] = (measure_memo){.wrap_bits = wrap_bits, .line_height_bits = lh_bits, .max_lines = max_lines, .w = mw, .h = mh, .first = mf, .last = ml, .used = 1};
            }
            *width = mw; *height = mh;
            *first = mf; *last = ml;
        }
        if (ts) CFRelease(ts);
    }
    return rc;
}

static edge_build edge_begin(zr_ct *c) {
    edge_build b = {0};
    if (c && ZR_CT_EDGE_LIMIT <= SIZE_MAX / sizeof *c->edges && ZR_CT_EDGE_LINE_LIMIT <= SIZE_MAX / sizeof *c->edge_lines) {
#ifdef ZR_TEST_HOOKS
        if (c->edge_fail_allocation != 1)
#endif
            c->edges = malloc(ZR_CT_EDGE_LIMIT * sizeof *c->edges);
#ifdef ZR_TEST_HOOKS
        if (c->edge_fail_allocation != 2)
#endif
            c->edge_lines = malloc(ZR_CT_EDGE_LINE_LIMIT * sizeof *c->edge_lines);
        b.available = c->edges && c->edge_lines;
    }
    return b;
}

static void edge_finish(zr_ct *c, edge_build b, int rc, size_t nlines, zr_ct_edges *out) {
    if (rc == ZR_CT_OK && b.available && nlines > 0 && b.lines == nlines)
        *out = (zr_ct_edges){ .edges = c->edges, .lines = c->edge_lines, .edge_count = b.edges, .line_count = b.lines, .available = 1 };
    else edge_clear(c);
}

int zr_ct_shape_edges(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                      uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_para *paras, size_t npara,
                      const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale, int min_content,
                      const zr_ct_glyph **glyphs, size_t *nglyphs, const zr_ct_line **lines, size_t *nlines,
                      float *width, float *height, uint32_t *fallback, zr_ct_edges *out) {
    if (c) c->visual_runs_ready = 0;
    edge_clear(c);
    if (out) *out = (zr_ct_edges){0};
    if (!out || !fallback) return ZR_CT_INVALID;
    edge_build b = edge_begin(c);
    uint32_t fb = 0;
    int rc = shape_impl(c, utf8, len, font, max_width, line_height, max_lines, glyph_limit, ellipsis, glyphs, nglyphs, lines, nlines, width,
                        height, &fb, 0, NULL, 0, paras, npara, attributes, nattributes, run_fonts, attribute_scale, min_content, &b);
    *fallback = rc == ZR_CT_OK ? fb : 0;
    edge_finish(c, b, rc, rc == ZR_CT_OK && nlines ? *nlines : 0, out);
    return rc;
}

static int shape_caret_impl(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                      uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_pos *pos, size_t npos,
                      const zr_ct_para *paras, size_t npara, const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale,
                      const zr_ct_glyph **glyphs, size_t *nglyphs, const zr_ct_line **lines, size_t *nlines,
                      float *width, float *height, const zr_ct_cline **clines, size_t *nclines,
                      const zr_ct_stop **stops, size_t *nstops, uint32_t *fallback, zr_ct_edges *edges) {
    if (c) c->visual_runs_ready = 0;
    edge_clear(c);
    if (edges) *edges = (zr_ct_edges){0};
    if (!fallback) return ZR_CT_INVALID;
    if (!clines || !nclines || !stops || !nstops || !pos || npos == 0 || pos[0].utf16 != 0 || pos[0].utf8 != 0 ||
        pos[npos - 1].utf8 != len)
        return ZR_CT_INVALID;
    for (size_t i = 1; i < npos; i++)
        if (pos[i].utf8 <= pos[i - 1].utf8 || pos[i].utf16 <= pos[i - 1].utf16) return ZR_CT_INVALID;
    *clines = c ? c->clines : NULL;
    *stops = c ? c->stops : NULL;
    *nclines = 0;
    *nstops = 0;
    edge_build b = edges ? edge_begin(c) : (edge_build){0};
    uint32_t fb = 0;
    int rc = shape_impl(c, utf8, len, font, max_width, line_height, max_lines, glyph_limit, ellipsis, glyphs, nglyphs, lines, nlines, width,
                        height, &fb, 1, pos, npos, paras, npara, attributes, nattributes, run_fonts, attribute_scale, 0, edges ? &b : NULL);
    if (edges) edge_finish(c, b, rc, rc == ZR_CT_OK && nlines ? *nlines : 0, edges);
    if (rc == ZR_CT_OK) {
        *clines = c->clines;
        *nclines = c->nclines_caret;
        *stops = c->stops;
        *nstops = c->nstops;
        *fallback = fb;
    } else {
        *fallback = 0;
    }
    return rc;
}

int zr_ct_shape_caret(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                      uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_pos *pos, size_t npos,
                      const zr_ct_para *paras, size_t npara, const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale,
                      const zr_ct_glyph **glyphs, size_t *nglyphs, const zr_ct_line **lines, size_t *nlines,
                      float *width, float *height, const zr_ct_cline **clines, size_t *nclines,
                      const zr_ct_stop **stops, size_t *nstops, uint32_t *fallback) {
    return shape_caret_impl(c, utf8, len, font, max_width, line_height, max_lines, glyph_limit, ellipsis, pos, npos, paras, npara,
                            attributes, nattributes, run_fonts, attribute_scale, glyphs, nglyphs, lines, nlines, width, height, clines, nclines, stops, nstops, fallback, NULL);
}

int zr_ct_shape_caret_edges(zr_ct *c, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                            uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_pos *pos, size_t npos,
                            const zr_ct_para *paras, size_t npara, const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale,
                            const zr_ct_glyph **glyphs, size_t *nglyphs, const zr_ct_line **lines, size_t *nlines,
                            float *width, float *height, const zr_ct_cline **clines, size_t *nclines,
                            const zr_ct_stop **stops, size_t *nstops, uint32_t *fallback, zr_ct_edges *edges) {
    if (c) c->visual_runs_ready = 0;
    int rc;
    if (!edges) {
        edge_clear(c);
        rc = ZR_CT_INVALID;
    } else {
        rc = shape_caret_impl(c, utf8, len, font, max_width, line_height, max_lines, glyph_limit, ellipsis, pos, npos, paras, npara,
                              attributes, nattributes, run_fonts, attribute_scale, glyphs, nglyphs, lines, nlines, width, height, clines, nclines, stops, nstops, fallback, edges);
    }
    if (rc != ZR_CT_OK) {
        if (glyphs) *glyphs = NULL;
        if (nglyphs) *nglyphs = 0;
        if (lines) *lines = NULL;
        if (nlines) *nlines = 0;
        if (width) *width = 0;
        if (height) *height = 0;
        if (clines) *clines = NULL;
        if (nclines) *nclines = 0;
        if (stops) *stops = NULL;
        if (nstops) *nstops = 0;
        if (fallback) *fallback = 0;
    }
    return rc;
}

// sRGB gray of the relative luminance a shade stands for.
static CGFloat shade_gray(uint32_t shade) {
    double y = shade / 4.0;
    return y <= 0.0031308 ? y * 12.92 : 1.055 * pow(y, 1 / 2.4) - 0.055;
}

#include "coretext_band.h" // band_walk, zr_ct_glyph_band

int zr_ct_plain_mask(zr_ct *c, uint32_t fid) {
    return c && fid < c->nfonts && !c->thick[fid] && !(CTFontGetSymbolicTraits(c->fonts[fid]) & kCTFontTraitColorGlyphs);
}

int zr_ct_raster(zr_ct *c, uint32_t fid, uint32_t glyph, float dx, uint32_t shade, uint32_t mode, uint8_t *buf, size_t cap,
                 zr_ct_bitmap *out) {
    return zr_ct_raster_zoom(c, fid, glyph, dx, shade, mode, 1.0f, buf, cap, out);
}

// The box of a glyph's bitmap at `zoom`, in zoomed device pixels (y up, as CoreGraphics: `y1` is the top, what `zr_ct_bitmap.top` reports), with the
// padding smoothing needs. *empty is set for a blank glyph. No size limit here: the callers apply theirs.
static int glyph_box(zr_ct *c, uint32_t fid, uint32_t glyph, float dx, float zoom, int64_t b[4], bool *color, bool *empty) {
    *empty = true;
    if (fid >= c->nfonts) return ZR_CT_FONT;
    CTFontRef font = c->fonts[fid];
    CGGlyph g = (CGGlyph)glyph;
    *color = (CTFontGetSymbolicTraits(font) & kCTFontTraitColorGlyphs) != 0;
    CGRect r;
    CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &g, &r, 1);
    if (zoom != 1.0f && !CGRectIsNull(r)) {
        // The glyph is rasterized zoom times larger: its box and the pen offset are in zoomed device pixels.
        r.origin.x *= zoom; r.origin.y *= zoom; r.size.width *= zoom; r.size.height *= zoom;
    }
    if (CGRectIsNull(r) || CGRectIsEmpty(r) || !isfinite(r.origin.x) || !isfinite(r.size.width) || !isfinite(r.origin.y) || !isfinite(r.size.height) ||
        fabs(r.origin.x) > 1e6 || fabs(r.origin.y) > 1e6 || r.size.width > 1e6 || r.size.height > 1e6)
        return ZR_CT_OK; // blank glyph (space)
    CGFloat off = *color ? 0 : dx;
    int pad = *color ? 1 : 2; // smoothing spreads a glyph up to a pixel further
    b[0] = (int64_t)floor(r.origin.x + off) - pad;
    b[2] = (int64_t)ceil(r.origin.x + r.size.width + off) + pad;
    b[1] = (int64_t)floor(r.origin.y) - pad;
    b[3] = (int64_t)ceil(r.origin.y + r.size.height) + pad;
    *empty = false;
    return ZR_CT_OK;
}

// Draws the glyph into `buf`, a w x h bitmap whose left edge is x0 and whose bottom edge is y0 in the glyph box's coordinates. The caller zeroed it.
static int glyph_draw(zr_ct *c, uint32_t fid, uint32_t glyph, float dx, uint32_t shade, uint32_t mode, float zoom, bool color, int64_t x0, int64_t y0, uint32_t w, uint32_t h, uint8_t *buf) {
    CTFontRef font = c->fonts[fid];
    CGGlyph g = (CGGlyph)glyph;
    CGFloat off = color ? 0 : dx;
    @autoreleasepool {
        CGContextRef cg = color
            ? CGBitmapContextCreate(buf, w, h, 8, (size_t)w * 4, c->rgb, (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big)
            : CGBitmapContextCreate(buf, w, h, 8, w, NULL, (CGBitmapInfo)kCGImageAlphaOnly);
        if (!cg) return ZR_CT_FAILED;
        CGContextSetShouldAntialias(cg, true);
        // Smoothing emboldens glyphs more the lighter the fill (even alpha-only). antialiased (mode 1): off, plain coverage; a thickened face keeps it.
        CGContextSetShouldSmoothFonts(cg, !color && (mode == 0 || c->thick[fid]));
        CGContextSetAllowsFontSubpixelPositioning(cg, true);
        CGContextSetShouldSubpixelPositionFonts(cg, true);
        CGContextSetAllowsFontSubpixelQuantization(cg, false);
        CGContextSetShouldSubpixelQuantizeFonts(cg, false);
        // Thickened faces draw at the luminance that smooths most (white); the id is distinct per thickness, so the shade is unused.
        CGFloat gray = color ? 1 : (c->thick[fid] ? 1.0 : shade_gray(shade));
        CGContextSetGrayFillColor(cg, gray, 1);
        CGPoint p = CGPointMake((CGFloat)-x0 + off, (CGFloat)-y0);
        CGFloat k = CTFontGetMatrix(font).a;
        if (zoom != 1.0f) {
            // Outlines are drawn through a scaled CTM, so the glyph is rasterized at the zoomed size, not stretched from the base bitmap.
            CGContextScaleCTM(cg, zoom, zoom);
            p = CGPointMake(p.x / zoom, p.y / zoom);
        }
        if (color && k != 1 && k > 0) {
            // A bitmap (sbix) glyph ignores the font matrix when drawn (it came out at the point size in a box sized for the matrix:
            // half-size emoji below the baseline at scale 2). Draw it as CTLineDraw does: the unmatrixed font under a scaled CTM.
            CGAffineTransform id = CGAffineTransformIdentity;
            CTFontRef plain = CTFontCreateCopyWithAttributes(font, CTFontGetSize(font), &id, NULL);
            if (plain) {
                CGContextScaleCTM(cg, k, k);
                p = CGPointMake(p.x / k, p.y / k);
                CTFontDrawGlyphs(plain, &g, &p, 1, cg);
                CFRelease(plain);
            } else {
                CTFontDrawGlyphs(font, &g, &p, 1, cg);
            }
        } else {
            CTFontDrawGlyphs(font, &g, &p, 1, cg);
        }
        CGContextRelease(cg);
    }
    return ZR_CT_OK;
}

int zr_ct_raster_zoom(zr_ct *c, uint32_t fid, uint32_t glyph, float dx, uint32_t shade, uint32_t mode, float zoom, uint8_t *buf, size_t cap,
                      zr_ct_bitmap *out) {
    if (!c || !out || (cap && !buf) || glyph > 0xFFFF || !(dx >= 0 && dx < 1) || shade > 3 || mode > 1) return ZR_CT_INVALID;
    if (!(zoom >= 1.0f / 64.0f && zoom <= 4.0f)) return ZR_CT_INVALID;
    memset(out, 0, sizeof *out);
    int64_t b[4];
    bool color = false, empty = true;
    int rc = glyph_box(c, fid, glyph, dx, zoom, b, &color, &empty);
    if (rc != ZR_CT_OK) return rc;
    out->color = color;
    if (empty) return ZR_CT_OK; // blank glyph (space)
    if (b[2] - b[0] > 4096 || b[3] - b[1] > 4096) return ZR_CT_TOO_BIG;
    out->w = (uint16_t)(b[2] - b[0]);
    out->h = (uint16_t)(b[3] - b[1]);
    out->left = (int16_t)b[0];
    out->top = (int16_t)b[3];
    size_t need = (size_t)out->w * out->h * (color ? 4 : 1);
    if (need > cap) return ZR_CT_TOO_BIG;
    memset(buf, 0, need);
    return glyph_draw(c, fid, glyph, dx, shade, mode, zoom, color, b[0], b[1], out->w, out->h, buf);
}

int zr_ct_glyph_box(zr_ct *c, uint32_t fid, uint32_t glyph, float dx, float zoom, int32_t out[4], int *color) {
    if (!c || !out || !color || glyph > 0xFFFF || !(dx >= 0 && dx < 1)) return ZR_CT_INVALID;
    if (!(zoom >= 1.0f / 64.0f && zoom <= 4.0f)) return ZR_CT_INVALID;
    out[0] = out[1] = out[2] = out[3] = 0;
    int64_t b[4];
    bool col = false, empty = true;
    int rc = glyph_box(c, fid, glyph, dx, zoom, b, &col, &empty);
    if (rc != ZR_CT_OK) return rc;
    *color = col;
    if (empty) return ZR_CT_OK;
    if (b[0] < INT32_MIN / 2 || b[1] < INT32_MIN / 2 || b[2] > INT32_MAX / 2 || b[3] > INT32_MAX / 2) return ZR_CT_TOO_BIG;
    out[0] = (int32_t)b[0];
    out[1] = (int32_t)b[1];
    out[2] = (int32_t)b[2];
    out[3] = (int32_t)b[3];
    return ZR_CT_OK;
}

int zr_ct_raster_window(zr_ct *c, uint32_t fid, uint32_t glyph, float dx, uint32_t shade, uint32_t mode, float zoom, int32_t left, int32_t top, uint32_t w,
                        uint32_t h, uint8_t *buf, size_t cap) {
    if (!c || !buf || glyph > 0xFFFF || !(dx >= 0 && dx < 1) || shade > 3 || mode > 1 || w == 0 || h == 0 || w > 4096 || h > 4096) return ZR_CT_INVALID;
    if (!(zoom >= 1.0f / 64.0f && zoom <= 4.0f)) return ZR_CT_INVALID;
    if (fid >= c->nfonts) return ZR_CT_FONT;
    bool color = (CTFontGetSymbolicTraits(c->fonts[fid]) & kCTFontTraitColorGlyphs) != 0;
    size_t need = (size_t)w * h * (color ? 4 : 1);
    if (need > cap) return ZR_CT_TOO_BIG;
    memset(buf, 0, need);
    return glyph_draw(c, fid, glyph, dx, shade, mode, zoom, color, left, (int64_t)top - (int64_t)h, w, h, buf);
}

uint32_t zr_ct_font_cache_count(const zr_ct *c) {
    return c ? c->ncache : 0;
}

void zr_ct_invalidate_fonts(zr_ct *c) {
    if (!c) return;
    drop_font_cache(c);
    c->seen_epoch = atomic_load_explicit(&font_epoch, memory_order_acquire);
}

// "OS/2" as a sfnt table tag.
#define ZR_CT_TAG_OS2 0x4F532F32u

// Metrics of a face, in device pixels (see zr_ct_cell_metrics). Computed once per cache entry.
static void measure_cell(CTFontRef f, zr_ct_cell *out) {
    UniChar ch = 'M';
    CGGlyph g = 0;
    if (!CTFontGetGlyphsForCharacters(f, &ch, &g, 1) || g == 0) {
        ch = '0';
        CTFontGetGlyphsForCharacters(f, &ch, &g, 1);
    }
    CGSize adv = CGSizeZero;
    if (g != 0) CTFontGetAdvancesForGlyphs(f, kCTFontOrientationHorizontal, &g, &adv, 1);
    out->advance = (float)adv.width;
    out->ascent = (float)CTFontGetAscent(f);
    out->descent = (float)CTFontGetDescent(f);
    out->leading = (float)CTFontGetLeading(f);
    // CoreText's underline position is y up (negative below the baseline); the cell metrics are y down.
    out->underline_position = -(float)CTFontGetUnderlinePosition(f);
    out->underline_thickness = (float)CTFontGetUnderlineThickness(f);
    // Strikeout: OS/2 yStrikeoutPosition (y up, big-endian int16 at byte 28), scaled from design units. Without an
    // OS/2 table, half the x-height.
    out->strikeout_position = -(float)CTFontGetXHeight(f) / 2;
    // Strikethrough inputs read the x-height itself and the OS/2 strikeout size and position. Here they are
    // device pixels like the rest of the metrics (the decorations divide them by the scale): y up.
    out->x_height = (float)CTFontGetXHeight(f);
    out->cap_height = (float)CTFontGetCapHeight(f);
    out->os2_strike_position = 0;
    out->os2_strike_size = 0;
    out->has_os2_strike = 0;
    CFDataRef os2 = CTFontCopyTable(f, ZR_CT_TAG_OS2, 0);
    if (os2) {
        unsigned upem = CTFontGetUnitsPerEm(f);
        if (CFDataGetLength(os2) >= 30 && upem > 0) {
            const uint8_t *p = CFDataGetBytePtr(os2);
            int16_t size = (int16_t)(((uint16_t)p[26] << 8) | p[27]);
            int16_t strike = (int16_t)(((uint16_t)p[28] << 8) | p[29]);
            out->strikeout_position = -(float)((double)strike * CTFontGetSize(f) * CTFontGetMatrix(f).a / upem);
            // The em in device pixels: the point size over the units per em, times the font matrix (the device scale), as every other
            // metric of the face is.
            double em = CTFontGetSize(f) * CTFontGetMatrix(f).a / upem;
            out->os2_strike_position = (float)((double)strike * em);
            out->os2_strike_size = (float)((double)size * em);
            out->has_os2_strike = 1;
        }
        CFRelease(os2);
    }
}

int zr_ct_cell_metrics(zr_ct *c, const zr_ct_font *d, zr_ct_cell *out) {
    if (!c || !out || !d) return ZR_CT_INVALID;
    int vrc = validate_descriptor(d);
    if (vrc != ZR_CT_OK) return vrc;
    memset(out, 0, sizeof *out);
    int rc = ZR_CT_OK;
    @autoreleasepool {
        font_entry *e = entry_for(c, d, &rc);
        if (e) {
            if (!e->cell_ready) {
                measure_cell(e->font, &e->cell);
                e->cell_ready = 1;
            }
            *out = e->cell;
            out->fallback = e->fallback;
        }
    }
    return rc;
}

// The metrics of a registry font (its own face at its own size, as zr_ct_cell_metrics reports them for its descriptor), measured once per id
// and kept with the id: a decoration reads the metrics of every face under a run (taking the maximum across faces).
int zr_ct_font_cell(zr_ct *c, uint32_t fid, zr_ct_cell *out) {
    if (!c || !out) return ZR_CT_INVALID;
    if (fid >= c->nfonts) return ZR_CT_FONT;
    @autoreleasepool {
        if (!c->fcell_ready[fid]) {
            measure_cell(c->fonts[fid], &c->fcell[fid]);
            c->fcell_ready[fid] = 1;
        }
    }
    *out = c->fcell[fid];
    out->fallback = 0;
    return ZR_CT_OK;
}

int zr_ct_font_info(zr_ct *c, uint32_t fid, uint32_t *traits, uint8_t *name, size_t cap, size_t *name_len) {
    if (!c || !traits || !name_len || (cap && !name)) return ZR_CT_INVALID;
    if (fid >= c->nfonts) return ZR_CT_FONT;
    CTFontRef f = c->fonts[fid];
    *traits = (uint32_t)CTFontGetSymbolicTraits(f);
    int rc = ZR_CT_OK;
    @autoreleasepool {
        CFStringRef ps = CTFontCopyPostScriptName(f);
        if (!ps) {
            rc = ZR_CT_FAILED;
        } else {
            CFIndex chars = CFStringGetLength(ps), used = 0;
            CFStringGetBytes(ps, CFRangeMake(0, chars), kCFStringEncodingUTF8, 0, false, NULL, 0, &used);
            if ((size_t)used > cap) {
                rc = ZR_CT_TOO_BIG;
            } else {
                CFStringGetBytes(ps, CFRangeMake(0, chars), kCFStringEncodingUTF8, 0, false, name, (CFIndex)cap, &used);
                *name_len = (size_t)used;
            }
            CFRelease(ps);
        }
    }
    return rc;
}

// ---- Font changes and the installed families (platform service 18, core/fonts_wire.zig) ----

enum { ZR_CT_MAX_LISTENERS = 8 };
static struct {
    pthread_mutex_t lock;
    zr_ct_font_listener fn[ZR_CT_MAX_LISTENERS];
    void *user[ZR_CT_MAX_LISTENERS];
} listeners = {.lock = PTHREAD_MUTEX_INITIALIZER};

// Moves the epoch and tells every listener, under the listeners' lock: `zr_ct_font_unlisten` therefore returns only when no callback of its slot
// is running. A callback completes a request (the request lock) and never listens or unlistens.
static void font_bump(void) {
    uint32_t now = atomic_fetch_add_explicit(&font_epoch, 1, memory_order_release) + 1;
    pthread_mutex_lock(&listeners.lock);
    for (int i = 0; i < ZR_CT_MAX_LISTENERS; i++) {
        if (listeners.fn[i]) listeners.fn[i](listeners.user[i], now);
    }
    pthread_mutex_unlock(&listeners.lock);
}

uint32_t zr_ct_font_epoch(void) {
    return atomic_load_explicit(&font_epoch, memory_order_acquire);
}

// One observer for the process, installed on first use. Process scope posts to the local center, session scope to the distributed one
// (CTFontManager.h); a distributed notification is delivered through the run loop of the thread that registered, which is the owner (main)
// thread when the font service starts first, as it does in an application.
void zr_ct_font_watch_start(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), &font_epoch, fonts_changed, kCTFontManagerRegisteredFontsChangedNotification, NULL,
                                        CFNotificationSuspensionBehaviorDeliverImmediately);
#if !TARGET_OS_IPHONE
        CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), &font_epoch, fonts_changed, kCTFontManagerRegisteredFontsChangedNotification, NULL,
                                        CFNotificationSuspensionBehaviorDeliverImmediately);
#endif
    });
}

int zr_ct_font_listen(zr_ct_font_listener fn, void *user) {
    if (!fn) return -1;
    zr_ct_font_watch_start();
    int slot = -1;
    pthread_mutex_lock(&listeners.lock);
    for (int i = 0; i < ZR_CT_MAX_LISTENERS; i++) {
        if (!listeners.fn[i]) {
            listeners.fn[i] = fn;
            listeners.user[i] = user;
            slot = i;
            break;
        }
    }
    pthread_mutex_unlock(&listeners.lock);
    return slot;
}

void zr_ct_font_unlisten(int slot) {
    if (slot < 0 || slot >= ZR_CT_MAX_LISTENERS) return;
    pthread_mutex_lock(&listeners.lock);
    listeners.fn[slot] = NULL;
    listeners.user[slot] = NULL;
    pthread_mutex_unlock(&listeners.lock);
}

#ifdef ZR_TEST_HOOKS
void zr_ct_font_changed_for_test(void) {
    font_bump();
}
#endif

// The CSS weight (100..900) of a CoreText weight trait (-1..1): the nearest of the named weights CoreText documents.
static uint16_t css_weight(double trait) {
    static const double anchor[9] = {-0.8, -0.6, -0.4, 0.0, 0.23, 0.3, 0.4, 0.56, 0.62};
    int best = 3;
    double gap = 1e9;
    for (int i = 0; i < 9; i++) {
        double d = fabs(trait - anchor[i]);
        if (d < gap) {
            gap = d;
            best = i;
        }
    }
    return (uint16_t)((best + 1) * 100);
}

// One installed family while the enumeration groups its descriptors.
@interface ZRFamily : NSObject
@property(nonatomic, copy) NSString *name;
@property(nonatomic, copy) NSString *localized;
@property(nonatomic) BOOL monospace;
@property(nonatomic, strong) NSMutableSet<NSNumber *> *faces; // weight * 2 + italic
@end
@implementation ZRFamily
@end

// The wire's order of names: ASCII case ignored, then the raw bytes (core/fonts_wire.zig `nameOrder`).
static NSComparisonResult name_order(ZRFamily *a, ZRFamily *b) {
    const unsigned char *x = (const unsigned char *)a.name.UTF8String, *y = (const unsigned char *)b.name.UTF8String;
    for (;; x++, y++) {
        unsigned char lx = *x, ly = *y;
        if (lx >= 'A' && lx <= 'Z') lx = (unsigned char)(lx + 32);
        if (ly >= 'A' && ly <= 'Z') ly = (unsigned char)(ly + 32);
        if (lx != ly) return lx < ly ? NSOrderedAscending : NSOrderedDescending;
        if (!lx) break;
    }
    int raw = strcmp(a.name.UTF8String, b.name.UTF8String);
    return raw < 0 ? NSOrderedAscending : raw > 0 ? NSOrderedDescending : NSOrderedSame;
}

static void put16(NSMutableData *d, uint16_t v) {
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    [d appendBytes:b length:2];
}
static void put32(NSMutableData *d, uint32_t v) {
    uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    [d appendBytes:b length:4];
}

// Enumerates the visible installed families (core/fonts_wire.zig's list, no registered faces). The epoch is read before the enumeration, so a change
// during it leaves the stamp stale and the next call rebuilds. ZR_CT_CANCELED when *cancel became non-zero, ZR_CT_TOO_BIG over `cap` bytes.
static int build_families(volatile int *cancel, uint32_t epoch, size_t cap, uint8_t **out, size_t *out_len) {
    @autoreleasepool {
        CTFontCollectionRef col = CTFontCollectionCreateFromAvailableFonts(NULL);
        if (!col) return ZR_CT_FAILED;
        CFArrayRef descs = CTFontCollectionCreateMatchingFontDescriptors(col);
        CFRelease(col);
        if (!descs) return ZR_CT_FAILED;
        NSMutableDictionary<NSString *, ZRFamily *> *groups = [NSMutableDictionary dictionary];
        CFIndex n = CFArrayGetCount(descs);
        int rc = ZR_CT_OK;
        for (CFIndex i = 0; i < n && rc == ZR_CT_OK; i++) {
            if ((i & 127) == 0 && cancel && *cancel) {
                rc = ZR_CT_CANCELED;
                break;
            }
            CTFontDescriptorRef d = (CTFontDescriptorRef)CFArrayGetValueAtIndex(descs, i);
            CFStringRef family = (CFStringRef)CTFontDescriptorCopyAttribute(d, kCTFontFamilyNameAttribute);
            if (!family) continue;
            NSString *name = (__bridge_transfer NSString *)family;
            if (name.length == 0 || [name hasPrefix:@"."]) continue; // the system's hidden faces (".SF NS ...") are not for apps
            ZRFamily *g = groups[name];
            if (!g) {
                g = [ZRFamily new];
                g.name = name;
                g.faces = [NSMutableSet set];
                CFStringRef lang = NULL;
                CFStringRef loc = (CFStringRef)CTFontDescriptorCopyLocalizedAttribute(d, kCTFontFamilyNameAttribute, &lang);
                if (lang) CFRelease(lang);
                if (loc) {
                    NSString *l = (__bridge_transfer NSString *)loc;
                    if (![l isEqualToString:name]) g.localized = l;
                }
                groups[name] = g;
            }
            double weight = 0;
            uint32_t symbolic = 0;
            CFDictionaryRef traits = (CFDictionaryRef)CTFontDescriptorCopyAttribute(d, kCTFontTraitsAttribute);
            if (traits) {
                NSDictionary *t = (__bridge_transfer NSDictionary *)traits;
                NSNumber *w = t[(__bridge NSString *)kCTFontWeightTrait];
                NSNumber *s = t[(__bridge NSString *)kCTFontSymbolicTrait];
                if ([w isKindOfClass:[NSNumber class]]) weight = w.doubleValue;
                if ([s isKindOfClass:[NSNumber class]]) symbolic = s.unsignedIntValue;
            }
            if (symbolic & kCTFontTraitMonoSpace) g.monospace = YES;
            [g.faces addObject:@(css_weight(weight) * 2u + ((symbolic & kCTFontTraitItalic) ? 1u : 0u))];
        }
        CFRelease(descs);
        if (rc != ZR_CT_OK) return rc;

        // The names the wire can carry, in the wire's order; the rest are counted, never silently dropped.
        NSMutableArray<ZRFamily *> *kept = [NSMutableArray array];
        uint32_t skipped = 0;
        for (ZRFamily *g in groups.allValues) {
            if ([g.name lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > ZR_CT_FAMILY_MAX_NAME) skipped++;
            else [kept addObject:g];
        }
        [kept sortUsingComparator:^NSComparisonResult(ZRFamily *a, ZRFamily *b) { return name_order(a, b); }];
        NSMutableData *blob = [NSMutableData dataWithCapacity:64 * 1024];
        put32(blob, 1);
        put32(blob, epoch);
        put32(blob, (uint32_t)kept.count);
        put32(blob, skipped);
        for (ZRFamily *g in kept) {
            const char *name = g.name.UTF8String;
            const char *loc = g.localized ? g.localized.UTF8String : "";
            size_t nl = strlen(name), ll = strlen(loc);
            if (ll > ZR_CT_FAMILY_MAX_NAME) { // a localized spelling the wire cannot carry is left out; the name stays
                loc = "";
                ll = 0;
            }
            NSArray<NSNumber *> *faces = [g.faces.allObjects sortedArrayUsingSelector:@selector(compare:)];
            if (faces.count > ZR_CT_FAMILY_MAX_FACES) return ZR_CT_FAILED;
            put16(blob, (uint16_t)nl);
            put16(blob, (uint16_t)ll);
            put16(blob, (uint16_t)faces.count);
            put16(blob, g.monospace ? 1 : 0);
            [blob appendBytes:name length:nl];
            [blob appendBytes:loc length:ll];
            for (NSNumber *f in faces) {
                put16(blob, (uint16_t)(f.unsignedIntValue / 2));
                put16(blob, (uint16_t)(f.unsignedIntValue % 2));
            }
            if (blob.length > cap) return ZR_CT_TOO_BIG;
        }
        // Copied out before the pool drains: the autoreleased data must not escape it.
        uint8_t *copy = malloc(blob.length);
        if (!copy) return ZR_CT_NOMEM;
        memcpy(copy, blob.bytes, blob.length);
        *out = copy;
        *out_len = blob.length;
        return ZR_CT_OK;
    }
}

static struct {
    pthread_mutex_t lock;
    uint8_t *blob;
    size_t len;
    uint32_t epoch;
    uint32_t builds;
} families = {.lock = PTHREAD_MUTEX_INITIALIZER};

// The installed families as a wire list (a malloc'd copy for `zr_ct_free_blob`), from the process cache while the font epoch is the one it was
// built at. One build at a time (later callers wait and then find it cached); *cancel is read between descriptors.
int zr_ct_list_families(volatile int *cancel, size_t cap, uint8_t **blob, size_t *len) {
    if (!blob || !len) return ZR_CT_INVALID;
    *blob = NULL;
    *len = 0;
    zr_ct_font_watch_start();
    pthread_mutex_lock(&families.lock);
    uint32_t epoch = zr_ct_font_epoch();
    int rc = ZR_CT_OK;
    if (!families.blob || families.epoch != epoch) {
        uint8_t *fresh = NULL;
        size_t fresh_len = 0;
        rc = build_families(cancel, epoch, cap, &fresh, &fresh_len);
        if (rc == ZR_CT_OK) {
            free(families.blob);
            families.blob = fresh;
            families.len = fresh_len;
            families.epoch = epoch;
            families.builds++;
        }
    }
    if (rc == ZR_CT_OK) {
        if (families.len > cap) {
            rc = ZR_CT_TOO_BIG;
        } else {
            uint8_t *out = malloc(families.len);
            if (!out) {
                rc = ZR_CT_NOMEM;
            } else {
                memcpy(out, families.blob, families.len);
                *blob = out;
                *len = families.len;
            }
        }
    }
    pthread_mutex_unlock(&families.lock);
    return rc;
}

void zr_ct_free_blob(uint8_t *blob) {
    free(blob);
}

uint32_t zr_ct_families_builds(void) {
    pthread_mutex_lock(&families.lock);
    uint32_t n = families.builds;
    pthread_mutex_unlock(&families.lock);
    return n;
}
