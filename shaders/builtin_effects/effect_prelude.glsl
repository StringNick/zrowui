// The fixed part every effect program starts with (docs/decisions/custom-effects.md; design section 4). Vulkan-dialect GLSL 4.50 text
// with no version line: `zrowui effect build` writes `#version 450` first, then this text, the sampler declarations the program's
// `input` pragmas name, the author's text and effect_main.glsl. effect_probe.frag is the same concatenation as a checked-in fixture.
//
// Descriptor set 0, binding 0: the builtins, std140, 48 bytes. Binding 1 of set 0 is the author's one uniform block (CE3); set 1 holds the
// declared inputs at their fixed numbers (backdrop 0, content 1, backdropBlur 2, contentBlur 3, image0 4, image1 5).
// Interface version 2 (CE6-0): `p` is relative to the owner's border box, in points; `zr_layer` places the layer the shade draws into.
#ifndef ZROWUI_EFFECT_PRELUDE_GLSL
#define ZROWUI_EFFECT_PRELUDE_GLSL

layout(std140, set = 0, binding = 0) uniform EffectBuiltins {
    vec2 zr_size;    // the owner's border box size in points
    float zr_scale;  // device pixels per point
    float zr_time;   // seconds; 0 unless the descriptor asks for a clock
    vec2 zr_origin;  // the layer's origin in target device pixels
    vec2 zr_target;  // the target's size in device pixels
    vec4 zr_layer;   // xy: the layer's origin relative to the border box (points); zw: the layer's size (points)
};

// Smooth minimum of two signed distances, blended over the distance k (points): the union of two shapes with a soft joint.
float zr_smin(float a, float b, float k) {
    float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return mix(b, a, h) - k * h * (1.0 - h);
}

#endif
