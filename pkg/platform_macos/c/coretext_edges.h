// Private CoreText observations; not part of the library's public ABI.
#ifndef ZROW_CORETEXT_EDGES_H
#define ZROW_CORETEXT_EDGES_H
#include "coretext.h"

enum { ZR_CT_EDGE_LIMIT = 4096, ZR_CT_EDGE_LINE_LIMIT = 256 };
typedef struct {
    double offset;       // CoreText units, relative to CTLine origin; no renderer origin parity implied
    int64_t char_index;  // raw CoreText UTF-16 index, not a grapheme boundary
    uint8_t leading;     // logical edge, not primary/secondary
} zr_ct_edge;
// Absolute UTF-16 range in the backing source; first/count only index edges.
typedef struct { uint32_t first, count; int64_t utf16_start, utf16_length; } zr_ct_edge_line;
// The line breaker's source range is not a claim about what remains visible after truncation.
typedef struct { uint32_t first, count, source_start, source_end, flags; } zr_ct_visual_edge_line;
enum { ZR_CT_VISUAL_LINE_TRUNCATED = 1u, ZR_CT_VISUAL_LINE_HARD_BREAK = 2u, ZR_CT_VISUAL_LINE_EMPTY = 4u };
void zr_ct_visual_edges(const zr_ct *ctx, const zr_ct_edge **edges, size_t *edge_count,
                        const zr_ct_visual_edge_line **lines, size_t *line_count);
_Static_assert(sizeof(zr_ct_edge_line) == 24 && offsetof(zr_ct_edge_line, utf16_start) == 8 && offsetof(zr_ct_edge_line, utf16_length) == 16, "edge line layout");
typedef struct {
    const zr_ct_edge *edges;
    const zr_ct_edge_line *lines;
    size_t edge_count, line_count;
    int available;
} zr_ct_edges;

// Explicit opt-in; metadata is all-or-nothing, owned by ctx until any next shape, font reset or destroy.
// Offsets are the unmodified CoreText values for the font matrix (font.scale); no conversion
// to renderer pixels or claim about its origin is made. Synthetic lines and results omitting source at a line limit are unavailable.
__attribute__((visibility("hidden")))
int zr_ct_shape_edges(zr_ct *ctx, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                      uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_para *paras, size_t npara,
                      const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale, int min_content,
                      const zr_ct_glyph **glyphs, size_t *nglyphs, const zr_ct_line **lines, size_t *nlines,
                      float *width, float *height, uint32_t *fallback, zr_ct_edges *edges);
// Caret and edge observations from the same CTLines; edge metadata remains optional.
__attribute__((visibility("hidden")))
int zr_ct_shape_caret_edges(zr_ct *ctx, const char *utf8, size_t len, const zr_ct_font *font, float max_width, float line_height,
                            uint32_t max_lines, uint32_t glyph_limit, int ellipsis, const zr_ct_pos *pos, size_t npos,
                            const zr_ct_para *paras, size_t npara, const zr_ct_attribute *attributes, size_t nattributes, const zr_ct_run_fonts *run_fonts, float attribute_scale,
                            const zr_ct_glyph **glyphs, size_t *nglyphs, const zr_ct_line **lines, size_t *nlines,
                            float *width, float *height, const zr_ct_cline **clines, size_t *nclines,
                            const zr_ct_stop **stops, size_t *nstops, uint32_t *fallback, zr_ct_edges *edges);
#ifdef ZR_TEST_HOOKS
// Opaque CTLine passed only while the shape is running, for independent native enumeration.
typedef void (*zr_ct_edge_observer)(const void *line, size_t index, void *user);
__attribute__((visibility("hidden"))) void zr_ct_test_edges(zr_ct *ctx, int fail_allocation, zr_ct_edge_observer observer, void *user);
// Override the first observed source range for malformed metadata tests; mode 0 disables.
__attribute__((visibility("hidden"))) void zr_ct_test_edge_range(zr_ct *ctx, int mode);
// Force CTLineCreateTruncatedLine's null-result fallback in a test context.
__attribute__((visibility("hidden"))) void zr_ct_test_truncation_failure(zr_ct *ctx, int fail);
#endif
#endif
