// CoreText shim for the U1 text path: shaping with the system font (line
// breaking, ellipsis, font fallback) and glyph rasterization through
// CoreGraphics. Plain C ABI, fixed-width types. A context is used from one
// thread at a time; it needs no AppKit and no window.
#ifndef ZROW_CORETEXT_H
#define ZROW_CORETEXT_H
#include <stddef.h>
#include <stdint.h>

typedef struct zr_ct zr_ct;

enum {
    ZR_CT_OK = 0,
    ZR_CT_INVALID = 1,  // bad argument or text that is not UTF-8
    ZR_CT_NOMEM = 2,
    ZR_CT_TOO_BIG = 3,  // glyph collection limit exceeded, or bitmap larger than the buffer
    ZR_CT_FONT = 4,     // unknown font id, no font, or the font registry is full
    ZR_CT_FAILED = 5,
    ZR_CT_CANCELED = 6, // a family enumeration stopped by its cancel flag
    ZR_CT_NEED_PARAS = 7, // zr_ct_measure: nothing cached for the text and no paragraph directions given; call again with them
};

typedef struct {
    uint32_t glyph;
    uint32_t font; // id from this context's font registry (face + size)
    float x;       // pen position from the line's left edge
    float y;       // offset down from the line baseline, device pixels
    uint32_t cluster; // UTF-16 index (from the text's start) of the first character of the glyph's cluster
    uint32_t attribute; // 0 base, otherwise index+1 in the attribute list
    float advance;
    uint32_t rune;      // the code point of the cluster's first character, for an attributed glyph (0 otherwise, and for a truncation token)
} zr_ct_glyph;
_Static_assert(sizeof(zr_ct_glyph) == 32 && offsetof(zr_ct_glyph, y) == 12 && offsetof(zr_ct_glyph, cluster) == 16, "CoreText glyph layout");

// One attributed run as the shim takes it: the run record of the rich text wire (`text.richtext.Run`, 36 words, 144 bytes) as it is, so a shape copies
// no run (platform/macos/coretext.zig passes the engine's runs). The shim reads the range, the mask, size (2), weight (4), italic (8), spacing (128)
// and an inline object's width (2048 | 128); the words of a run's family (1, a FONT_FAMILY handle: `family`, `family_generation`) and fontVariant
// (`ZR_CT_RUN_VARIANT`) are resolved by the Zig side into `zr_ct_run_fonts`. The other bits are paint only: the colours, decorations (32, 64, 512, 1024,
// 8192, 262144) and their style, thickness and offset (32768, 65536, 131072), the background and its box (256, 4096).
typedef struct {
    uint32_t start, end, mask, family;
    float size;
    uint32_t weight, italic, color, underline, strike;
    float spacing;
    uint32_t background;
    float bg_pad_x, bg_pad_y, bg_radius;
    uint32_t family_generation, variant_lo, variant_hi, deco_style;
    float deco_thickness, underline_offset;
    // Version 5 (docs/decisions/run-styles-v5.md). The shadow words (paint only) and the transform (applied to the text before the shape) are not
    // read here; the feature and variation handles (ZR_CT_RUN_FEATURES, ZR_CT_RUN_VARIATIONS) are resolved by the Zig side into `zr_ct_run_fonts`;
    // the baseline shift (ZR_CT_RUN_BASELINE_SHIFT: `shift_kind` 0 points, 1 super, 2 sub) moves the run's glyphs and grows a natural line box.
    uint32_t shadow_color;
    float shadow_dx, shadow_dy, shadow_radius;
    uint32_t transform, features_index, features_generation, variations_index, variations_generation, shift_kind;
    float shift;
    uint32_t icon_index, icon_generation;
    float icon_size, icon_gap;
} zr_ct_attribute;
_Static_assert(sizeof(zr_ct_attribute) == 144 && offsetof(zr_ct_attribute, shift_kind) == 120 && offsetof(zr_ct_attribute, icon_index) == 128, "CoreText run attribute (the rich text run record, core/richtext.zig Run)");
enum {
    ZR_CT_RUN_VARIANT = 16384u,
    ZR_CT_RUN_FEATURES = 2097152u,
    ZR_CT_RUN_VARIATIONS = 4194304u,
    ZR_CT_RUN_BASELINE_SHIFT = 8388608u,
    ZR_CT_RUN_LETTER_SPACING_EM = 67108864u,
    ZR_CT_RUN_MASK_ALL = 268435455u, // every bit a run may carry (core/richtext.zig `mask_all` and the inline object bit 2048)
};
// core/richtext.zig `super_em`, `sub_em`: the shift of a super / sub run in its font's size.
#define ZR_CT_SUPER_EM 0.35f
#define ZR_CT_SUB_EM 0.2f

