#version 450
// FX6a only: the composite copy of the blurred layer, the port of `fx6a_copy` in gpu/metal/render_fx6a.metal: a linear sample, clamped
// to transparent black outside the source (the sampler's border, Vulkan VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK).
layout(set = 0, binding = 0) uniform sampler2D source;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(source, v_uv);
}
