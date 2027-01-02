// Faithful GLSL port of zrow2 waterline-strip.effect.glsl (interface version 2).
// Block (80 B, 20 u32 words): caps, shape, fill, edge, shade.
#pragma zrowui input backdrop

layout(std140, set = 0, binding = 1) uniform WaterlineStrip {
    vec4 caps;  // front centre x, back centre x, pill half length (width / 2 - radius), radius
    vec4 shape; // centre y, height lost at full stretch (DIP), inner edge width (DIP), ring width (DIP)
    vec4 fill;  // lens body, opaque RGB
    vec4 edge;  // inner edge RGB and alpha (alpha 0: none)
    vec4 shade; // contact shadow offset y, blur, alpha; ring alpha
} u;

float lens_sdf(vec2 p) {
    float r = u.caps.w;
    float gap = abs(u.caps.x - u.caps.y);
    float stretch = clamp(gap / max(2.0 * (u.caps.z + r), 1.0), 0.0, 1.0);
    float ry = max(r - 0.5 * u.shape.y * stretch, 0.5);
    float reach = u.caps.z + 0.5 * gap + (r - ry);
    vec2 q = vec2(max(0.0, abs(p.x - 0.5 * (u.caps.x + u.caps.y)) - reach), p.y - u.shape.x);
    return mix(1000.0, length(q) - ry, step(1.0, r));
}

vec4 effect(vec2 p) {
    float scale = max(zr_scale, 1e-4);
    vec4 original = zr_backdrop_at(p);
    float aa = 0.5 / scale;
    float d = lens_sdf(p);
    float mask = 1.0 - smoothstep(-aa, aa, d);
    float blur = max(u.shade.y, 1e-4);
    float contact = u.shade.z * (1.0 - smoothstep(-blur, blur, lens_sdf(p - vec2(0.0, u.shade.x))));
    float ring = u.shade.w * (1.0 - smoothstep(u.shape.w - aa, u.shape.w + aa, d));
    float shadow = (1.0 - (1.0 - contact) * (1.0 - ring)) * (1.0 - mask);
    vec4 under = vec4(original.rgb * (1.0 - shadow), original.a + shadow * (1.0 - original.a));
    float rim = smoothstep(-u.shape.z - aa, -u.shape.z + aa, d);
    vec3 body = mix(u.fill.rgb, u.edge.rgb, u.edge.a * rim);
    return under * (1.0 - mask) + vec4(body, 1.0) * mask;
}