typedef struct {
    uint32_t first, count; // glyph range
    float top, baseline;   // from the top of the block
    float width, height;   // width without trailing whitespace
    // Union of the bounding boxes of the line's fonts, relative to a glyph's pen x (font coordinates, pixels):
    // every glyph's ink lies within [x + ink_left, x + ink_right]. Both 0 for a line without glyphs;
    // -INFINITY/INFINITY (unknown) when a font of the line's glyphs reports a null, empty or nonfinite box.
    float ink_left, ink_right;
    // The same union vertically, relative to the baseline, y down: ink_top is negative above it, ink_bottom positive below.
    // -INFINITY/INFINITY with the horizontal envelope unknown; 0, 0 for a line without glyphs.
    float ink_top, ink_bottom;
    // The line's start offset from the box's start edge (the paragraph indent on a first line, device pixels; the glyphs are relative to the line's own
    // left edge) and ZR_CT_LINE_* flags: its paragraph direction.
    float x;
    uint32_t flags;
} zr_ct_line;
enum { ZR_CT_LINE_RTL = 1u, ZR_CT_LINE_FITTED_ELLIPSIS = 2u };

// A line's half-open UTF-16 range in the shaped text (CTLineGetStringRange); the hard break that ends a line belongs to it.
typedef struct {
    uint32_t start, end;
} zr_ct_range;

// Request-only source observations for the exact CTLine used to shape glyphs. Not hit geometry: callers must qualify
// character edges independently. All ranges and glyph indices are half-open; synthetic runs have no source range.
typedef struct {
    uint32_t line, glyph_first, glyph_count, source_start, source_end, flags;
    // Synthetic token's replaced source range, not glyph ownership; zero for source runs.
    uint32_t token_start, token_end;
    double token_left, token_right;
} zr_ct_visual_run;
_Static_assert(sizeof(zr_ct_visual_run) == 48 && offsetof(zr_ct_visual_run, token_left) == 32, "visual run layout");
enum { ZR_CT_VISUAL_RTL = 1u, ZR_CT_VISUAL_SYNTHETIC = 2u, ZR_CT_VISUAL_NONMONOTONIC = 4u };

typedef struct {
    uint16_t w, h;
    int16_t left, top; // bitmap left from the pen, rows from its top to the baseline
    uint8_t color;     // 1: RGBA8 premultiplied, w*h*4 bytes; 0: A8 coverage, w*h bytes
    uint8_t pad[3];
} zr_ct_bitmap;

// Caret stops (text editing): one zr_ct_cline per shaped line, in line order, with its stops in
// zr_ct_stop[first .. first + count). A stop is a position given to zr_ct_shape_caret (grapheme boundary) that lies in
// the line's text, with the x of the caret before the character there (lead) and after the one before it (trail).
typedef struct {
    uint32_t utf8, utf16; // a position of the text in both units
} zr_ct_pos;

typedef struct {
    uint32_t utf16, utf8; // offsets from the start of the text
    float lead, trail;    // from the line's left edge; they differ only between runs of opposite direction
} zr_ct_stop;

typedef struct {
    uint32_t first, count; // stops of this line; at least one
    uint8_t rtl;           // direction of the line's paragraph (the one given to zr_ct_shape)
    uint8_t truncated;     // holds an ellipsis for dropped text: the stops are those of the kept text; a head or middle cut [a, b) has stops at a and b only
    uint8_t pad[6];
} zr_ct_cline;

// A paragraph of the text and its base writing direction, decided by the caller (ZrowUI's isRTL rule, text/bidi) and
// forced on CoreText's typesetter: `utf16` is where it starts; the first starts at 0, starts ascend.
typedef struct {
    uint32_t utf16;
    uint32_t rtl;
} zr_ct_para;

// ABI 47 font faces: `zr_ct_face_make` parses a font file for a face of the declared style (the CSS weight range `weight_min`..`weight_max`,
// italic or not): ZR_CT_OK with an opaque face that holds the members the style may use (a collection has several), ZR_CT_FONT for bytes that
// are not a font or hold no member of that style, ZR_CT_NOMEM. `zr_ct_face_free` releases it (NULL is a no-op). Any thread. The face is owned by
// its resource, not by a CoreText font.
int zr_ct_face_make(const uint8_t *bytes, size_t len, uint32_t weight_min, uint32_t weight_max, int italic, const void **out);
void zr_ct_face_free(const void *face);

int zr_ct_create(zr_ct **out);
void zr_ct_destroy(zr_ct *ctx);

