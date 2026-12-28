#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

struct EffectBuiltins
{
    float2 zr_size;
    float zr_scale;
    float zr_time;
    float2 zr_origin;
    float2 zr_target;
    float4 zr_layer;
};

struct DropShadow
{
    float4 offset;
    float4 color;
};

struct effect_drop_shadow_out
{
    float4 zr_color [[color(0)]];
};

struct effect_drop_shadow_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_content_at(thread const float2& p, texture2d<float> zr_content, sampler zr_contentSmplr, constant EffectBuiltins& _28)
{
    return zr_content.sample(zr_contentSmplr, ((p - _28.zr_layer.xy) / _28.zr_layer.zw));
}

static inline __attribute__((always_inline))
float4 zr_content_blur_at(thread const float2& p, constant EffectBuiltins& _28, texture2d<float> zr_contentBlur, sampler zr_contentBlurSmplr)
{
    return zr_contentBlur.sample(zr_contentBlurSmplr, ((p - _28.zr_layer.xy) / _28.zr_layer.zw));
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_content, sampler zr_contentSmplr, constant EffectBuiltins& _28, texture2d<float> zr_contentBlur, sampler zr_contentBlurSmplr, constant DropShadow& _66)
{
    float2 param = p;
    float4 c = zr_content_at(param, zr_content, zr_contentSmplr, _28);
    float2 param_1 = p - _66.offset.xy;
    float4 s = zr_content_blur_at(param_1, _28, zr_contentBlur, zr_contentBlurSmplr);
    float4 shadow = float4(_66.color.xyz * _66.color.w, _66.color.w) * s.w;
    return c + (shadow * (1.0 - c.w));
}

fragment effect_drop_shadow_out effect_drop_shadow(effect_drop_shadow_in in [[stage_in]], constant EffectBuiltins& _28 [[buffer(0)]], constant DropShadow& _66 [[buffer(1)]], texture2d<float> zr_content [[texture(1)]], texture2d<float> zr_contentBlur [[texture(3)]], sampler zr_contentSmplr [[sampler(1)]], sampler zr_contentBlurSmplr [[sampler(3)]])
{
    effect_drop_shadow_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_content, zr_contentSmplr, _28, zr_contentBlur, zr_contentBlurSmplr, _66);
    return out;
}

