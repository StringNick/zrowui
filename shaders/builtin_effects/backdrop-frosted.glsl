// Frosted backdrop with gaussian blur + Rec.709 saturation adjustment + optional tint + rounded corners.
// Block (32 B, 8 u32 words): params (saturate, use_blur, corner_radius, unused), tint (straight RGBA).
#pragma zrowui input backdrop
#pragma zrowui input backdropBlur

layout(std140, set = 0, binding = 1) uniform BackdropFrosted {
    vec4 params; // saturate (1.0 = identity), use_blur (>= 0.5 samples zr_backdropBlur), corner_radius (DIP), unused
    vec4 tint;   // straight RGBA tint composited over blurred/saturated backdrop
} u;

float rrect_sdf(vec2 p, vec2 size, float radius) {
    float r = clamp(radius, 0.0, min(size.x, size.y) * 0.5);
    vec2 h = size * 0.5;
    vec2 q = abs(p - h) - (h - vec2(r));
    return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

vec4 effect(vec2 p) {
    float scale = max(zr_scale, 1e-4);
    vec4 orig = zr_backdrop_at(p);
    vec4 src = u.params.y >= 0.5 ? zr_backdrop_blur_at(p) : orig;

    vec3 rgb = src.a > 1e-4 ? (src.rgb / src.a) : vec3(0.0);
    float y = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    rgb = clamp(mix(vec3(y), rgb, max(u.params.x, 0.0)), 0.0, 1.0);
    vec4 adjusted = vec4(rgb * src.a, src.a);

    float ta = clamp(u.tint.a, 0.0, 1.0);
    vec4 fx = vec4(u.tint.rgb * ta, ta) + adjusted * (1.0 - ta);

    if (u.params.z > 0.0) {
        float aa = 0.5 / scale;
        float mask = 1.0 - smoothstep(-aa, aa, rrect_sdf(p, max(zr_size, vec2(1.0)), u.params.z));
        return mix(orig, fx, mask);
    }
    return fx;
}