// Font descriptor (ZT4a). `size` is in device pixels, `weight` CSS-style (100..900), `family` the system face
// used when no name in `names` is installed (0 system, 1 monospace, 2 serif: Times New Roman, Times, Georgia). `names` is an ordered family list: the first
// installed one is the primary face, the rest are the cascade (CoreText's cascade list), then the system fallback
// for glyphs none has. A name that is not installed is skipped and reported in `fallback` (bit i for names[i]), never
// an error. `italic` picks the primary family's italic face when it has one (no synthetic oblique: otherwise upright,
// with ZR_CT_FALLBACK_ITALIC; a weight of 600 or more on a face that is not bold is reported as ZR_CT_FALLBACK_BOLD). `features` are OpenType settings on the primary face, in any order (the same settings in any
// order are the same face; a tag given twice is refused). `thicken` draws every non-color glyph of the shape with Core Text's
// strongest font smoothing (a registry property of the font id, so atlas keys stay correct). Every array is borrowed for the
// call. Refusals come before any face is made: a cap (ZR_CT_MAX_*: names, feature count, name bytes) is ZR_CT_TOO_BIG; a
// malformed or repeated name or tag is ZR_CT_FONT; a bad number, family or flag is ZR_CT_INVALID.
typedef struct {
    const uint8_t *utf8;
    size_t len;
} zr_ct_name;

typedef struct {
    uint8_t tag[4];   // printable ASCII, space-padded on the right for short tags
    uint32_t value;   // 0 off, 1 on, others pick an alternate
} zr_ct_feature;

// Text v24 (fontVariationSettings): one variation axis coordinate of the primary face, in the axis's units. The tag follows the feature tag rule;
// the value is finite. CoreText clamps it to the axis; an axis the face lacks is ignored.
typedef struct {
    uint8_t tag[4];
    float value;
} zr_ct_variation;
_Static_assert(sizeof(zr_ct_variation) == 8, "CoreText variation (core/font_settings.zig Variation)");

int zr_ct_family_installed(const uint8_t *name, size_t len);

// ABI 47: a font face the context registered (`zr_ct_face_make`), chosen by the caller for one name of the list. `face` NULL: the name is
// an installed system family, looked up by name. A registered face is a descriptor made from its font bytes: it has no name lookup, its
// weight comes from the variation (a variable face) and its style from `italic`. `weight_min`..`weight_max` is its CSS weight range.
typedef struct {
    const void *face;
    uint32_t weight_min;
    uint32_t weight_max;
    uint32_t italic;
    uint32_t reserved; // 0
} zr_ct_face;

typedef struct {
    float size;   // device pixels
    // Device pixels per point (finite, > 0; 1 for unscaled text). The face is laid out at size / scale points, so its optical size
    // (the opsz axis of a variable face) follows the point size, and it is drawn at `scale` through its CoreText font matrix CTM.
    float scale;
    uint32_t weight;
    uint32_t family;
    uint32_t italic;
    uint32_t thicken;
    const zr_ct_name *names;
    size_t nnames;
    const zr_ct_feature *features;
    size_t nfeatures;
    // ABI 47: per name, the registered face to use (`faces[i].face`), or NULL for a system family; `nfaces` 0 (no registry) or nnames.
    // `faces_epoch` is the registry's face epoch: it keys the cache, so a registration makes new faces without a reset.
    const zr_ct_face *faces;
    size_t nfaces;
    uint32_t faces_epoch;
    // Letter spacing: extra advance after every character of the shape, in device pixels (finite; a run's own spacing, mask 128, replaces it).
    // A layout property, not a face one: the face cache ignores it.
    float letter_spacing;
    // Text v24: explicit variation coordinates of the primary face, laid over the automatic ones (the weight's wght on a registered variable face,
    // CoreText's optical size): a wght replaces the weight's value (clamped to a registered face's declared range), an opsz the automatic optical
    // size. Any order, distinct tags (a tag set twice is ZR_CT_FONT), at most ZR_CT_MAX_VARIATIONS (ZR_CT_TOO_BIG); a value that is not finite is
    // ZR_CT_INVALID. Part of the face: the cache keys them in tag order.
    const zr_ct_variation *variations;
    size_t nvariations;
} zr_ct_font;

