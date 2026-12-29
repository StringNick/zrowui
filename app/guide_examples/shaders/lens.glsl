// A drop of water over the view. Word 0: `xy` where it is, in points, and `z` its radius. Word 1: its colour.

// How far the drop has bent the ground at `d`, 0 in the middle and 1 at the edge.
float bend(float d) { return 1.0 - sqrt(max(1.0 - d * d, 0.0)); }

vec4 effect(vec2 p) {
    vec4 drop = zr_word(0);
    // The edge breathes a little, in three waves around the drop.
    vec2 from = p - drop.xy;
    float angle = atan(from.y, from.x);
    float radius = drop.z * (1.0 + 0.04 * sin(3.0 * angle + 2.0 * zr_time));
    float d = length(from) / radius;
    if (d >= 1.0) return vec4(zr_backdrop(p).rgb, 1.0);

    // Red and blue leave the drop at slightly different places.
    vec2 at = drop.xy + from * (0.55 + 0.45 * bend(d));
    vec2 apart = from * 0.03 * d;
    vec3 seen = vec3(zr_backdrop(at + apart).r, zr_backdrop(at).g, zr_backdrop(at - apart).b);

    vec4 tint = zr_word(1);
    vec3 color = mix(seen, tint.rgb, tint.a);
    // Light from the top left: a soft rim and one bright spot.
    float rim = smoothstep(0.75, 1.0, d) * max(dot(normalize(from + 0.001), normalize(vec2(-1.0, -1.0))), 0.0);
    float spot = 1.0 - smoothstep(0.0, 0.18, length(from / radius + vec2(0.42, 0.45)));
    color += 0.5 * rim + 0.7 * spot;

    // One pixel of the edge is between inside and outside.
    float edge = clamp((1.0 - d) * radius * zr_scale, 0.0, 1.0);
    return vec4(mix(zr_backdrop(p).rgb, color, edge), 1.0);
}
