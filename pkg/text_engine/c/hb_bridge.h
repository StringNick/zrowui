#ifndef ZROWUI_HB_BRIDGE_H
#define ZROWUI_HB_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Draw command kinds (flat collector for hb_draw_funcs).
enum {
    ZR_HB_DRAW_MOVE = 0,
    ZR_HB_DRAW_LINE = 1,
    ZR_HB_DRAW_QUAD = 2,
    ZR_HB_DRAW_CUBIC = 3,
    ZR_HB_DRAW_CLOSE = 4,
};

// Paint command kinds (flat collector for hb_paint_funcs).
enum {
    ZR_HB_PAINT_PUSH_TRANSFORM = 0,
    ZR_HB_PAINT_POP_TRANSFORM = 1,
    ZR_HB_PAINT_PUSH_CLIP_GLYPH = 2,
    ZR_HB_PAINT_PUSH_CLIP_RECT = 3,
    ZR_HB_PAINT_POP_CLIP = 4,
    ZR_HB_PAINT_COLOR = 5,
    ZR_HB_PAINT_IMAGE = 6,
    ZR_HB_PAINT_LINEAR_GRAD = 7,
    ZR_HB_PAINT_RADIAL_GRAD = 8,
    ZR_HB_PAINT_SWEEP_GRAD = 9,
    ZR_HB_PAINT_PUSH_GROUP = 10,
    ZR_HB_PAINT_POP_GROUP = 11,
};

// Collector status codes.
enum {
    ZR_HB_OK = 0,
    ZR_HB_ERR_OOM = 1,
    ZR_HB_ERR_LIMIT = 2,
    ZR_HB_ERR_ARG = 3,
};

// 32-byte flat draw command.
typedef struct ZrHbDrawOp {
    uint32_t kind;
    uint32_t pad;
    float x1;
    float y1;
    float x2;
    float y2;
    float x3;
    float y3;
} ZrHbDrawOp;

// 12-byte color stop matching hb_color_stop_t.
typedef struct ZrHbColorStop {
    float offset;
    int32_t is_foreground;
    uint32_t color;
} ZrHbColorStop;

// 48-byte flat paint command.
typedef struct ZrHbPaintCmd {
    uint32_t kind;
    uint32_t aux0;
    uint32_t aux1;
    uint32_t aux2;
    float a0;
    float a1;
    float a2;
    float a3;
    float a4;
    float a5;
    uint32_t pad0;
    uint32_t pad1;
} ZrHbPaintCmd;

// 28-byte image metadata entry stored alongside paint commands.
typedef struct ZrHbImageInfo {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    int32_t x_bearing;
    int32_t y_bearing;
    int32_t ext_width;
    int32_t ext_height;
} ZrHbImageInfo;

// 24-byte shaped glyph output (flattened from hb_glyph_info_t + hb_glyph_position_t).
typedef struct ZrHbShapedGlyph {
    uint32_t id;
    uint32_t cluster;
    int32_t x_advance;
    int32_t y_advance;
    int32_t x_offset;
    int32_t y_offset;
    uint32_t flags;
    uint32_t pad;
} ZrHbShapedGlyph;

// 32-byte axis info matching hb_ot_var_axis_info_t.
typedef struct ZrHbAxisInfo {
    uint32_t axis_index;
    uint32_t tag;
    uint32_t name_id;
    uint32_t flags;
    float min_value;
    float default_value;
    float max_value;
    uint32_t reserved;
} ZrHbAxisInfo;

// 16-byte glyph extents matching hb_glyph_extents_t.
typedef struct ZrHbGlyphExtents {
    int32_t x_bearing;
    int32_t y_bearing;
    int32_t width;
    int32_t height;
} ZrHbGlyphExtents;

// 16-byte OpenType feature matching hb_feature_t.
typedef struct ZrHbFeature {
    uint32_t tag;
    uint32_t value;
    uint32_t start;
    uint32_t end;
} ZrHbFeature;

// 8-byte variation matching hb_variation_t.
typedef struct ZrHbVariation {
    uint32_t tag;
    float value;
} ZrHbVariation;

// Blob / Face / Font / Buffer lifecycle and queries.
uint64_t zr_hb_blob_create_copy(const uint8_t *data, size_t len);
uint64_t zr_hb_blob_create_readonly(uint64_t ptr_raw, uint32_t len);
void zr_hb_blob_destroy(uint64_t blob_h);
uint32_t zr_hb_blob_get_length(uint64_t blob_h);
uint64_t zr_hb_blob_copy_data(uint64_t blob_h, uint8_t *out, size_t out_cap);