// text-styles S4b: the font words of a run the Zig side resolved, one per attribute. With mask bit 1 the run's family replaces the base's names and
// generic: `generic` (0 system, 1 monospace, 2 serif) and `names_count` names from `names_first` of `zr_ct_run_fonts.names` (with their registered
// faces from the same index of `faces`, chosen for the run's weight and style). With ZR_CT_RUN_VARIANT the run's features are `features_count` from
// `features_first` of `zr_ct_run_fonts.features` (its fontVariant expanded over the base font's explicit features, or over its own feature settings
// with ZR_CT_RUN_FEATURES). With ZR_CT_RUN_VARIATIONS the run's variation coordinates are `variations_count` from `variations_first` of
// `zr_ct_run_fonts.variations`, replacing the base's. Other words are zero.
typedef struct {
    uint32_t generic, names_first, names_count, features_first, features_count, variations_first, variations_count;
} zr_ct_run_font;
_Static_assert(sizeof(zr_ct_run_font) == 28, "CoreText run font (platform/macos/coretext.zig CRunFont)");
// The run fonts of a shape: `fonts` one per attribute; `faces` NULL without a registry, else one per name; `faces_epoch` the registry's face epoch
// (as zr_ct_font's). A shape whose runs set neither bit passes NULL for the whole struct; a run with either bit and no run fonts is ZR_CT_INVALID.
typedef struct {
    const zr_ct_run_font *fonts;
    const zr_ct_name *names;
    size_t nnames;
    const zr_ct_face *faces;
    const zr_ct_feature *features;
    size_t nfeatures;
    uint32_t faces_epoch;
    const zr_ct_variation *variations;
    size_t nvariations;
} zr_ct_run_fonts;

enum {
    ZR_CT_MAX_NAMES = 8,
    ZR_CT_MAX_NAME_BYTES = 128,
    ZR_CT_MAX_FEATURES = 32, // a style's fontFeatureSettings (16) with its fontVariant (16), text v24
    ZR_CT_MAX_VARIATIONS = 16,
    ZR_CT_MAX_CACHED_FONTS = 64, // resolved descriptors kept per context (bounded LRU, not the registry)
    ZR_CT_FALLBACK_ITALIC = 1u << ZR_CT_MAX_NAMES,
    ZR_CT_FALLBACK_BOLD = 1u << (ZR_CT_MAX_NAMES + 1), // a bold request (weight 600 or more) that the primary face is not bold for
};

// Shapes UTF-8 text in the font `font` (see zr_ct_font). max_width <= 0: no wrapping (hard newlines still break). max_lines
// 0: unlimited; otherwise lines past the limit are dropped and, with `ellipsis`,
// the last line is truncated with U+2026 when text was dropped: `ellipsis` 1 at its end, 2 at its start, 3 in its middle
// (kCTLineTruncationEnd/Start/Middle over all the text left from the line's start; 0 is none). The output
// arrays are owned by ctx and valid until the next zr_ct_shape or destroy.
// glyph_limit bounds total collected glyphs (zero means zero), returning
// ZR_CT_TOO_BIG rather than a successful prefix. It does not bound CoreText's
// indivisible typesetter/line allocations, only our glyph/run buffers and
// font registrations after each line's glyph count is known. `fallback` (may be NULL)
// receives the descriptor's fallback report, also on failure it is zero.
// line_height: 0 is natural layout, positive is fixed line height, both in device pixels, one rule (`line_box` in coretext.m):
// a line's Ascent and Descent are the primary face's, raised by its runs' faces; the base is the pitch, or without one the primary face's
// box with its leading; the line is max(base, Ascent + Descent) tall with the box centred in it. Finite and >= 0 (the caller checks it). Empty
// text is one line of that height.
int zr_ct_shape(zr_ct *ctx, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_para *paras, size_t npara,
                const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale, int min_content, const zr_ct_glyph **glyphs, size_t *nglyphs,
                const zr_ct_line **lines, size_t *nlines, float *width, float *height, uint32_t *fallback);
// Copies up to glyphs_cap glyphs and lines_cap lines from the context's last successful zr_ct_shape into caller-owned buffers.
void zr_ct_last_shape_copy(const zr_ct *ctx, zr_ct_glyph *out_glyphs, size_t glyphs_cap,
                           zr_ct_line *out_lines, size_t lines_cap);

// Size of plain text (width of the widest line, height of the lines) as zr_ct_shape reports them for the same arguments with no attributes, no
// min_content, no ellipsis and no glyph limit, without collecting glyphs. The typesetter of the (text, font) is kept between calls and the last widths
// are remembered, so a new width costs a line break, not a shaping. `have_paras` 0 with nothing cached for the text answers ZR_CT_NEED_PARAS: call
// again with the paragraphs (zr_ct_shape's `paras`). `first` is the first line's baseline from the top of the block (what zr_ct_shape's line 0 reports), `last`
// the last line's (what its last line reports; equal to `first` for one line). Non-empty text only. Not with a hanging indent or line ranges set (ZR_CT_INVALID).
int zr_ct_measure(zr_ct *ctx, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height, uint32_t max_lines,
                  const zr_ct_para *paras, size_t npara, int have_paras, float *width, float *height, float *first, float *last);

