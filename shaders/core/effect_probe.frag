#version 450
#extension GL_GOOGLE_include_directive : require
// The effect wrapper's fixed fixture (gen-shaders, CE2): the prelude, one declared input (the backdrop, set 1 binding 0) and the tail, with
// an author body that reads the backdrop at the layer point. Its SPIR-V and MSL are committed; the wrapper's output for an author program
// has the same shape, so the fixture keeps the prelude and the tail honest under the pinned tools.
#include "effect_prelude.glsl"

layout(set = 1, binding = 0) uniform sampler2D zr_backdrop;

vec4 effect(vec2 p) {
    return texture(zr_backdrop, (zr_origin + (p - zr_layer.xy) * zr_scale) / zr_target);
}

#include "effect_main.glsl"
