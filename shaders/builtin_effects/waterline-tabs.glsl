// Faithful GLSL port of zrow2 waterline-tabs.effect.glsl (interface version 2).
// Block (112 B, 28 u32 words): caps, drops, layoutBox, impact, base, tint, hue.
#pragma zrowui input backdrop
#pragma zrowui input backdropBlur

layout(std140, set = 0, binding = 1) uniform WaterlineTabs {
    vec4 caps;      // head x, tail x, capsule half length, radius
    vec4 drops;     // three trailing centers, displayed impact epoch
    vec4 layoutBox; // track width, height, paint bleed, selected center y
    vec4 impact;    // press x, target x, target impact epoch, strength
    vec4 base;      // stage-tinted track body (RGB; alpha unused)
    vec4 tint;      // opaque lens body (alpha > 0.5 indicates dark theme)
    vec4 hue;       // accent RGB
} u;

vec3 reading_ground(vec3 c) {
    float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
    if (u.tint.a > 0.5) {
        return c * min(1.0, 0.35 / max(0.001, y));
    }
    return mix(c, vec3(1.0), max(0.0, 0.70 - y) / max(0.001, 1.0 - y));
}

float cap_sdf(vec2 p, float x, float q, float r, float sy) {
    vec2 d = vec2(max(0.0, abs(p.x - x) - q), (p.y - u.layoutBox.w) / max(sy, 1e-4));
    return (length(d) - r) * min(1.0, sy);
}

float bead_sdf(vec2 p, float x, float factor, float lift, float r) {
    float amount = smoothstep(0.22 * r, 1.55 * r, min(abs(x - u.caps.x), abs(x - u.caps.y)));
    vec2 center = vec2(x, u.layoutBox.w + lift * amount * r);
    return length(p - center) - r * factor * amount + (1.0 - amount) * 2.0 * r;
}

vec2 water_sdf(vec2 p) {
    float r = u.caps.w;
    if (r < 1.0) return vec2(1000.0);
    float d = abs(u.caps.x - u.caps.y);
    float thin = clamp(d / max(2.0 * (u.caps.z + r), 1.0), 0.0, 1.0);
    float sy = 1.0 - 0.2 * thin;
    float head = cap_sdf(p, u.caps.x, u.caps.z * (1.0 - 0.25 * thin), r * (1.0 - 0.12 * thin), sy);
    float tail = cap_sdf(p, u.caps.y, u.caps.z * (1.0 - 0.8 * thin), r * (0.62 - 0.12 * thin), sy);
    float main_d = zr_smin(head, tail, max(r * mix(0.08, 0.62, smoothstep(0.0, 0.2, thin)), 1e-5));
    float k = max(r * 0.62, 1e-5);
    float d0 = zr_smin(main_d, bead_sdf(p, u.drops.x, 0.40, 0.26, r), k);
    float d1 = zr_smin(d0, bead_sdf(p, u.drops.y, 0.32, -0.28, r), k);
    float d2 = zr_smin(d1, bead_sdf(p, u.drops.z, 0.26, 0.22, r), k);
    return vec2(d2, main_d);
}

float dome(float d, float w) {
    float t = clamp(-d / max(w, 1e-4), 0.0, 1.0);
    return sqrt(max(0.0, 1.0 - (1.0 - t) * (1.0 - t)));
}

float ripple(vec2 p, float x, float t, float s) {
    float front = length(p - vec2(x, u.layoutBox.w)) - 240.0 * s * max(t, 0.0);
    return step(0.0, t) * exp(-1.7 * t) * sin(front * 0.3 / max(s, 1e-4)) * exp(-front * front / max(700.0 * s * s, 1e-4));
}

vec2 fold(vec2 q, float t) {
    return q + vec2(sin(q.y * 1.1 + t), cos(q.x * 1.3 - t * 0.7)) * 0.6;
}

float caustic_cell(vec2 q) {
    return 1.0 / (1.0 + 16.0 * abs(sin(q.x) * sin(q.y)));
}

float caustics(vec2 p, float t) {
    vec2 q1 = fold(p, t);
    vec2 q2 = fold(q1, t);
    vec2 q3 = fold(q2, t);
    return (caustic_cell(q1) + caustic_cell(q2) + caustic_cell(q3)) / 3.0;
}

float specular_lobe(vec3 n, vec3 l, float power) {
    float nd = max(dot(reflect(-normalize(l), n), vec3(0.0, 0.0, 1.0)), 0.0);
    return nd > 0.0 ? pow(nd, power) : 0.0;
}