// Request-only line ranges. While `want` is nonzero every zr_ct_shape* call stores one range per line, in line order, tiling the text
// from 0 to its end (empty text: one empty range; a trailing hard break: a final empty range at the end). zr_ct_line_ranges reads the
// ranges of the last shape (owned by ctx, valid until the next shape). A shape that cannot report a tiling fails with ZR_CT_FAILED.
void zr_ct_want_ranges(zr_ct *ctx, int want);
// Hanging indent: while `indent` > 0 (device pixels; non-finite or negative is 0) every line after a paragraph's first breaks at
// max_width - indent. Placing the lines at the indent is the caller's. Callers set it around a zr_ct_shape* call and clear it after.
void zr_ct_wrap_indent(zr_ct *ctx, float indent);
// Paragraph options (text-paragraph, docs/decisions/text-paragraph.md), the Zig side's `text.Paragraph`. Set around a zr_ct_shape* call like the
// hanging indent and cleared after it (NULL restores the defaults); zr_ct_measure refuses (ZR_CT_INVALID) while any is set. `breaks`, when not NULL,
// is borrowed for the shape: one ZR_CT_BRK_* per UTF-16 position 0..length (nbreaks = length + 1; a shape of another length is ZR_CT_INVALID), the
// opportunities the Zig side tailored (UAX #14 with word-break and break-spaces): FORBID moves a break CoreText suggests back to the last ALLOW before
// it, ALLOW lets a line end there when the line fits. The paragraph directions (`zr_ct_para`) carry a forced writing direction; ZR_CT_PARA_FORCED_DIRECTION
// says they are not the text's own, so a typesetter a measure retained is not reused.
enum {
    ZR_CT_PARA_JUSTIFY = 1u,           // stretch every line ending in a soft break to its wrap width (CTLineCreateJustifiedLine)
    ZR_CT_PARA_BREAK_SPACES = 2u,      // trailing spaces take room: they wrap and count in the line's width
    ZR_CT_PARA_BALANCE = 4u,           // break each paragraph of 2..balance_max lines at the narrowest wrap that keeps its line count
    ZR_CT_PARA_PRETTY = 8u,            // avoid a last line shorter than a third of the wrap (paragraphs of 3 lines or more)
    ZR_CT_PARA_FORCED_DIRECTION = 16u, // the paragraph directions are forced (writingDirection)
    // overflowWrap (text v28, docs/decisions/overflow-wrap.md). Without BREAK_WITHIN a word wider than its line overflows it (the line ends at the word's
    // next opportunity; CoreText's own clusters are not used inside a word); with it (break-word, anywhere) a word that does not fit breaks between
    // clusters, as CoreText does. ANYWHERE also lowers the min-content width (min-content: the widest grapheme, not the widest word).
    ZR_CT_PARA_BREAK_WITHIN = 32u,     // a word that does not fit breaks between clusters (overflowWrap break-word, anywhere)
    ZR_CT_PARA_ANYWHERE = 64u,         // the min-content width is the widest cluster (overflowWrap anywhere)
    ZR_CT_PARA_BOX_TRIM_SHIFT = 7u,    // 2 bits: text.BoxTrim (0 none, 1 start, 2 end, 3 both)
    ZR_CT_PARA_BOX_EDGE_SHIFT = 9u,    // 2 bits: text.BoxEdge (0 auto, 1 cap alphabetic, 2 ex alphabetic, 3 text)
    ZR_CT_PARA_FONT_PADDING_SHIFT = 11u, // 2 bits: text.FontPadding (0 auto, 1 exclude, 2 include)
    ZR_CT_PARA_FIT_ELLIPSIS = 1u << 13,  // device-pixel advance budget for single-line truncation only
};
enum { ZR_CT_BRK_ENGINE = 0, ZR_CT_BRK_FORBID = 1, ZR_CT_BRK_ALLOW = 2 };
typedef struct {
    float indent;         // device pixels: the first line of every paragraph breaks this much narrower (negative: wider) and reports it as zr_ct_line.x; finite
    uint32_t tab_size;    // tab stops every tab_size advances of U+0020 of the primary face (letter spacing included), from the line's start; 0: zero-wide tabs; <= 32
    uint32_t flags;       // ZR_CT_PARA_*
    uint32_t balance_max; // the most lines a balanced paragraph has
    const uint8_t *breaks;
    size_t nbreaks;
} zr_ct_paragraph;
void zr_ct_set_paragraph(zr_ct *ctx, const zr_ct_paragraph *p);
void zr_ct_line_ranges(const zr_ct *ctx, const zr_ct_range **ranges, size_t *n);