uint64_t zr_hb_face_count(uint64_t blob_h);
uint64_t zr_hb_face_create(uint64_t blob_h, uint32_t index);
void zr_hb_face_destroy(uint64_t face_h);
uint32_t zr_hb_face_get_upem(uint64_t face_h);
uint32_t zr_hb_face_get_glyph_count(uint64_t face_h);
uint64_t zr_hb_face_reference_table(uint64_t face_h, uint32_t tag);
uint32_t zr_hb_face_read_table(uint64_t face_h, uint32_t tag, uint8_t *out, size_t out_cap);

uint64_t zr_hb_font_create(uint64_t face_h);
void zr_hb_font_destroy(uint64_t font_h);
void zr_hb_font_set_scale(uint64_t font_h, int32_t x_scale, int32_t y_scale);
void zr_hb_font_set_ptem(uint64_t font_h, float ptem);
void zr_hb_font_set_embolden(uint64_t font_h, float x_em, float y_em);
void zr_hb_font_set_variations(uint64_t font_h, const ZrHbVariation *vars, size_t len);
int32_t zr_hb_font_get_nominal_glyph(uint64_t font_h, uint32_t cp, uint32_t *out_glyph);
int32_t zr_hb_font_get_variation_glyph(uint64_t font_h, uint32_t cp, uint32_t vs, uint32_t *out_glyph);
int32_t zr_hb_font_get_glyph_h_advance(uint64_t font_h, uint32_t glyph);
int32_t zr_hb_font_get_glyph_extents(uint64_t font_h, uint32_t glyph, ZrHbGlyphExtents *out_ext);

int32_t zr_hb_ot_color_has_layers(uint64_t face_h);
int32_t zr_hb_ot_color_has_paint(uint64_t face_h);
int32_t zr_hb_ot_color_has_png(uint64_t face_h);
int32_t zr_hb_ot_color_has_svg(uint64_t face_h);
int32_t zr_hb_ot_color_glyph_has_paint(uint64_t face_h, uint32_t glyph);
uint32_t zr_hb_ot_color_glyph_layer_count(uint64_t face_h, uint32_t glyph);
uint64_t zr_hb_ot_color_glyph_reference_png(uint64_t font_h, uint32_t glyph);

int32_t zr_hb_ot_var_has_data(uint64_t face_h);
int32_t zr_hb_ot_var_find_axis_info(uint64_t face_h, uint32_t axis_tag, ZrHbAxisInfo *out_info);

uint64_t zr_hb_buffer_create(void);
void zr_hb_buffer_destroy(uint64_t buf_h);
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
);
uint32_t zr_hb_buffer_copy_glyphs(
    uint64_t buf_h,
    uint32_t start,
    ZrHbShapedGlyph *out,
    size_t out_cap
);
int32_t zr_hb_ascii_classify(
    uint64_t font_h,
    uint32_t script_tag,
    uint8_t *out_flags,
    size_t out_cap
);

uint32_t zr_hb_script_from_iso15924_tag(uint32_t tag);
size_t zr_hb_version_string(uint8_t *out, size_t out_cap);

// Flat draw command buffer.
uint64_t zr_hb_draw_buf_create(void);
void zr_hb_draw_buf_destroy(uint64_t h);
void zr_hb_draw_buf_clear(uint64_t h);
int32_t zr_hb_font_draw_glyph_collect(
    uint64_t font_h,
    uint32_t glyph,
    uint64_t draw_buf_h,
    uint32_t max_ops,
    uint32_t *out_count,
    int32_t *out_drew_ok
);
uint32_t zr_hb_draw_buf_count(uint64_t h);
uint32_t zr_hb_draw_buf_copy_ops(uint64_t h, uint32_t start, ZrHbDrawOp *out, size_t out_cap);

// Flat paint command buffer (replaces all 13 re-entrant hb_paint_funcs callbacks).
uint64_t zr_hb_paint_buf_create(void);
void zr_hb_paint_buf_destroy(uint64_t h);
void zr_hb_paint_buf_clear(uint64_t h);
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
);
uint32_t zr_hb_paint_buf_cmd_count(uint64_t h);
uint32_t zr_hb_paint_buf_copy_cmds(uint64_t h, uint32_t start, ZrHbPaintCmd *out, size_t out_cap);
uint32_t zr_hb_paint_buf_stop_count(uint64_t h);
uint32_t zr_hb_paint_buf_copy_stops(uint64_t h, uint32_t start, ZrHbColorStop *out, size_t out_cap);
uint32_t zr_hb_paint_buf_draw_count(uint64_t h);
uint32_t zr_hb_paint_buf_copy_draws(uint64_t h, uint32_t start, ZrHbDrawOp *out, size_t out_cap);
uint32_t zr_hb_paint_buf_image_count(uint64_t h);
int32_t zr_hb_paint_buf_get_image_info(uint64_t h, uint32_t idx, ZrHbImageInfo *out_info);
uint32_t zr_hb_paint_buf_image_byte_len(uint64_t h, uint32_t idx);
uint32_t zr_hb_paint_buf_copy_image_bytes(uint64_t h, uint32_t idx, uint8_t *out, size_t out_cap);

