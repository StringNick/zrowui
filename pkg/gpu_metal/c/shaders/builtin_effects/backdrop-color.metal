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

struct ColourStages
{
    float4 s0r0;
    float4 s0r1;
    float4 s0r2;
    float4 s0r3;
    float4 s0o;
    float4 s1r0;
    float4 s1r1;
    float4 s1r2;
    float4 s1r3;
    float4 s1o;
    float4 s2r0;
    float4 s2r1;
    float4 s2r2;
    float4 s2r3;
    float4 s2o;
    float4 count;
};

struct effect_backdrop_color_out
{
    float4 zr_color [[color(0)]];
};

struct effect_backdrop_color_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _34)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_34.zr_origin + ((p - _34.zr_layer.xy) * _34.zr_scale)) / _34.zr_target));
}

static inline __attribute__((always_inline))
float4 filter_stage(thread const float4& u, thread const float4& r0, thread const float4& r1, thread const float4& r2, thread const float4& r3, thread const float4& o)
{
    return fast::clamp(float4(dot(r0, u), dot(r1, u), dot(r2, u), dot(r3, u)) + o, float4(0.0), float4(1.0));
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _34, constant ColourStages& _113)
{
    float2 param = p;
    float4 c = zr_backdrop_at(param, zr_backdrop, zr_backdropSmplr, _34);
    if (c.w <= 0.0)
    {
        return float4(0.0);
    }
    float4 u = float4(c.xyz / float3(c.w), c.w);
    if (_113.count.x > 0.5)
    {
        float4 param_1 = u;
        float4 param_2 = _113.s0r0;
        float4 param_3 = _113.s0r1;
        float4 param_4 = _113.s0r2;
        float4 param_5 = _113.s0r3;
        float4 param_6 = _113.s0o;
        u = filter_stage(param_1, param_2, param_3, param_4, param_5, param_6);
    }
    if (_113.count.x > 1.5)
    {
        float4 param_7 = u;
        float4 param_8 = _113.s1r0;
        float4 param_9 = _113.s1r1;
        float4 param_10 = _113.s1r2;
        float4 param_11 = _113.s1r3;
        float4 param_12 = _113.s1o;
        u = filter_stage(param_7, param_8, param_9, param_10, param_11, param_12);
    }
    if (_113.count.x > 2.5)
    {
        float4 param_13 = u;
        float4 param_14 = _113.s2r0;
        float4 param_15 = _113.s2r1;
        float4 param_16 = _113.s2r2;
        float4 param_17 = _113.s2r3;
        float4 param_18 = _113.s2o;
        u = filter_stage(param_13, param_14, param_15, param_16, param_17, param_18);
    }
    return float4(u.xyz * u.w, u.w);
}

fragment effect_backdrop_color_out effect_backdrop_color(effect_backdrop_color_in in [[stage_in]], constant EffectBuiltins& _34 [[buffer(0)]], constant ColourStages& _113 [[buffer(1)]], texture2d<float> zr_backdrop [[texture(0)]], sampler zr_backdropSmplr [[sampler(0)]])
{
    effect_backdrop_color_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _34, _113);
    return out;
}