// When set, a shape without attributed runs also reports each glyph's advance and rune (zr_ct_glyph.advance, .rune; attribute 0), as an
// attributed shape always does: the decorations of plain text need them. Reset it after the request.
void zr_ct_want_glyph_meta(zr_ct *ctx, int want);
// When requested, shape also records visual runs, in draw order. Borrowed until the next shape, font reset or destroy.
// Reset want after the request. A failed shape never exposes a usable observation.
void zr_ct_want_visual_runs(zr_ct *ctx, int want, size_t work_budget, size_t existing_clusters);
// Include the Zig adapter's optional visual GlyphAttributes copy (three u32 words per glyph) in work admission.
void zr_ct_want_visual_attributes(zr_ct *ctx, size_t existing_capacity);
void zr_ct_visual_runs(const zr_ct *ctx, const zr_ct_visual_run **runs, size_t *n);

// zr_ct_shape plus the caret stops of the result. `pos` are `npos` ascending positions of the text in both units (the
// grapheme boundaries; first 0, last the end); every one inside a line, its ends included, becomes a stop. The caret outputs are owned by ctx like the glyphs and valid until the next
// zr_ct_shape or zr_ct_shape_caret. Returns ZR_CT_INVALID when `pos` does not describe `utf8`.
int zr_ct_shape_caret(zr_ct *ctx, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                      uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_pos *pos, size_t npos,
                      const zr_ct_para *paras, size_t npara, const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale,
                      const zr_ct_glyph **glyphs, size_t *nglyphs, const zr_ct_line **lines, size_t *nlines,
                      float *width, float *height, const zr_ct_cline **clines, size_t *nclines,
                      const zr_ct_stop **stops, size_t *nstops, uint32_t *fallback);

// Word boundaries of UTF-8 text from CFStringTokenizer (dictionary breaks for Thai, Japanese, Chinese ...): strictly
// ascending UTF-8 byte offsets, first 0 and last len (just 0 for empty text), owned by ctx until the next call.
int zr_ct_word_breaks(zr_ct *ctx, const char *utf8, size_t len, const uint32_t **out, size_t *n);

// Font registry: number of faces x sizes (x fallbacks) held, and releasing all of them. Font ids handed out
// by earlier zr_ct_shape calls are invalid afterwards; the registry holds at most ZR_CT_MAX_FONTS.
uint32_t zr_ct_font_count(const zr_ct *ctx);
void zr_ct_reset_fonts(zr_ct *ctx);
enum { ZR_CT_MAX_FONTS = 256 };

// Resolved-descriptor cache: how many descriptors it holds (at most ZR_CT_MAX_CACHED_FONTS). It keeps its own references, so
// a reset of the registry leaves it as it is. It empties itself when the system's registered fonts change (the font manager's
// notification), and zr_ct_invalidate_fonts empties it on demand. Registry ids stay valid across both.
uint32_t zr_ct_font_cache_count(const zr_ct *ctx);
void zr_ct_invalidate_fonts(zr_ct *ctx);

// Printable ASCII (U+0020..U+007E) of the primary face of `font`, for laying a run out without a typesetter when the face's layout tables cannot
// change it (the Zig adapter's fast path, text/ascii_shaper.zig). `serial` names this resolution of the descriptor in the context: the same
// descriptor resolves to the same serial until its cache entry is rebuilt (a font change, an eviction), and a serial is never reused, so data
// learned from a face is valid exactly while zr_ct_ascii_serial reports its serial. `glyphs` from CTFontGetGlyphsForCharacters (0: missing),
// `advances` from CTFontGetAdvancesForGlyphs (device pixels, the font matrix applied), the face's ascent, descent and leading, its ink box as
// a shape's line reports it, and the registry id of the face as plain shapes give their glyphs (UINT32_MAX when the registry is full).
enum { ZR_CT_ASCII_COUNT = 95, ZR_CT_ASCII_AAT = 1, ZR_CT_ASCII_FVAR = 2, ZR_CT_ASCII_NO_TABLES = 4, ZR_CT_ASCII_TRAK = 8 };
typedef struct {
    uint64_t serial;
    uint32_t font;
    uint32_t flags; // ZR_CT_ASCII_AAT: a morx, mort, kerx or kern table; ZR_CT_ASCII_TRAK: a trak table (tracking: the adapter's probe at the
                    // face's size decides); ZR_CT_ASCII_FVAR: an fvar table; ZR_CT_ASCII_NO_TABLES: no table directory (not an SFNT face:
                    // nothing can be proven about it)
    uint16_t glyphs[ZR_CT_ASCII_COUNT];
    double advances[ZR_CT_ASCII_COUNT];
    double ascent, descent, leading;
    float ink_left, ink_right, ink_top, ink_bottom;
} zr_ct_ascii_metrics;
int zr_ct_ascii_serial(zr_ct *ctx, const zr_ct_font *font, uint64_t *serial);
int zr_ct_ascii_face(zr_ct *ctx, const zr_ct_font *font, zr_ct_ascii_metrics *out);
// The horizontal advances of `n` glyphs of the descriptor's primary face (what zr_ct_ascii_face reports for the character glyphs), for the glyphs
// its substitutions can make of printable ASCII (text/ascii_gsub.zig).
int zr_ct_glyph_advances(zr_ct *ctx, const zr_ct_font *font, const uint16_t *glyphs, size_t n, double *out);
// A run of `n` printable ASCII characters (at most ZR_CT_ASCII_RUN_MAX) laid out by the typesetter as zr_ct_shape lays it out (the attributed string
// of the descriptor's primary face, one left-to-right paragraph, one line), read back without touching the context's shape or measure results (so a
// measure may ask): per character its glyph, its advance and its pen position (CTRunGetAdvances, CTRunGetPositions times the run scale as a shape reports them; device pixels), and the line's
// width less its trailing whitespace. ZR_CT_FAILED when the line is not one glyph per character of the face, in order, on the baseline (another
// face, a ligature, a reordering): the run says nothing about pair kerning then.
enum { ZR_CT_ASCII_RUN_MAX = 512 };
int zr_ct_ascii_run(zr_ct *ctx, const zr_ct_font *font, const char *chars, size_t n, uint16_t *glyphs, double *advances, double *x, double *width);
// The bytes of table `tag` of the primary face of `font`: *len is the table's length (0 when the face has none), written to `buf` only when it
// fits in `cap`.
int zr_ct_face_table(zr_ct *ctx, const zr_ct_font *font, uint32_t tag, uint8_t *buf, size_t cap, size_t *len);

