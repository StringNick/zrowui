// A wave from the middle carries the new shot with it.
vec4 effect(vec2 p) {
    vec2 size = max(zr_size, vec2(1.0));
    vec2 uv = p / size;
    float progress = zr_word(0).x;
    vec2 q = (uv - 0.5) * vec2(size.x / size.y, 1.0);
    float r = length(q);
    float front = progress * 1.5 - 0.15;
    float d = r - front;
    float w = exp(-d * d * 70.0) * sin(progress * 3.14159265359);
    vec2 push = normalize(q + 1e-5) * w * 0.05;
    float k = 1.0 - smoothstep(-0.10, 0.10, d);
    vec4 a = zr_image0(clamp(uv - push, 0.0, 1.0));
    vec4 b = zr_image1(clamp(uv - push, 0.0, 1.0));
    vec4 c = mix(a, b, k);
    c.r = mix(zr_image0(clamp(uv - push * 1.25, 0.0, 1.0)).r, zr_image1(clamp(uv - push * 1.25, 0.0, 1.0)).r, k);
    c.b = mix(zr_image0(clamp(uv - push * 0.75, 0.0, 1.0)).b, zr_image1(clamp(uv - push * 0.75, 0.0, 1.0)).b, k);
    return vec4(c.rgb + w * 0.05, 1.0);
}
