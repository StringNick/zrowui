// A wave from `one`, `two` (0 to 1 of the picture) breaks the old shot into small tiles with soft corners, which light up as beads and grow into the new one. `c1` is their light.
float hash21(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    vec4 w0 = zr_word(0);
    float progress = w0.x, one = w0.z, two = w0.w;
    vec4 c1 = zr_word(1);
    float cell = max(floor(size.y / 45.0 + 0.5), 4.0);
    vec2 id = floor(p / cell);
    vec2 f = fract(p / cell) - 0.5;
    vec2 mid = clamp((id + 0.5) * cell / size, 0.0, 1.0);
    vec2 at = vec2(one, two);
    vec2 wide = vec2(size.x / size.y, 1.0);
    float far = length(max(at, 1.0 - at) * wide);
    float n = clamp(length((mid - at) * wide) / far, 0.0, 1.0) * 0.8 + hash21(id + 5.0) * 0.2;
    const float width = 0.42;
    float k = clamp((progress - n * (1.0 - width)) / width, 0.0, 1.0);
    float bead = 1.0 - abs(2.0 * k - 1.0);
    bead = bead * bead * (3.0 - 2.0 * bead);
    // In a bead the whole tile has one colour, the one of its middle.
    vec2 s = mix(uv, mid, smoothstep(0.0, 0.45, bead));
    vec4 c = k < 0.5 ? zr_image0(s) : zr_image1(s);
    float half_side = mix(0.5, 0.36, bead);
    float corner = mix(0.0, 0.26, bead);
    vec2 b = abs(f) - half_side + corner;
    float d = length(max(b, 0.0)) + min(max(b.x, b.y), 0.0) - corner;
    float px = 1.0 / (cell * max(zr_scale, 0.001));
    float tile = bead <= 0.0 ? 1.0 : (1.0 - smoothstep(-px, px, d));
    float spark = step(0.86, hash21(id + 31.0));
    vec3 lit = c.rgb + c1.rgb * bead * (0.16 + 0.55 * spark) + bead * 0.12 * (1.0 - smoothstep(-0.45, 0.2, f.y)) * (0.3 + c.rgb);
    return vec4(mix(c.rgb * (1.0 - 0.82 * bead), lit, tile), 1.0);
}