// Metrics of the primary face of `font`, in device pixels: the advance of 'M' (of '0' when 'M' has no glyph), ascent,
// descent and leading, underline position (offset from the baseline, y down, positive below) and thickness, and the
// strikeout position (OS/2 yStrikeoutPosition, y down; x-height / 2 negated without an OS/2 table). `fallback` as in
// zr_ct_shape. ZR_CT_FONT when the descriptor resolves to no font at all. Computed once per resolved descriptor (the device
// size of the descriptor carries the scale).
typedef struct {
    float advance, ascent, descent, leading;
    float underline_position, underline_thickness, strikeout_position;
    uint32_t fallback;
    // Strikethrough inputs (points, device pixels here): the x-height (CTFontGetXHeight), and the OS/2 strikeout position
    // (y up, above the baseline) and size, when the font has an OS/2 table (has_os2_strike is 1).
    float x_height, os2_strike_position, os2_strike_size;
    uint32_t has_os2_strike;
    float cap_height;
} zr_ct_cell;
int zr_ct_cell_metrics(zr_ct *ctx, const zr_ct_font *font, zr_ct_cell *out);

// The ink of glyph `glyph` of registry font `font` between lo and hi points above the baseline (y up), measured across
// the glyph's outline (curves flattened into 16 segments each): *found is 1 with out[0] and out[1] the left and right of the ink, in points
// from the glyph's origin; 0 when the outline does not cross the band (or the glyph has no outline).
int zr_ct_glyph_band(zr_ct *ctx, uint32_t font, uint32_t glyph, double lo, double hi, double out[2], int *found);

// The metrics of registry font `font` (from a shape), as zr_ct_cell_metrics reports them for its descriptor: its own face at its own size,
// measured once per id. ZR_CT_FONT for an id the registry does not hold.
int zr_ct_font_cell(zr_ct *ctx, uint32_t font, zr_ct_cell *out);

// Registry entry `font` (from a shape): its symbolic traits (kCTFontItalicTrait is 1 << 0), its PostScript name written as
// UTF-8 into name (cap bytes, not NUL-terminated; the length in *name_len, ZR_CT_TOO_BIG when it does not fit).
int zr_ct_font_info(zr_ct *ctx, uint32_t font, uint32_t *traits, uint8_t *name, size_t cap, size_t *name_len);

// Whether the face draws an ordinary A8 mask eligible for gamma correction, not colour or synthetic thickening.
int zr_ct_plain_mask(zr_ct *ctx, uint32_t font);
// Rasterizes one glyph into buf (cap bytes) with the pen dx pixels (0 <= dx < 1)
// right of a whole pixel, drawn with font smoothing in the gray of text `shade`
// (0..3: relative luminance 0, 1/4, 1/2, 3/4; smoothing thickens glyphs more the
// lighter the fill), as AppKit draws text. dx and shade are ignored for color
// glyphs. mode (android correction runs in Zig): 0 auto (font smoothing), 1 antialiased (grayscale coverage, no smoothing, except a
// thickened face, whose thickening is smoothing); color glyphs ignore it; above 1 is ZR_CT_INVALID. out is always filled with the geometry; the return value is
// ZR_CT_TOO_BIG when the pixels do not fit.
int zr_ct_raster(zr_ct *ctx, uint32_t font, uint32_t glyph, float dx, uint32_t shade, uint32_t mode, uint8_t *buf, size_t cap,
                 zr_ct_bitmap *out);
