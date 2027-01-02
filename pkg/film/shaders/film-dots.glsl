// A ground: a field of dots that swells in slow waves. `one` is the distance between dots in points.
float hash21(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(hash21(i), hash21(i + vec2(1.0, 0.0)), f.x), mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), f.x), f.y);
}

float fbm(vec2 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 5; i++) {
        s += a * vnoise(p);
        p = vec2(1.6 * p.x - 1.2 * p.y, 1.2 * p.x + 1.6 * p.y) + 11.7;
        a *= 0.5;
    }
    return s;
}

vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    vec4 w0 = zr_word(0);
    float time = w0.y, one = w0.z;
    vec4 c1 = zr_word(1), c2 = zr_word(2), c3 = zr_word(3);
    float cell = max(one, 4.0);
    vec2 id = floor(p / cell);
    vec2 f = (fract(p / cell) - 0.5) * cell;
    vec2 q = (id * cell - size * 0.5) / size.y;
    float n = fbm(q * 1.7 + vec2(time * 0.05, -time * 0.035));
    float r = cell * 0.36 * smoothstep(0.30, 0.78, n);
    float k = (1.0 - smoothstep(-0.6, 0.6, (length(f) - r) * zr_scale / 1.4)) * step(0.15, r);
    vec3 ground = c1.rgb * (1.0 - 0.5 * dot(uv - 0.5, uv - 0.5));
    return vec4(mix(ground, mix(c2.rgb, c3.rgb, smoothstep(0.45, 0.8, n)), k), 1.0);
}
