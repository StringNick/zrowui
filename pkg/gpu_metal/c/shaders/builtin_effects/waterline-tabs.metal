#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

// Faithful Metal port of zrow2 waterline-tabs.effect.glsl (interface version 2).
// Buffer 0: EffectBuiltins (48 B). Buffer 1: WaterlineTabs (112 B, 28 u32 words).
// Texture/Sampler 0: zr_backdrop. Texture/Sampler 2: zr_backdropBlur.

struct EffectBuiltins
{
    float2 zr_size;
    float zr_scale;
    float zr_time;
    float2 zr_origin;
    float2 zr_target;
    float4 zr_layer;
};

struct WaterlineTabs
{
    float4 caps;      // head x, tail x, capsule half length, radius
    float4 drops;     // three trailing centers, displayed impact epoch
    float4 layoutBox; // track width, height, paint bleed, selected center y
    float4 impact;    // press x, target x, target impact epoch, strength
    float4 base;      // stage-tinted track body (RGB; alpha unused)
    float4 tint;      // opaque lens body (alpha > 0.5 indicates dark theme)
    float4 hue;       // accent RGB
};

struct effect_waterline_tabs_out
{
    float4 zr_color [[color(0)]];
};

struct effect_waterline_tabs_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float zr_smin(float a, float b, float k)
{
    float kk = max(k, 1e-5);
    float h = clamp(0.5 + 0.5 * (b - a) / kk, 0.0, 1.0);
    return mix(b, a, h) - kk * h * (1.0 - h);
}

static inline __attribute__((always_inline))
float4 zr_backdrop_at(float2 p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& b)
{
    float2 uv = (b.zr_origin + ((p - b.zr_layer.xy) * b.zr_scale)) / max(b.zr_target, float2(1.0));
    return zr_backdrop.sample(zr_backdropSmplr, uv);
}

static inline __attribute__((always_inline))
float4 zr_backdrop_blur_at(float2 p, texture2d<float> zr_backdropBlur, sampler zr_backdropBlurSmplr, constant EffectBuiltins& b)
{
    float2 uv = (p - b.zr_layer.xy) / max(b.zr_layer.zw, float2(1.0));
    return zr_backdropBlur.sample(zr_backdropBlurSmplr, uv);
}

static inline __attribute__((always_inline))
float3 reading_ground(float3 c, constant WaterlineTabs& u)
{
    float y = dot(c, float3(0.2126, 0.7152, 0.0722));
    if (u.tint.w > 0.5)
    {
        return c * min(1.0, 0.35 / max(0.001, y));
    }
    return mix(c, float3(1.0), max(0.0, 0.70 - y) / max(0.001, 1.0 - y));
}

static inline __attribute__((always_inline))
float cap_sdf(float2 p, float x, float q, float r, float sy, constant WaterlineTabs& u)
{
    float2 d = float2(max(0.0, fabs(p.x - x) - q), (p.y - u.layoutBox.w) / max(sy, 1e-4));
    return (length(d) - r) * min(1.0, sy);
}

static inline __attribute__((always_inline))
float bead_sdf(float2 p, float x, float factor, float lift, float r, constant WaterlineTabs& u)
{
    float amount = smoothstep(0.22 * r, 1.55 * r, min(fabs(x - u.caps.x), fabs(x - u.caps.y)));
    float2 center = float2(x, u.layoutBox.w + lift * amount * r);
    return length(p - center) - r * factor * amount + (1.0 - amount) * 2.0 * r;
}

static inline __attribute__((always_inline))
float2 water_sdf(float2 p, constant WaterlineTabs& u)
{
    float r = u.caps.w;
    float d = fabs(u.caps.x - u.caps.y);
    float thin = clamp(d / max(2.0 * (u.caps.z + r), 1.0), 0.0, 1.0);
    float sy = 1.0 - 0.2 * thin;
    float head = cap_sdf(p, u.caps.x, u.caps.z * (1.0 - 0.25 * thin), r * (1.0 - 0.12 * thin), sy, u);
    float tail = cap_sdf(p, u.caps.y, u.caps.z * (1.0 - 0.8 * thin), r * (0.62 - 0.12 * thin), sy, u);
    float main_d = zr_smin(head, tail, r * mix(0.08, 0.62, smoothstep(0.0, 0.2, thin)));
    float k = r * 0.62;
    float d0 = zr_smin(main_d, bead_sdf(p, u.drops.x, 0.40, 0.26, r, u), k);
    float d1 = zr_smin(d0, bead_sdf(p, u.drops.y, 0.32, -0.28, r, u), k);
    float d2 = zr_smin(d1, bead_sdf(p, u.drops.z, 0.26, 0.22, r, u), k);
    return mix(float2(1000.0), float2(d2, main_d), step(1.0, r));
}

