// A circle opens from `one`, `two` (0 to 1 of the picture). `c1` is the light on its edge.
float ease(float k) {
    k = clamp(k, 0.0, 1.0);
    return k * k * k * (k * (k * 6.0 - 15.0) + 10.0);
}

vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    vec4 w0 = zr_word(0);
    float progress = w0.x, one = w0.z, two = w0.w;
    vec4 c1 = zr_word(1);
    vec2 at = vec2(one, two);
    vec2 q = (uv - at) * vec2(size.x / size.y, 1.0);
    float far = length(max(at, 1.0 - at) * vec2(size.x / size.y, 1.0));
    float r = ease(progress) * (far + 0.12) - 0.02;
    float d = length(q) - r;
    float px = 1.5 / size.y;
    float wave = sin(progress * 3.14159265359);
    vec2 pull = normalize(q + 1e-5) * exp(-abs(d) * 22.0) * 0.022 * wave;
    vec4 c = mix(zr_image1(clamp(uv - pull, 0.0, 1.0)), zr_image0(clamp(uv + pull, 0.0, 1.0)), smoothstep(-px, px, d));
    return vec4(c.rgb + c1.rgb * exp(-abs(d) * 60.0) * 0.55 * wave, 1.0);
}
