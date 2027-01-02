#version 450
// The backdrop-replace composite, the port of `ps_replace` in gpu/metal/render.metal (docs/decisions/custom-effects.md "Backdrop replace"):
// the picture of a material or an app shade drawn inside its shape REPLACES the destination there, out = k * R + (1 - k) * D on every
// channel. Dual-source blending (pipeline.zig `createReplace`: source ONE, destination ONE_MINUS_SRC1_COLOR / ONE_MINUS_SRC1_ALPHA, device
// feature `dualSrcBlend`) does it in one draw: output 0 is the premultiplied colour c = R * k, output 1 the coverage k. Only pictures are
// drawn with it (render/batch.zig `class_replace`), so the shade path is never taken.
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "render_frag.glsl"

layout(location = 0, index = 0) out vec4 outColor;
layout(location = 0, index = 1) out vec4 outCoverage;

void main() {
    Inst i = insts[v_inst];
    float own = (i.border & image_center_edges) == 0u ? rectCoverage(v_p, i.rect, i.radii, (i.clip & kWorld) != 0u) : 0.0;
    float cov = 1.0;
    vec4 c = shadeImage(i, own, cov);
    float k = cov;
    outColor = shapeFactors(i, c, k);
    outCoverage = vec4(k);
}
