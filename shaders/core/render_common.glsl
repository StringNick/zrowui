// The render pass's resources and varyings, shared by render.vert, render.frag and render_core.frag (docs/decisions/shaders.md).
// Vulkan-dialect GLSL 4.50, the canonical source; SPIR-V, MSL and HLSL are generated from it (scripts/gen-shaders.ts).
#ifndef ZROWUI_RENDER_COMMON_GLSL
#define ZROWUI_RENDER_COMMON_GLSL

#include "inst.gen.glsl"

// Descriptor set 0 of the render pipelines:
//   0  the frame's instance rows (Inst, 64 bytes each), read by the vertex and fragment stages; `InstWords` is the same buffer as 32-bit
//      words, for the clip mask payload the CPU packs into the rows' bytes (batch.zig `copyPayload`): reading those bytes through a float
//      would let a denormal or NaN pattern be flushed or quieted, a word read is exact
//   1  the mask glyph atlas (R8), 2 the colour glyph atlas (RGBA8, premultiplied), read texel by texel
// Descriptor set 1 (render.frag): the picture levels (`image_levels` textures, level k at k) at 0, their sampler at 1.
layout(std430, set = 0, binding = 0) readonly buffer Instances {
    Inst insts[];
};
layout(std430, set = 0, binding = 0) readonly buffer InstWords {
    uint inst_words[];
};

layout(push_constant, std430) uniform Push {
    RenderPush push;
};

const uint kExt = ext_flag;
const uint kWorld = world_flag;
const uint kRow = ~(ext_flag | world_flag);

// Straight color to premultiplied.
vec4 premul(vec4 c) {
    return vec4(c.rgb * c.a, c.a);
}

// The border side a point of a box belongs to: 0 top, 1 right, 2 bottom, 3 left, the order the per-side colours are written in
// (batch.zig `rowsOf`). The point belongs to the side whose edge it is nearest in widths of that side's border (w: top, right,
// bottom, left; a side of zero width is never nearest); ties go to the earlier side. Dashes and per-side colours both use it.
int borderSide(vec2 p, vec4 rect, vec4 w) {
    vec2 q = p - rect.xy;
    float dt = w.x > 0.0 ? q.y / w.x : 1e9;
    float dr = w.y > 0.0 ? (rect.z - q.x) / w.y : 1e9;
    float db = w.z > 0.0 ? (rect.w - q.y) / w.z : 1e9;
    float dl = w.w > 0.0 ? q.x / w.w : 1e9;
    if (dt <= dr && dt <= db && dt <= dl) return 0;
    if (dr <= db && dr <= dl) return 1;
    if (db <= dl) return 2;
    return 3;
}

#endif
