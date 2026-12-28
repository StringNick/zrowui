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

struct effect_blend_soft_light_out
{
    float4 zr_color [[color(0)]];
};

struct effect_blend_soft_light_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_content_at(thread const float2& p, constant EffectBuiltins& _39, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    return zr_content.sample(zr_contentSmplr, ((p - _39.zr_layer.xy) / _39.zr_layer.zw));
}

static inline __attribute__((always_inline))
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _39)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_39.zr_origin + ((p - _39.zr_layer.xy) * _39.zr_scale)) / _39.zr_target));
}

static inline __attribute__((always_inline))
float blend_d(thread const float& cb)
{
    float _83;
    if (cb <= 0.25)
    {
        _83 = ((((16.0 * cb) - 12.0) * cb) + 4.0) * cb;
    }
    else
    {
        _83 = sqrt(cb);
    }
    return _83;
}

static inline __attribute__((always_inline))
float3 blend_soft(thread const float3& cb, thread const float3& cs)
{
    float3 lo = cb - (((float3(1.0) - (cs * 2.0)) * cb) * (float3(1.0) - cb));
    float param = cb.x;
    float param_1 = cb.y;
    float param_2 = cb.z;
    float3 hi = cb + (((cs * 2.0) - float3(1.0)) * (float3(blend_d(param), blend_d(param_1), blend_d(param_2)) - cb));
    float _149;
    if (cs.x <= 0.5)
    {
        _149 = lo.x;
    }
    else
    {
        _149 = hi.x;
    }
    float _161;
    if (cs.y <= 0.5)
    {
        _161 = lo.y;
    }
    else
    {
        _161 = hi.y;
    }
    float _173;
    if (cs.z <= 0.5)
    {
        _173 = lo.z;
    }
    else
    {
        _173 = hi.z;
    }
    return float3(_149, _161, _173);
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _39, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    float2 param = p;
    float4 s = zr_content_at(param, _39, zr_content, zr_contentSmplr);
    float2 param_1 = p;
    float4 b = zr_backdrop_at(param_1, zr_backdrop, zr_backdropSmplr, _39);
    float as = s.w;
    float ab = b.w;
    float3 _205;
    if (as > 0.0)
    {
        _205 = s.xyz / float3(as);
    }
    else
    {
        _205 = float3(0.0);
    }
    float3 cs = _205;
    float3 _219;
    if (ab > 0.0)
    {
        _219 = b.xyz / float3(ab);
    }
    else
    {
        _219 = float3(0.0);
    }
    float3 cb = _219;
    float3 param_2 = cb;
    float3 param_3 = cs;
    float3 mixed = blend_soft(param_2, param_3);
    return float4(((cs * (1.0 - ab)) + (mixed * ab)) * as, as);
}

fragment effect_blend_soft_light_out effect_blend_soft_light(effect_blend_soft_light_in in [[stage_in]], constant EffectBuiltins& _39 [[buffer(0)]], texture2d<float> zr_backdrop [[texture(0)]], texture2d<float> zr_content [[texture(1)]], sampler zr_backdropSmplr [[sampler(0)]], sampler zr_contentSmplr [[sampler(1)]])
{
    effect_blend_soft_light_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _39, zr_content, zr_contentSmplr);
    return out;
}

