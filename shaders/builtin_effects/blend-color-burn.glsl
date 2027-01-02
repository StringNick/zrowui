// The built-in blend program of `mixBlendMode: "color-burn"` (CE7-6 uses it; CE7-2 builds it): the W3C compositing formula with the content as
// the source and the backdrop as the destination, premultiplied out, source-over composited by the shade's layer. Built by `zrowui effect build`.
#pragma zrowui input content
#pragma zrowui input backdrop

// Helpers shared by the blend programs (the W3C compositing formulas; the separable and non-separable B functions).
vec3 blend_hard(vec3 cb, vec3 cs) {
    vec3 m = cb * 2.0 * cs;
    vec3 s = cb + (2.0 * cs - 1.0) - cb * (2.0 * cs - 1.0);
    return vec3(cs.r <= 0.5 ? m.r : s.r, cs.g <= 0.5 ? m.g : s.g, cs.b <= 0.5 ? m.b : s.b);
}
float blend_d(float cb) { return cb <= 0.25 ? ((16.0 * cb - 12.0) * cb + 4.0) * cb : sqrt(cb); }
vec3 blend_soft(vec3 cb, vec3 cs) {
    vec3 lo = cb - (1.0 - 2.0 * cs) * cb * (1.0 - cb);
    vec3 hi = cb + (2.0 * cs - 1.0) * (vec3(blend_d(cb.r), blend_d(cb.g), blend_d(cb.b)) - cb);
    return vec3(cs.r <= 0.5 ? lo.r : hi.r, cs.g <= 0.5 ? lo.g : hi.g, cs.b <= 0.5 ? lo.b : hi.b);
}
float lum(vec3 c) { return dot(c, vec3(0.3, 0.59, 0.11)); }
float sat(vec3 c) { return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b)); }
vec3 clip_color(vec3 c) {
    float l = lum(c);
    float n = min(c.r, min(c.g, c.b));
    float x = max(c.r, max(c.g, c.b));
    if (n < 0.0) c = l + (c - l) * l / (l - n);
    if (x > 1.0) c = l + (c - l) * (1.0 - l) / (x - l);
    return c;
}
vec3 set_lum(vec3 c, float l) { return clip_color(c + (l - lum(c))); }
vec3 set_sat(vec3 c, float s) {
    float mx = max(c.r, max(c.g, c.b));
    float mn = min(c.r, min(c.g, c.b));
    return mx > mn ? (c - mn) * s / (mx - mn) : vec3(0.0);
}

vec4 effect(vec2 p) {
    vec4 s = zr_content_at(p);
    vec4 b = zr_backdrop_at(p);
    float as = s.a;
    float ab = b.a;
    vec3 cs = as > 0.0 ? s.rgb / as : vec3(0.0);
    vec3 cb = ab > 0.0 ? b.rgb / ab : vec3(0.0);
    vec3 mixed = vec3(cb.r >= 1.0 ? 1.0 : cs.r <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - cb.r) / cs.r), cb.g >= 1.0 ? 1.0 : cs.g <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - cb.g) / cs.g), cb.b >= 1.0 ? 1.0 : cs.b <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - cb.b) / cs.b));
    return vec4(as * ((1.0 - ab) * cs + ab * mixed), as);
}
