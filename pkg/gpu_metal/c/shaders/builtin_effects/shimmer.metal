#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

// Looping raised-cosine shimmer sweep gradient / glow (port of zrow2 shimmer-model.ts).
// Buffer 0: EffectBuiltins (48 B). Buffer 1: ShimmerParams (64 B, 16 u32 words).
// Texture/Sampler 0: zr_backdrop.

struct EffectBuiltins
{
    float2 zr_size;
    float zr_scale;
    float zr_time;
    float2 zr_origin;
    float2 zr_target;
    float4 zr_layer;
};

struct ShimmerParams
{
    float4 base;   // straight RGBA base fill (used when style.w <= 0.5)
    float4 peak;   // straight RGBA peak glint color
    float4 timing; // cycle_s, cross_frac, band_frac, angle_rad
    float4 style;  // time_override (< 0 uses zr_time), intensity, corner_radius, overlay (> 0.5 overlays backdrop)
};

struct effect_shimmer_out
{
    float4 zr_color [[color(0)]];
};

struct effect_shimmer_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_backdrop_at(float2 p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& b)
{
    float2 uv = (b.zr_origin + ((p - b.zr_layer.xy) * b.zr_scale)) / max(b.zr_target, float2(1.0));
    return zr_backdrop.sample(zr_backdropSmplr, uv);
}

static inline __attribute__((always_inline))
float rrect_sdf(float2 p, float2 size, float radius)
{
    float r = clamp(radius, 0.0, min(size.x, size.y) * 0.5);
    float2 h = size * 0.5;
    float2 q = fabs(p - h) - (h - float2(r));
    return length(max(q, float2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

fragment effect_shimmer_out effect_shimmer(
    effect_shimmer_in in [[stage_in]],
    constant EffectBuiltins& b [[buffer(0)]],
    constant ShimmerParams& u [[buffer(1)]],
    texture2d<float> zr_backdrop [[texture(0)]],
    sampler zr_backdropSmplr [[sampler(0)]])
{
    effect_shimmer_out out = {};
    float2 p = in.zr_local;
    float scale = max(b.zr_scale, 1e-4);
    float4 bg = zr_backdrop_at(p, zr_backdrop, zr_backdropSmplr, b);

    float t = u.style.x >= 0.0 ? u.style.x : b.zr_time;
    float cycle = max(u.timing.x, 0.01);
    float cross_frac = clamp(u.timing.y, 0.01, 1.0);
    float band_frac = clamp(u.timing.z, 0.02, 2.0);
    float angle = u.timing.w;

    float2 dir = float2(cos(angle), sin(angle));
    float2 sz = max(b.zr_size, float2(1.0));
    float span = fabs(sz.x * dir.x) + fabs(sz.y * dir.y);
    float bw = max(span * band_frac, 1.0);
    float u_pos = dot(p - sz * 0.5, dir) + span * 0.5;

    float cyc = fmod(max(t, 0.0), cycle) / cycle;
    float band = 0.0;
    if (cyc < cross_frac)
    {
        float local_t = cyc / cross_frac;
        float sweep = mix(-bw * 0.5, span + bw * 0.5, local_t);
        float d = (u_pos - sweep) / (bw * 0.5);
        if (fabs(d) < 1.0)
        {
            band = 0.5 + 0.5 * cos(3.14159265 * d);
        }
    }
    float k = clamp(band * max(u.style.y, 0.0), 0.0, 1.0);
    float aa = 0.5 / scale;
    float mask = 1.0 - smoothstep(-aa, aa, rrect_sdf(p, sz, u.style.z));

    float4 fx;
    if (u.style.w > 0.5)
    {
        float pa = clamp(u.peak.w * k, 0.0, 1.0);
        fx = float4(u.peak.xyz * pa, pa) + bg * (1.0 - pa);
    }
    else
    {
        float4 s = mix(u.base, u.peak, k);
        float sa = clamp(s.w, 0.0, 1.0);
        fx = float4(s.xyz * sa, sa) + bg * (1.0 - sa);
    }
    out.zr_color = mix(bg, fx, mask);
    return out;
}