// zr_ct_raster at `zoom` (1/64..4) times the face's size: the outline is drawn through a scaled transform, so the bitmap is crisp at the
// zoomed size; dx, the box and the bitmap are in zoomed device pixels.
int zr_ct_raster_zoom(zr_ct *ctx, uint32_t font, uint32_t glyph, float dx, uint32_t shade, uint32_t mode, float zoom, uint8_t *buf, size_t cap,
                      zr_ct_bitmap *out);
// The box zr_ct_raster_zoom would give the glyph with no size limit: out = left, bottom, right, top in zoomed device pixels, y up (top is
// what zr_ct_bitmap.top reports); all zero for a blank glyph. *color: the face has color glyphs. ZR_CT_TOO_BIG: beyond 32-bit pixel coordinates.
int zr_ct_glyph_box(zr_ct *ctx, uint32_t font, uint32_t glyph, float dx, float zoom, int32_t out[4], int *color);
// One window of that glyph at full resolution: w x h pixels (each up to 4096) whose left edge is `left` and whose top edge is `top` in the box's
// coordinates (a window anywhere, also beyond the box: blank there). buf holds w * h bytes (alpha) or w * h * 4 (premultiplied RGBA, a color face).
// ZR_CT_TOO_BIG when cap is smaller.
int zr_ct_raster_window(zr_ct *ctx, uint32_t font, uint32_t glyph, float dx, uint32_t shade, uint32_t mode, float zoom, int32_t left, int32_t top, uint32_t w,
                        uint32_t h, uint8_t *buf, size_t cap);

// The line envelope zr_ct_shape reports for runs whose fonts have the given bounding boxes (n boxes of x, y, w, h, one
// per run with glyphs, as CTFontGetBoundingBox returns them). For tests of the combination rule.
void zr_ct_ink_envelope(const double *boxes, size_t n, float *left, float *right, float *top, float *bottom);

// Font changes and installed families (platform service 18, core/fonts_wire.zig). The epoch moves once per font manager notification. Any thread.
typedef void (*zr_ct_font_listener)(void *user, uint32_t epoch);
uint32_t zr_ct_font_epoch(void);
// Installs the process observer of the font manager's notification (idempotent). The owner thread should call it first: a distributed
// notification is delivered through the run loop of the thread that registered.
void zr_ct_font_watch_start(void);
// Registers `fn` for every epoch move (called on the notifying thread, under a lock, so it must be short and must not listen or unlisten).
// A slot id, or -1 when the 8 slots are taken. `zr_ct_font_unlisten` returns only when no call of that slot is running.
int zr_ct_font_listen(zr_ct_font_listener fn, void *user);
void zr_ct_font_unlisten(int slot);
#ifdef ZR_TEST_HOOKS
// TEST ONLY: what the notification does.
void zr_ct_font_changed_for_test(void);
// TEST ONLY: inject a bad source index or an allocation failure after N visual runs (0 disables each fault).
void zr_ct_test_visual(zr_ct *ctx, int invalid_index, int fail_after);
// TEST ONLY: 1 = run, 2 = edge, 3 = line, 4 = any allocation; 0 disables the fault.
void zr_ct_test_visual_allocation(zr_ct *ctx, int kind);
// Borrow the actual CTLine synchronously after collecting its visual metadata; never retain ctx buffers in the callback.
void zr_ct_test_visual_observer(zr_ct *ctx, void (*observer)(const void *, size_t, void *), void *user);
// TEST ONLY: whether CTFontCopyVariationAxes lists an optical size axis for the primary face of `font` (the oracle of the fvar check).
int zr_ct_test_api_opsz(zr_ct *ctx, const zr_ct_font *font, int *opsz);
#endif
enum { ZR_CT_FAMILY_MAX_NAME = 255, ZR_CT_FAMILY_MAX_FACES = 64 };
// The installed families as an encoded list (core/fonts_wire.zig, no registered faces) in a malloc'd buffer for `zr_ct_free_blob`; cached per
// font epoch for the process. ZR_CT_TOO_BIG over `cap` bytes, ZR_CT_CANCELED when *cancel became non-zero meanwhile. Any thread.
int zr_ct_list_families(volatile int *cancel, size_t cap, uint8_t **blob, size_t *len);
void zr_ct_free_blob(uint8_t *blob);
// How many enumerations the cache has run (a hit does not count).
uint32_t zr_ct_families_builds(void);

#endif
