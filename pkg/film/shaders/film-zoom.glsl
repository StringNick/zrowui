// Through the picture: the old shot rushes past, the new one comes to rest.
float hash21(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

float ease(float k) {
    k = clamp(k, 0.0, 1.0);
    return k * k * k * (k * (k * 6.0 - 15.0) + 10.0);
}

vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    float progress = zr_word(0).x;
    float e = ease(progress);
    float rush = sin(e * 3.14159265359);
    vec2 m = uv - 0.5;
    vec4 a = vec4(0.0), b = vec4(0.0);
    float j = hash21(p) - 0.5;
    for (int i = 0; i < 16; i++) {
        float k = (float(i) + 0.5 + j) / 16.0 * rush * 0.16;
        a += zr_image0(0.5 + m / (1.0 + e * 0.9 + k));
        b += zr_image1(clamp(0.5 + m / (0.72 + 0.28 * e + k), 0.0, 1.0));
    }
    return mix(a, b, smoothstep(0.3, 0.7, e)) / 16.0;
}
