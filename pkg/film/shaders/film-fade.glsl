// Cross-dissolve between shots using smoothstep easing.
float ease(float k) {
    k = clamp(k, 0.0, 1.0);
    return k * k * k * (k * (k * 6.0 - 15.0) + 10.0);
}

vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    float progress = zr_word(0).x;
    return mix(zr_image0(uv), zr_image1(uv), ease(progress));
}
