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

struct effect_blend_color_dodge_out
{
    float4 zr_color [[color(0)]];
};

struct effect_blend_color_dodge_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_content_at(thread const float2& p, constant EffectBuiltins& _27, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    return zr_content.sample(zr_contentSmplr, ((p - _27.zr_layer.xy) / _27.zr_layer.zw));
}

static inline __attribute__((always_inline))
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _27)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_27.zr_origin + ((p - _27.zr_layer.xy) * _27.zr_scale)) / _27.zr_target));
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _27, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    float2 param = p;
    float4 s = zr_content_at(param, _27, zr_content, zr_contentSmplr);
    float2 param_1 = p;
    float4 b = zr_backdrop_at(param_1, zr_backdrop, zr_backdropSmplr, _27);
    float as = s.w;
    float ab = b.w;
    float3 _92;
    if (as > 0.0)
    {
        _92 = s.xyz / float3(as);
    }
    else
    {
        _92 = float3(0.0);
    }
    float3 cs = _92;
    float3 _106;
    if (ab > 0.0)
    {
        _106 = b.xyz / float3(ab);
    }
    else
    {
        _106 = float3(0.0);
    }
    float3 cb = _106;
    float _121;
    if (cb.x == 0.0)
    {
        _121 = 0.0;
    }
    else
    {
        float _129;
        if (cs.x >= 1.0)
        {
            _129 = 1.0;
        }
        else
        {
            _129 = fast::min(1.0, cb.x / (1.0 - cs.x));
        }
        _121 = _129;
    }
    float _146;
    if (cb.y == 0.0)
    {
        _146 = 0.0;
    }
    else
    {
        float _153;
        if (cs.y >= 1.0)
        {
            _153 = 1.0;
        }
        else
        {
            _153 = fast::min(1.0, cb.y / (1.0 - cs.y));
        }
        _146 = _153;
    }
    float _170;
    if (cb.z == 0.0)
    {
        _170 = 0.0;
    }
    else
    {
        float _177;
        if (cs.z >= 1.0)
        {
            _177 = 1.0;
        }
        else
        {
            _177 = fast::min(1.0, cb.z / (1.0 - cs.z));
        }
        _170 = _177;
    }
    float3 mixed = float3(_121, _146, _170);
    return float4(((cs * (1.0 - ab)) + (mixed * ab)) * as, as);
}

fragment effect_blend_color_dodge_out effect_blend_color_dodge(effect_blend_color_dodge_in in [[stage_in]], constant EffectBuiltins& _27 [[buffer(0)]], texture2d<float> zr_backdrop [[texture(0)]], texture2d<float> zr_content [[texture(1)]], sampler zr_backdropSmplr [[sampler(0)]], sampler zr_contentSmplr [[sampler(1)]])
{
    effect_blend_color_dodge_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _27, zr_content, zr_contentSmplr);
    return out;
}

