#version 450
// The vertex stage of every effect program: one fixed module (docs/decisions/custom-effects.md), so the varyings match by construction.
// The layer's quad is the four corners of a triangle strip; zr_local is the corner in layer-local points, the fragment's p.
layout(push_constant, std430) uniform EffectPush {
    vec2 frame;   // the target's size in points (y down, as the other vertex stages)
    vec2 origin;  // the layer's origin on the target, in points
    vec2 size;    // the layer's size in points
    vec2 local;   // the layer's origin relative to the owner's border box, in points
} push;

layout(location = 0) out vec2 zr_local;

void main() {
    uint id = uint(gl_VertexIndex);
    vec2 corner = vec2(float(id & 1u), float(id >> 1u));
    zr_local = push.local + corner * push.size;
    vec2 p = push.origin + corner * push.size;
    gl_Position = vec4(p / push.frame * 2.0 - 1.0, 0.0, 1.0);
}
