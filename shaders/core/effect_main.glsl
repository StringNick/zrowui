// The wrapper's tail (docs/decisions/custom-effects.md; design section 4): the vertex stage's varying in, the premultiplied colour out.
// The author's `vec4 effect(vec2 p)` returns premultiplied colour for the layer-local point p (points).
#ifndef ZROWUI_EFFECT_MAIN_GLSL
#define ZROWUI_EFFECT_MAIN_GLSL

layout(location = 0) in vec2 zr_local;
layout(location = 0) out vec4 zr_color;

void main() {
    zr_color = effect(zr_local);
}

#endif
