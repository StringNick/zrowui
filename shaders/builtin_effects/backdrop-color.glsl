// The built-in backdrop colour program of `backdropFilter` (CE7-3): the colour stages of color.effect.glsl applied to the backdrop
// (the shade of a backdrop-replace layer). Same block, same packing; built by `zrowui effect build`.
#pragma zrowui input backdrop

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
    vec4 c = zr_backdrop_at(p);  // premultiplied
    if (c.a <= 0.0) return vec4(0.0);
    vec4 u = vec4(c.rgb / c.a, c.a);  // unpremultiplied, as the filter functions are defined
    if (count.x > 0.5) u = filter_stage(u, s0r0, s0r1, s0r2, s0r3, s0o);
    if (count.x > 1.5) u = filter_stage(u, s1r0, s1r1, s1r2, s1r3, s1o);
    if (count.x > 2.5) u = filter_stage(u, s2r0, s2r1, s2r2, s2r3, s2o);
    return vec4(u.rgb * u.a, u.a);
}
