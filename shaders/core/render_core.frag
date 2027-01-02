#version 450
// An opaque fill's core, the port of `ps_core` in gpu/metal/render.metal (render/batch.zig `class_opaque`, `occluderOf`): the pixels of
// the scissor where the fill's coverage is exactly 1, its colour opaque and its opacity 1, drawn without blending, so the pixel is the
// colour. Never a projected draw, a picture or a glyph.
#extension GL_GOOGLE_include_directive : require
#include "render_common.glsl"

layout(location = 2) flat in uint v_inst;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = premul(insts[v_inst].color);
}
