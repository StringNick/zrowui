// Burns away along noise. `c1` is the colour of the edge.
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
    float progress = zr_word(0).x;
    vec4 c1 = zr_word(1);
    float n = fbm(p / size.y * 5.0) * 1.15 + (uv.x - 0.5) * 0.35;
    float e = mix(-0.25, 1.35, progress);
    float k = smoothstep(e - 0.015, e + 0.015, n);
    float glow = exp(-abs(n - e) * 26.0) * smoothstep(0.0, 0.1, progress) * (1.0 - smoothstep(0.9, 1.0, progress));
    return vec4(mix(zr_image1(uv), zr_image0(uv), k).rgb + c1.rgb * glow, 1.0);
}
