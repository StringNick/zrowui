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

struct effect_blend_saturation_out
{
    float4 zr_color [[color(0)]];
};

struct effect_blend_saturation_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_content_at(thread const float2& p, constant EffectBuiltins& _50, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    return zr_content.sample(zr_contentSmplr, ((p - _50.zr_layer.xy) / _50.zr_layer.zw));
}

static inline __attribute__((always_inline))
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _50)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_50.zr_origin + ((p - _50.zr_layer.xy) * _50.zr_scale)) / _50.zr_target));
}

static inline __attribute__((always_inline))
float sat(thread const float3& c)
{
    return fast::max(c.x, fast::max(c.y, c.z)) - fast::min(c.x, fast::min(c.y, c.z));
}

static inline __attribute__((always_inline))
float3 set_sat(thread const float3& c, thread const float& s)
{
    float mx = fast::max(c.x, fast::max(c.y, c.z));
    float mn = fast::min(c.x, fast::min(c.y, c.z));
    float3 _219;
    if (mx > mn)
    {
        _219 = ((c - float3(mn)) * s) / float3(mx - mn);
    }
    else
    {
        _219 = float3(0.0);
    }
    return _219;
}

static inline __attribute__((always_inline))
float lum(thread const float3& c)
{
    return dot(c, float3(0.300000011920928955078125, 0.589999973773956298828125, 0.10999999940395355224609375));
}

static inline __attribute__((always_inline))
float3 clip_color(thread float3& c)
{
    float3 param = c;
    float l = lum(param);
    float n = fast::min(c.x, fast::min(c.y, c.z));
    float x = fast::max(c.x, fast::max(c.y, c.z));
    if (n < 0.0)
    {
        c = float3(l) + (((c - float3(l)) * l) / float3(l - n));
    }
    if (x > 1.0)
    {
        c = float3(l) + (((c - float3(l)) * (1.0 - l)) / float3(x - l));
    }
    return c;
}

static inline __attribute__((always_inline))
float3 set_lum(thread const float3& c, thread const float& l)
{
    float3 param = c;
    float3 param_1 = c + float3(l - lum(param));
    float3 _195 = clip_color(param_1);
    return _195;
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _50, texture2d<float> zr_content, sampler zr_contentSmplr)
{
    float2 param = p;
    float4 s = zr_content_at(param, _50, zr_content, zr_contentSmplr);
    float2 param_1 = p;
    float4 b = zr_backdrop_at(param_1, zr_backdrop, zr_backdropSmplr, _50);
    float as = s.w;
    float ab = b.w;
    float3 _257;
    if (as > 0.0)
    {
        _257 = s.xyz / float3(as);
    }
    else
    {
        _257 = float3(0.0);
    }
    float3 cs = _257;
    float3 _270;
    if (ab > 0.0)
    {
        _270 = b.xyz / float3(ab);
    }
    else
    {
        _270 = float3(0.0);
    }
    float3 cb = _270;
    float3 param_2 = cs;
    float3 param_3 = cb;
    float param_4 = sat(param_2);
    float3 param_5 = cb;
    float3 param_6 = set_sat(param_3, param_4);
    float param_7 = lum(param_5);
    float3 mixed = set_lum(param_6, param_7);
    return float4(((cs * (1.0 - ab)) + (mixed * ab)) * as, as);
}

fragment effect_blend_saturation_out effect_blend_saturation(effect_blend_saturation_in in [[stage_in]], constant EffectBuiltins& _50 [[buffer(0)]], texture2d<float> zr_backdrop [[texture(0)]], texture2d<float> zr_content [[texture(1)]], sampler zr_backdropSmplr [[sampler(0)]], sampler zr_contentSmplr [[sampler(1)]])
{
    effect_blend_saturation_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _50, zr_content, zr_contentSmplr);
    return out;
}

