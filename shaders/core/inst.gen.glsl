// Generated from packages/native/src/gpu/shader_layout.zig by `zig build shader-header`: do not edit
// (docs/decisions/shaders.md). The interface the shaders share with the renderer: the structs are the Zig extern structs field for
// field (std430: storage buffers and push constants), the constants are render/batch.zig's.
#ifndef ZROWUI_INST_GEN_GLSL
#define ZROWUI_INST_GEN_GLSL

// 64 bytes
struct Inst {
    vec4 rect; // offset 0
    vec4 radii; // offset 16
    vec4 color; // offset 32
    float kind; // offset 48
    float extra; // offset 52
    uint border; // offset 56
    uint clip; // offset 60
};

// 16 bytes
struct RenderPush {
    vec2 frame; // offset 0
    vec2 target_origin; // offset 8
};

// 40 bytes
struct Fx6aArgs {
    uint d; // offset 0
    uint radius; // offset 4
    float sigma; // offset 8
    uint vertical; // offset 12
    ivec2 origin; // offset 16
    uint tint; // offset 24
    uint rgba; // offset 28
    ivec2 dst; // offset 32
};

const uint kind_fill = 0x0u;
const uint kind_shadow = 0x1u;
const uint kind_mask = 0x2u;
const uint kind_color = 0x3u;
const uint kind_clip = 0x4u;
const uint kind_ext = 0x5u;
const uint kind_image = 0x6u;
const uint image_pixelated = 0x1u;
const uint image_template = 0x2u;
const uint image_r8 = 0x4u;
const uint image_center_edges = 0x8u;
const uint ext_flag = 0x80000000u;
const uint world_flag = 0x40000000u;
const uint class_cont = 0x1u;
const uint class_fill_ext = 0x2u;
const uint class_border = 0x4u;
const uint class_shadow = 0x8u;
const uint class_glyph = 0x10u;
const uint class_clip = 0x20u;
const uint class_opaque = 0x40u;
const uint class_image = 0x80u;
const uint max_clip_depth = 0x100u;
const uint image_levels = 0xeu;

// Fragment specialization constant ids (layout(constant_id = n)), one per batch class bit.
#define kCont_ID 0 // class 0x1
#define kFillExt_ID 1 // class 0x2
#define kBorder_ID 2 // class 0x4
#define kShadow_ID 3 // class 0x8
#define kGlyph_ID 4 // class 0x10
#define kClip_ID 5 // class 0x20
#define kImage_ID 6 // class 0x80

#endif
