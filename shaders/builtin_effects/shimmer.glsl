// Looping raised-cosine shimmer sweep gradient / glow (port of zrow2 shimmer-model.ts).
// Block (64 B, 16 u32 words): base (RGBA), peak (RGBA), timing (cycle, cross_frac, band_frac, angle), style (time_override, intensity, corner_radius, overlay).
#pragma zrowui input backdrop

layout(std140, set = 0, binding = 1) uniform ShimmerParams {
    vec4 base;   // straight RGBA base fill (used when style.w <= 0.5)
    vec4 peak;   // straight RGBA peak glint color
    vec4 timing; // cycle_s, cross_frac, band_frac, angle_rad
    vec4 style;  // time_override (< 0 uses zr_time), intensity, corner_radius, overlay (> 0.5 overlays backdrop)
} u;

float rrect_sdf(vec2 p, vec2 size, float radius) {
    float r = clamp(radius, 0.0, min(size.x, size.y) * 0.5);
    vec2 h = size * 0.5;
    vec2 q = abs(p - h) - (h - vec2(r));
    return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

vec4 effect(vec2 p) {
    float scale = max(zr_scale, 1e-4);
    vec4 bg = zr_backdrop_at(p);

    float t = u.style.x >= 0.0 ? u.style.x : zr_time;
    float cycle = max(u.timing.x, 0.01);
    float cross_frac = clamp(u.timing.y, 0.01, 1.0);
    float band_frac = clamp(u.timing.z, 0.02, 2.0);
    float angle = u.timing.w;

    vec2 dir = vec2(cos(angle), sin(angle));
    vec2 sz = max(zr_size, vec2(1.0));
    float span = abs(sz.x * dir.x) + abs(sz.y * dir.y);
    float bw = max(span * band_frac, 1.0);
    float u_pos = dot(p - sz * 0.5, dir) + span * 0.5;

    float cyc = mod(max(t, 0.0), cycle) / cycle;
    float band = 0.0;
    if (cyc < cross_frac) {
        float local_t = cyc / cross_frac;
        float sweep = mix(-bw * 0.5, span + bw * 0.5, local_t);
        float d = (u_pos - sweep) / (bw * 0.5);
        if (abs(d) < 1.0) {
            band = 0.5 + 0.5 * cos(3.14159265 * d);
        }
    }
    float k = clamp(band * max(u.style.y, 0.0), 0.0, 1.0);
    float aa = 0.5 / scale;
    float mask = 1.0 - smoothstep(-aa, aa, rrect_sdf(p, sz, u.style.z));

    vec4 fx;
    if (u.style.w > 0.5) {
        float pa = clamp(u.peak.a * k, 0.0, 1.0);
        fx = vec4(u.peak.rgb * pa, pa) + bg * (1.0 - pa);
    } else {
        vec4 s = mix(u.base, u.peak, k);
        float sa = clamp(s.a, 0.0, 1.0);
        fx = vec4(s.rgb * sa, sa) + bg * (1.0 - sa);
    }
    return mix(bg, fx, mask);
}