// Owned byte buffer + mmap font file helpers (zero std.Unsafe in Blood).
uint64_t zr_hb_bytes_alloc_copy(const uint8_t *data, size_t len);
void zr_hb_bytes_free(uint64_t ptr_raw);
uint32_t zr_hb_bytes_copy_out(uint64_t ptr_raw, uint32_t len, uint32_t offset, uint8_t *out, size_t out_cap);
int32_t zr_hb_file_map(const uint8_t *path, size_t path_len, uint64_t *out_ptr, uint32_t *out_len);
void zr_hb_file_unmap(uint64_t ptr_raw, uint32_t len);

// Optional dynamic Thai dictionary breaker (libthai.so.0 via dlopen).
int32_t zr_hb_thai_open(const uint8_t *soname, size_t soname_len, uint64_t *out_handle);
void zr_hb_thai_close(uint64_t h);
int32_t zr_hb_thai_status(uint64_t h);
int32_t zr_hb_thai_find_breaks(uint64_t h, const int32_t *wide, size_t wide_len, int32_t *out_pos, size_t pos_cap);

// Optional dynamic fontconfig wrapper (libfontconfig.so.1 via dlopen).
int32_t zr_hb_fc_open(const uint8_t *soname, size_t soname_len, uint64_t *out_handle);
void zr_hb_fc_close(uint64_t h);
int32_t zr_hb_fc_last_error(uint64_t h, uint8_t *out, size_t out_cap);
uint64_t zr_hb_fc_load_default_config(uint64_t h);
uint64_t zr_hb_fc_load_config_file(uint64_t h, const uint8_t *path, size_t path_len);
void zr_hb_fc_config_destroy(uint64_t h, uint64_t cfg_h);
int32_t zr_hb_fc_config_upto_date(uint64_t h, uint64_t cfg_h);
int32_t zr_hb_fc_weight_from_ot(uint64_t h, int32_t ot_weight);
int32_t zr_hb_fc_weight_to_ot(uint64_t h, int32_t fc_weight);
uint64_t zr_hb_fc_pattern_make(
    uint64_t h,
    uint64_t cfg_h,
    const uint8_t *preferred,
    size_t preferred_len,
    const uint8_t *family,
    size_t family_len,
    int32_t ot_weight,
    int32_t slant,
    const uint8_t *lang,
    size_t lang_len
);
void zr_hb_fc_pattern_destroy(uint64_t h, uint64_t pat_h);
uint64_t zr_hb_fc_font_match(uint64_t h, uint64_t cfg_h, uint64_t pat_h);
uint64_t zr_hb_fc_font_sort(uint64_t h, uint64_t cfg_h, uint64_t pat_h);
uint32_t zr_hb_fc_font_set_count(uint64_t h, uint64_t set_h);
uint64_t zr_hb_fc_font_set_get(uint64_t h, uint64_t set_h, uint32_t index);
void zr_hb_fc_font_set_destroy(uint64_t h, uint64_t set_h);
uint32_t zr_hb_fc_pat_get_string(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, uint8_t *out, size_t out_cap);
int32_t zr_hb_fc_pat_get_int(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, int32_t *out_val);
int32_t zr_hb_fc_pat_get_double(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, double *out_val);
int32_t zr_hb_fc_pat_get_bool(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, int32_t *out_val);
uint64_t zr_hb_fc_pat_copy_charset(uint64_t h, uint64_t pat_h);
int32_t zr_hb_fc_charset_has_char(uint64_t h, uint64_t cs_h, uint32_t cp);
void zr_hb_fc_charset_destroy(uint64_t h, uint64_t cs_h);

// Windows DirectWrite system font discovery (implemented in c/win_dwrite.c on _WIN32).
int32_t zr_hb_win_find_font_path(
    const uint8_t *family_utf8,
    size_t family_len,
    uint16_t weight,
    int32_t italic,
    uint8_t *out_path_utf8,
    size_t out_cap,
    uint32_t *out_len,
    uint32_t *out_face_index
);
int32_t zr_hb_win_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len);
int32_t zr_hb_win_user_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len);
int32_t zr_hb_win_file_exists(const uint8_t *path_utf8, size_t path_len);

#ifdef __cplusplus
}
#endif

#endif
