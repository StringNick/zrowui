#version 450
// The renderer's fragment stage, the port of `ps` in gpu/metal/render.metal: every function is render_frag.glsl's (shared with
// render_replace.frag), the colour blended premultiplied source-over by the pipeline.
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "render_frag.glsl"

layout(location = 0) out vec4 outColor;

void main() {
    Inst i = insts[v_inst];
    float own = ownShape(i) ? rectCoverage(v_p, i.rect, i.radii, (i.clip & kWorld) != 0u) : 0.0;
    float cov = 1.0;
    vec4 c = (kImage && i.kind > 5.5) ? shadeImage(i, own, cov) : shade(i, own);
    float k = cov; // unused here: the coverage the replace composite needs
    outColor = shapeFactors(i, c, k);
}