static inline __attribute__((always_inline))
float dome(float d, float w)
{
    float t = clamp(-d / max(w, 1e-4), 0.0, 1.0);
    return sqrt(max(0.0, 1.0 - (1.0 - t) * (1.0 - t)));
}

static inline __attribute__((always_inline))
float ripple(float2 p, float x, float t, float s, constant WaterlineTabs& u)
{
    float front = length(p - float2(x, u.layoutBox.w)) - 240.0 * s * max(t, 0.0);
    return step(0.0, t) * exp(-1.7 * t) * sin(front * 0.3 / max(s, 1e-4)) * exp(-front * front / max(700.0 * s * s, 1e-4));
}

static inline __attribute__((always_inline))
float2 fold(float2 q, float t)
{
    return q + float2(sin(q.y * 1.1 + t), cos(q.x * 1.3 - t * 0.7)) * 0.6;
}

static inline __attribute__((always_inline))
float caustic_cell(float2 q)
{
    return 1.0 / (1.0 + 16.0 * fabs(sin(q.x) * sin(q.y)));
}

static inline __attribute__((always_inline))
float caustics(float2 p, float t)
{
    float2 q1 = fold(p, t);
    float2 q2 = fold(q1, t);
    float2 q3 = fold(q2, t);
    return (caustic_cell(q1) + caustic_cell(q2) + caustic_cell(q3)) / 3.0;
}

static inline __attribute__((always_inline))
float specular_lobe(float3 n, float3 l, float power)
{
    float nd = max(dot(reflect(-normalize(l), n), float3(0.0, 0.0, 1.0)), 0.0);
    return nd > 0.0 ? pow(nd, power) : 0.0;
}

