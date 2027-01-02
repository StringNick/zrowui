#version 450
// The renderer's vertex stage, the port of `vs` in gpu/metal/render.metal (docs/decisions/shaders.md). One instanced quad per drawn
// row, a triangle strip of four vertices: the row's rectangle grown by its antialiasing or blur fringe. Positions are framebuffer pixels
// (y down); Vulkan's clip space is y down too, so the y axis is not flipped here (the MSL and HLSL are generated with --flip-vert-y).
#extension GL_GOOGLE_include_directive : require
#include "render_common.glsl"

layout(location = 0) out vec2 v_p;
// Pictures: where in the picture (fractions of it) the pixel is, made at the corners and interpolated, as MyGo's vertex shader does.
layout(location = 1) out vec2 v_tex;
layout(location = 2) flat out uint v_inst;

void main() {
    // gl_InstanceIndex includes the draw's first instance (batches draw instances [first, first + count)).
    uint iid = uint(gl_InstanceIndex);
    uint vid = uint(gl_VertexIndex);
    Inst i = insts[iid];
    v_inst = iid;
    if (i.kind > 3.5 && i.kind < 5.5) {
        // Rows that ride in a batch without being drawn: a degenerate quad outside the clip volume.
        gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
        v_p = vec2(0.0);
        v_tex = vec2(0.0);
        return;
    }
    vec2 corner = vec2(float(vid & 1u), float(vid >> 1u));
    // Grow the quad so antialiasing (fills) and the blur's tails (3 sigma) fit.
    float e = i.kind < 0.5 ? 1.0 : (i.kind < 1.5 ? 3.0 * i.extra + 1.0 : 0.0);
    if ((i.clip & kWorld) != 0u) {
        // CPU pulls a framebuffer-space fringe back through the homography.
        // Use its exact uploaded extent so submitted bounds match this quad.
        e = insts[(i.clip & kRow) - 1u].color.y;
    }
    vec4 r = vec4(i.rect.xy - e, i.rect.zw + 2.0 * e);
    vec2 p = r.xy + corner * r.zw;
    // `p` is in the frame's pixels; the target covers [target_origin, target_origin + frame) of them (a tile or the FX6a canvas of a
    // larger frame: the origin is folded in here rather than into a viewport placed at minus the origin, which could pass the device's
    // viewport limits on a wide target).
    vec2 frame = push.frame;
    vec2 origin = push.target_origin;
    gl_Position = vec4((p - origin) / frame * 2.0 - 1.0, 0.0, 1.0);
    if ((i.clip & kWorld) != 0u) {
        // AABB is never the quad: transform its original drawing-space vertices.
        // Keeping homogeneous w gives perspective-correct local paint/UV interpolation.
        Inst m = insts[(i.clip & kRow) - 1u];
        vec3 q = vec3(dot(m.rect.xyz, vec3(p, 1.0)),
                      dot(vec3(m.rect.w, m.radii.xy), vec3(p, 1.0)),
                      dot(vec3(m.radii.zw, m.color.x), vec3(p, 1.0)));
        gl_Position = vec4((q.xy - origin * q.z) / frame * 2.0 - q.z, 0.0, q.z);
    }
    v_p = p;
    v_tex = vec2(0.0);
    if (i.kind > 5.5) {
        vec4 uvr = insts[iid + 1u].rect;
        v_tex = uvr.xy + (p - i.rect.xy) / i.rect.zw * (uvr.zw - uvr.xy);
    }
}
