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

struct effect_blend_hard_light_out
{
    float4 zr_color [[color(0)]];
};

struct effect_blend_hard_light_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_content_at(thread const float2& p, constant EffectBuiltins& _34, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    return zr_content.sample(zr_contentSmplr, ((p - _34.zr_layer.xy) / _34.zr_layer.zw));
}

static inline __attribute__((always_inline))
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _34)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_34.zr_origin + ((p - _34.zr_layer.xy) * _34.zr_scale)) / _34.zr_target));
}

static inline __attribute__((always_inline))
float3 blend_hard(thread const float3& cb, thread const float3& cs)
{
    float3 m = (cb * 2.0) * cs;
    float3 s = (cb + ((cs * 2.0) - float3(1.0))) - (cb * ((cs * 2.0) - float3(1.0)));
    float _103;
    if (cs.x <= 0.5)
    {
        _103 = m.x;
    }
    else
    {
        _103 = s.x;
    }
    float _116;
    if (cs.y <= 0.5)
    {
        _116 = m.y;
    }
    else
    {
        _116 = s.y;
    }
    float _129;
    if (cs.z <= 0.5)
    {
        _129 = m.z;
    }
    else
    {
        _129 = s.z;
    }
    return float3(_103, _116, _129);
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _34, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    float2 param = p;
    float4 s = zr_content_at(param, _34, zr_content, zr_contentSmplr);
    float2 param_1 = p;
    float4 b = zr_backdrop_at(param_1, zr_backdrop, zr_backdropSmplr, _34);
    float as = s.w;
    float ab = b.w;
    float3 _161;
    if (as > 0.0)
    {
        _161 = s.xyz / float3(as);
    }
    else
    {
        _161 = float3(0.0);
    }
    float3 cs = _161;
    float3 _175;
    if (ab > 0.0)
    {
        _175 = b.xyz / float3(ab);
    }
    else
    {
        _175 = float3(0.0);
    }
    float3 cb = _175;
    float3 param_2 = cb;
    float3 param_3 = cs;
    float3 mixed = blend_hard(param_2, param_3);
    return float4(((cs * (1.0 - ab)) + (mixed * ab)) * as, as);
}

fragment effect_blend_hard_light_out effect_blend_hard_light(effect_blend_hard_light_in in [[stage_in]], constant EffectBuiltins& _34 [[buffer(0)]], texture2d<float> zr_backdrop [[texture(0)]], texture2d<float> zr_content [[texture(1)]], sampler zr_backdropSmplr [[sampler(0)]], sampler zr_contentSmplr [[sampler(1)]])
{
    effect_blend_hard_light_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _34, zr_content, zr_contentSmplr);
    return out;
}

