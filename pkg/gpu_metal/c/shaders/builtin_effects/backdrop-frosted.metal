#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

// Frosted backdrop with gaussian blur + Rec.709 saturation adjustment + optional tint + rounded corners.
// Buffer 0: EffectBuiltins (48 B). Buffer 1: BackdropFrosted (32 B, 8 u32 words).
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

struct BackdropFrosted
{
    float4 params; // saturate (1.0 = identity), use_blur (>= 0.5 samples zr_backdropBlur), corner_radius (DIP), unused
    float4 tint;   // straight RGBA tint composited over blurred/saturated backdrop
};

struct effect_backdrop_frosted_out
{
    float4 zr_color [[color(0)]];
};

struct effect_backdrop_frosted_in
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
float4 zr_backdrop_blur_at(float2 p, texture2d<float> zr_backdropBlur, sampler zr_backdropBlurSmplr, constant EffectBuiltins& b)
{
    float2 uv = (p - b.zr_layer.xy) / max(b.zr_layer.zw, float2(1.0));
    return zr_backdropBlur.sample(zr_backdropBlurSmplr, uv);
}

static inline __attribute__((always_inline))
float rrect_sdf(float2 p, float2 size, float radius)
{
    float r = clamp(radius, 0.0, min(size.x, size.y) * 0.5);
    float2 h = size * 0.5;
    float2 q = fabs(p - h) - (h - float2(r));
    return length(max(q, float2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

fragment effect_backdrop_frosted_out effect_backdrop_frosted(
    effect_backdrop_frosted_in in [[stage_in]],
    constant EffectBuiltins& b [[buffer(0)]],
    constant BackdropFrosted& u [[buffer(1)]],
    texture2d<float> zr_backdrop [[texture(0)]],
    texture2d<float> zr_backdropBlur [[texture(2)]],
    sampler zr_backdropSmplr [[sampler(0)]],
    sampler zr_backdropBlurSmplr [[sampler(2)]])
{
    effect_backdrop_frosted_out out = {};
    float2 p = in.zr_local;
    float scale = max(b.zr_scale, 1e-4);
    float4 orig = zr_backdrop_at(p, zr_backdrop, zr_backdropSmplr, b);
    float4 src = u.params.y >= 0.5 ? zr_backdrop_blur_at(p, zr_backdropBlur, zr_backdropBlurSmplr, b) : orig;

    float3 rgb = src.w > 1e-4 ? (src.xyz / src.w) : float3(0.0);
    float y = dot(rgb, float3(0.2126, 0.7152, 0.0722));
    rgb = clamp(mix(float3(y), rgb, max(u.params.x, 0.0)), 0.0, 1.0);
    float4 adjusted = float4(rgb * src.w, src.w);

    float ta = clamp(u.tint.w, 0.0, 1.0);
    float4 fx = float4(u.tint.xyz * ta, ta) + adjusted * (1.0 - ta);

    if (u.params.z > 0.0)
    {
        float aa = 0.5 / scale;
        float mask = 1.0 - smoothstep(-aa, aa, rrect_sdf(p, max(b.zr_size, float2(1.0)), u.params.z));
        out.zr_color = mix(orig, fx, mask);
    }
    else
    {
        out.zr_color = fx;
    }
    return out;
}
