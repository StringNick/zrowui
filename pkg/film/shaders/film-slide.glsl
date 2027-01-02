// `one`, `two`: where the new shot goes, (-1, 0) to the left. The old one leaves slower and darkens.
float ease(float k) {
    k = clamp(k, 0.0, 1.0);
    return k * k * k * (k * (k * 6.0 - 15.0) + 10.0);
}

vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    vec4 w0 = zr_word(0);
    float progress = w0.x, one = w0.z, two = w0.w;
    float e = ease(progress);
    vec2 d = vec2(one, two);
    vec2 to = uv - d * (e - 1.0);
    if (to.x >= 0.0 && to.y >= 0.0 && to.x <= 1.0 && to.y <= 1.0) return zr_image1(to);
    vec4 c = zr_image0(clamp(uv - d * e * 0.3, 0.0, 1.0));
    return vec4(c.rgb * (1.0 - 0.55 * e), c.a);
}