fragment effect_waterline_tabs_out effect_waterline_tabs(
    effect_waterline_tabs_in in [[stage_in]],
    constant EffectBuiltins& b [[buffer(0)]],
    constant WaterlineTabs& u [[buffer(1)]],
    texture2d<float> zr_backdrop [[texture(0)]],
    texture2d<float> zr_backdropBlur [[texture(2)]],
    sampler zr_backdropSmplr [[sampler(0)]],
    sampler zr_backdropBlurSmplr [[sampler(2)]])
{
    effect_waterline_tabs_out out = {};
    float2 p = in.zr_local;
    float scale = max(b.zr_scale, 1e-4);
    float dark = step(0.5, u.tint.w);
    float2 halved = u.layoutBox.xy * 0.5;
    float2 q = fabs(p - float2(u.layoutBox.z) - halved);
    float tr = length(float2(max(0.0, q.x - max(0.0, halved.x - halved.y)), q.y)) - halved.y;
    float2 d = water_sdf(p, u);
    float s = max(u.caps.w, 1.0) / 21.0;
    float ts = max(u.layoutBox.y, 1.0) / 54.0;
    float age = clamp(1.0 + u.drops.w - u.impact.z, 0.0, 1.0);
    float seconds = age * 1.1;
    float fade = 1.0 - smoothstep(0.72, 1.0, age);
    float amp = u.impact.w * fade;
    float waves = (0.8 * ripple(p, u.impact.x, seconds, s, u) + 0.8 * ripple(p, u.impact.y, seconds - 0.3, s, u)) * amp;
    waves *= smoothstep(0.0, 7.0 * s, -tr) * (1.0 - 0.6 * (1.0 - smoothstep(-1.0, 1.0, d.x)));
    float height = 2.4 * ts * dome(tr, u.layoutBox.y * 0.36) + 7.5 * s * dome(d.x, 11.0 * s) + waves;
    float3 n = normalize(float3(-dfdx(height) * scale, -dfdy(height) * scale, 1.0));
    float2 grad_tr = float2(dfdx(tr), dfdy(tr));
    float aa = 0.85 / scale;
    float pm = 1.0 - smoothstep(-aa, aa, tr);
    float dm = (1.0 - smoothstep(-aa, aa, d.x)) * (1.0 - smoothstep(-2.0, 1.0, tr));
    float4 original = zr_backdrop_at(p, zr_backdrop, zr_backdropSmplr, b);

    float under = tr + max(0.0, u.layoutBox.z + halved.y - p.y) * 1.9;
    float glow = (0.22 + 0.06 * dark) * (1.0 - smoothstep(0.2, 11.0, under)) * (1.0 - pm);
    if (pm + glow <= 0.0)
    {
        out.zr_color = original;
        return out;
    }

    float3 deep = mix(u.hue.xyz * 0.45, u.hue.xyz, dark);
    float3 scene = mix(original.xyz, deep * original.w, glow);

    float3 behind = zr_backdrop_blur_at(p - n.xy * 9.0 * s, zr_backdropBlur, zr_backdropBlurSmplr, b).xyz;
    float rim = 1.0 - smoothstep(0.0, max(u.layoutBox.y * 0.36, 1e-4), -tr);
    float3 ground = mix(mix(behind, float3(1.0), 0.16), u.base.xyz, mix(0.42, 0.14, rim));
    ground = mix(ground, mix(behind, u.base.xyz, mix(0.5, 0.24, rim)), dark);

    float shade = (1.0 - smoothstep(-9.0 * s, 9.0 * s, water_sdf(p - float2(0.0, 5.0 * s), u).x)) * (1.0 - dm) * pm;
    ground = mix(ground, deep, shade * (0.13 + 0.09 * dark));

    float body = 0.5 + 0.5 * clamp(-n.y * 3.0, -1.0, 1.0);
    float3 tone = mix(float3(1.0), u.hue.xyz, mix(0.42, 0.48, dark));
    float da = dm * (0.32 + 0.14 * body) * (1.0 - 0.4 * dark);
    ground = mix(ground, mix(tone, float3(1.0), body * 0.6), da);
    float th = dome(d.x, 11.0 * s);
    float phase = u.drops.w * 2.6 + u.caps.x * 0.012;
    float cs = caustics((p + n.xy * th * 18.0 * s) * (0.085 / max(s, 1e-4)), phase);
    ground = mix(ground, float3(1.0), clamp(smoothstep(0.66, 1.0, cs) * 0.16 * th * dm, 0.0, 1.0));
    float3 color = reading_ground(ground, u);

    float spec = specular_lobe(n, float3(-0.45, -0.8, 0.85), 70.0);
    float spec2 = specular_lobe(n, float3(0.6, 0.75, 0.7), 22.0) * 0.3;
    float fres = clamp((1.0 - n.z) * 4.0, 0.0, 1.0);
    float3 spectral = 0.5 + 0.5 * cos(6.28318 * (float3(0.0, 0.33, 0.67) + fres * 0.85 + p.x * 0.0028 / max(s, 1e-4) + phase * 0.05));
    float3 edge = mix(spectral, mix(u.hue.xyz, float3(1.0), 0.25), 0.45);
    float2 outward = normalize(grad_tr + float2(1e-5));
    float lit = clamp(0.5 - 0.7 * dot(outward, normalize(float2(0.55, 0.84))), 0.0, 1.0);
    float rail = pm * (1.0 - smoothstep(0.0, 1.6, -tr)) * (1.0 - dm);
    color = mix(color, mix(mix(u.hue.xyz, deep, 0.35), float3(1.0), lit), rail * mix(0.62, 0.5, dark));
    float glass = clamp(pm * (1.0 - dm) * (fres * 0.5 + spec * 0.9 + spec2), 0.0, 1.0);
    color = mix(color, mix(float3(1.0), edge, 0.5 * fres), glass);

    float band = dm * (1.0 - smoothstep(0.0, 7.0 * s, -d.x));
    color = mix(color, mix(u.hue.xyz * 0.7, mix(u.hue.xyz, float3(1.0), 0.1), dark), band * 0.26);
    float crescent = dm * smoothstep(0.12, 0.55, dot(n.xy, normalize(float2(0.55, 0.85)))) * smoothstep(0.0, 3.0 * s, -d.x);
    color = mix(color, float3(1.0), clamp(crescent * 0.7, 0.0, 1.0));
    color = mix(color, float3(1.0), clamp(dm * (spec * 1.2 + spec2 * 0.5), 0.0, 1.0));
    color = mix(color, mix(float3(1.0), edge, 0.55), dm * smoothstep(-2.0 * s, 0.0, d.x) * 0.45);
    float wet = clamp(fabs(waves) * 0.22, 0.0, 0.35) * pm * (1.0 - dm);
    color = mix(color, mix(edge, float3(1.0), 0.4), wet);
    out.zr_color = float4(mix(scene, color, pm), mix(original.w, 1.0, pm));
    return out;
}
