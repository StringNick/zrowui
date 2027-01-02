// A ground: slow folds of light between three colours. `one` is how strong they are.
float hash21(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    vec4 w0 = zr_word(0);
    float time = w0.y, one = w0.z;
    vec4 c1 = zr_word(1), c2 = zr_word(2), c3 = zr_word(3);
    vec2 q = (p - size * 0.5) / size.y;
    float t = time * 0.22;
    for (int i = 1; i < 5; i++) {
        float k = float(i);
        q += vec2(sin(q.y * 1.7 * k + t * (0.6 + 0.1 * k) + k * 1.9), cos(q.x * 1.5 * k - t * (0.5 + 0.13 * k) + k * 0.7)) * 0.34 / k;
    }
    float f = 0.5 + 0.5 * sin(q.x * 2.1 + q.y * 1.3 + t * 0.4);
    float g = 0.5 + 0.5 * sin(q.y * 2.6 - q.x * 0.9 + 1.7);
    float fold = pow(max(0.5 + 0.5 * sin((q.x + q.y) * 5.0), 0.0), 6.0);
    vec3 c = mix(c1.rgb, c2.rgb, smoothstep(0.15, 0.95, f) * one);
    c = mix(c, c3.rgb, smoothstep(0.55, 1.0, g * (0.55 + 0.45 * f)) * one * 0.85);
    c += c * fold * 0.35 * one;
    c *= 1.0 - 0.75 * dot(uv - 0.5, uv - 0.5);
    return vec4(c + (hash21(p * zr_scale + fract(time) * 61.0) - 0.5) / 128.0, 1.0);
}