vec4 effect(vec2 p) {
    float scale = max(zr_scale, 1e-4);
    float dark = step(0.5, u.tint.a);
    vec2 halved = u.layoutBox.xy * 0.5;
    vec2 q = abs(p - vec2(u.layoutBox.z) - halved);
    float tr = length(vec2(max(0.0, q.x - max(0.0, halved.x - halved.y)), q.y)) - halved.y;
    vec2 d = water_sdf(p);
    float s = max(u.caps.w, 1.0) / 21.0;
    float ts = max(u.layoutBox.y, 1.0) / 54.0;
    float age = clamp(1.0 + u.drops.w - u.impact.z, 0.0, 1.0);
    float seconds = age * 1.1;
    float fade = 1.0 - smoothstep(0.72, 1.0, age);
    float amp = u.impact.w * fade;
    float waves = (0.8 * ripple(p, u.impact.x, seconds, s) + 0.8 * ripple(p, u.impact.y, seconds - 0.3, s)) * amp;
    waves *= smoothstep(0.0, 7.0 * s, -tr) * (1.0 - 0.6 * (1.0 - smoothstep(-1.0, 1.0, d.x)));
    float height = 2.4 * ts * dome(tr, u.layoutBox.y * 0.36) + 7.5 * s * dome(d.x, 11.0 * s) + waves;
    vec3 n = normalize(vec3(-dFdx(height) * scale, -dFdy(height) * scale, 1.0));
    vec2 grad_tr = vec2(dFdx(tr), dFdy(tr));
    float aa = 0.85 / scale;
    float pm = 1.0 - smoothstep(-aa, aa, tr);
    float dm = (1.0 - smoothstep(-aa, aa, d.x)) * (1.0 - smoothstep(-2.0, 1.0, tr));
    vec4 original = zr_backdrop_at(p);

    float under = tr + max(0.0, u.layoutBox.z + halved.y - p.y) * 1.9;
    float glow = (0.22 + 0.06 * dark) * (1.0 - smoothstep(0.2, 11.0, under)) * (1.0 - pm);
    if (pm + glow <= 0.0) {
        return original;
    }

    vec3 deep = mix(u.hue.rgb * 0.45, u.hue.rgb, dark);
    vec3 scene = mix(original.rgb, deep * original.a, glow);

    vec3 behind = zr_backdrop_blur_at(p - n.xy * 9.0 * s).rgb;
    float rim = 1.0 - smoothstep(0.0, max(u.layoutBox.y * 0.36, 1e-4), -tr);
    vec3 ground = mix(mix(behind, vec3(1.0), 0.16), u.base.rgb, mix(0.42, 0.14, rim));
    ground = mix(ground, mix(behind, u.base.rgb, mix(0.5, 0.24, rim)), dark);

    float shade = (1.0 - smoothstep(-9.0 * s, 9.0 * s, water_sdf(p - vec2(0.0, 5.0 * s)).x)) * (1.0 - dm) * pm;
    ground = mix(ground, deep, shade * (0.13 + 0.09 * dark));

    float body = 0.5 + 0.5 * clamp(-n.y * 3.0, -1.0, 1.0);
    vec3 tone = mix(vec3(1.0), u.hue.rgb, mix(0.42, 0.48, dark));
    float da = dm * (0.32 + 0.14 * body) * (1.0 - 0.4 * dark);
    ground = mix(ground, mix(tone, vec3(1.0), body * 0.6), da);
    float th = dome(d.x, 11.0 * s);
    float phase = u.drops.w * 2.6 + u.caps.x * 0.012;
    float cs = caustics((p + n.xy * th * 18.0 * s) * (0.085 / max(s, 1e-4)), phase);
    ground = mix(ground, vec3(1.0), clamp(smoothstep(0.66, 1.0, cs) * 0.16 * th * dm, 0.0, 1.0));
    vec3 color = reading_ground(ground);

    float spec = specular_lobe(n, vec3(-0.45, -0.8, 0.85), 70.0);
    float spec2 = specular_lobe(n, vec3(0.6, 0.75, 0.7), 22.0) * 0.3;
    float fres = clamp((1.0 - n.z) * 4.0, 0.0, 1.0);
    vec3 spectral = 0.5 + 0.5 * cos(6.28318 * (vec3(0.0, 0.33, 0.67) + fres * 0.85 + p.x * 0.0028 / max(s, 1e-4) + phase * 0.05));
    vec3 edge = mix(spectral, mix(u.hue.rgb, vec3(1.0), 0.25), 0.45);
    vec2 outward = normalize(grad_tr + vec2(1e-5));
    float lit = clamp(0.5 - 0.7 * dot(outward, normalize(vec2(0.55, 0.84))), 0.0, 1.0);
    float rail = pm * (1.0 - smoothstep(0.0, 1.6, -tr)) * (1.0 - dm);
    color = mix(color, mix(mix(u.hue.rgb, deep, 0.35), vec3(1.0), lit), rail * mix(0.62, 0.5, dark));
    float glass = clamp(pm * (1.0 - dm) * (fres * 0.5 + spec * 0.9 + spec2), 0.0, 1.0);
    color = mix(color, mix(vec3(1.0), edge, 0.5 * fres), glass);

    float band = dm * (1.0 - smoothstep(0.0, 7.0 * s, -d.x));
    color = mix(color, mix(u.hue.rgb * 0.7, mix(u.hue.rgb, vec3(1.0), 0.1), dark), band * 0.26);
    float crescent = dm * smoothstep(0.12, 0.55, dot(n.xy, normalize(vec2(0.55, 0.85)))) * smoothstep(0.0, 3.0 * s, -d.x);
    color = mix(color, vec3(1.0), clamp(crescent * 0.7, 0.0, 1.0));
    color = mix(color, vec3(1.0), clamp(dm * (spec * 1.2 + spec2 * 0.5), 0.0, 1.0));
    color = mix(color, mix(vec3(1.0), edge, 0.55), dm * smoothstep(-2.0 * s, 0.0, d.x) * 0.45);
    float wet = clamp(abs(waves) * 0.22, 0.0, 0.35) * pm * (1.0 - dm);
    color = mix(color, mix(edge, vec3(1.0), 0.4), wet);
    return vec4(mix(scene, color, pm), mix(original.a, 1.0, pm));
}
