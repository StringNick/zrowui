#version 450
// FX6a only: the full-target triangle strip of the composite copy, the port of `fx6a_vs` in gpu/metal/render_fx6a.metal. Vulkan's clip
// space is y down, so the target's top is y = -1 here (the MSL and HLSL are generated with --flip-vert-y).
layout(location = 0) out vec2 v_uv;

void main() {
    uint id = uint(gl_VertexIndex);
    vec2 p = vec2(float(id & 1u), float(id >> 1u));
    gl_Position = vec4(p.x * 2.0 - 1.0, p.y * 2.0 - 1.0, 0.0, 1.0);
    v_uv = p;
}
