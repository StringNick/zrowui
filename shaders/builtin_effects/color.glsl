// The built-in colour program of `filter` (CE7-3; docs/decisions/custom-effects.md section 10): up to three clamped 4 x 5 colour-matrix stages
// applied in order to the node's own content. Built by `zrowui effect build`; the runtime interns one per package (fx.ts sharing), and the
// stages come from the uniform block that `packages/runtime/src/style-filter.ts` packs (packBlock): stage s is five vec4 at words 20 s to
// 20 s + 19 (the four rows of coefficients, then the four offsets), and `count` is word 60. The validator takes no array members, so each
// vec4 is named.
#pragma zrowui input content

layout(std140, set = 0, binding = 1) uniform ColourStages {
    vec4 s0r0; vec4 s0r1; vec4 s0r2; vec4 s0r3; vec4 s0o;
    vec4 s1r0; vec4 s1r1; vec4 s1r2; vec4 s1r3; vec4 s1o;
    vec4 s2r0; vec4 s2r1; vec4 s2r2; vec4 s2r3; vec4 s2o;
    vec4 count;  // x: the number of stages in use (0 to 3)
};

// One stage: each row's dot product with the unpremultiplied colour plus its offset, clamped to 0..1 (the filter primitive rule).
vec4 filter_stage(vec4 u, vec4 r0, vec4 r1, vec4 r2, vec4 r3, vec4 o) {
    return clamp(vec4(dot(r0, u), dot(r1, u), dot(r2, u), dot(r3, u)) + o, 0.0, 1.0);
}

vec4 effect(vec2 p) {
    vec4 c = zr_content_at(p);  // premultiplied
    if (c.a <= 0.0) return vec4(0.0);
    vec4 u = vec4(c.rgb / c.a, c.a);  // unpremultiplied, as the filter functions are defined
    if (count.x > 0.5) u = filter_stage(u, s0r0, s0r1, s0r2, s0r3, s0o);
    if (count.x > 1.5) u = filter_stage(u, s1r0, s1r1, s1r2, s1r3, s1o);
    if (count.x > 2.5) u = filter_stage(u, s2r0, s2r1, s2r2, s2r3, s2o);
    return vec4(u.rgb * u.a, u.a);
}
