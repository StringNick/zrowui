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

struct BackdropFrosted
{
    float4 params;
    float4 tint;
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
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _34)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_34.zr_origin + ((p - _34.zr_layer.xy) * _34.zr_scale)) / _34.zr_target));
}

static inline __attribute__((always_inline))
float4 zr_backdrop_blur_at(thread const float2& p, constant EffectBuiltins& _34, texture2d<float> zr_backdropBlur, sampler zr_backdropBlurSmplr)
{
    return zr_backdropBlur.sample(zr_backdropBlurSmplr, ((p - _34.zr_layer.xy) / fast::max(_34.zr_layer.zw, float2(1.0))));
}

static inline __attribute__((always_inline))
float rrect_sdf(thread const float2& p, thread const float2& size, thread const float& radius)
{
    float r = fast::clamp(radius, 0.0, fast::min(size.x, size.y) * 0.5);
    float2 h = size * 0.5;
    float2 q = abs(p - h) - (h - float2(r));
    return (length(fast::max(q, float2(0.0))) + fast::min(fast::max(q.x, q.y), 0.0)) - r;
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _34, texture2d<float> zr_backdropBlur, sampler zr_backdropBlurSmplr, constant BackdropFrosted& u)
{
    float scale = fast::max(_34.zr_scale, 9.9999997473787516355514526367188e-05);
    float2 param = p;
    float4 orig = zr_backdrop_at(param, zr_backdrop, zr_backdropSmplr, _34);
    float4 _138;
    if (u.params.y >= 0.5)
    {
        float2 param_1 = p;
        _138 = zr_backdrop_blur_at(param_1, _34, zr_backdropBlur, zr_backdropBlurSmplr);
    }
    else
    {
        _138 = orig;
    }
    float4 src = _138;
    float3 _154;
    if (src.w > 9.9999997473787516355514526367188e-05)
    {
        _154 = src.xyz / float3(src.w);
    }
    else
    {
        _154 = float3(0.0);
    }
    float3 rgb = _154;
    float y = dot(rgb, float3(0.2125999927520751953125, 0.715200006961822509765625, 0.072200000286102294921875));
    rgb = fast::clamp(mix(float3(y), rgb, float3(fast::max(u.params.x, 0.0))), float3(0.0), float3(1.0));
    float4 adjusted = float4(rgb * src.w, src.w);
    float ta = fast::clamp(u.tint.w, 0.0, 1.0);
    float4 fx = float4(u.tint.xyz * ta, ta) + (adjusted * (1.0 - ta));
    if (u.params.z > 0.0)
    {
        float aa = 0.5 / scale;
        float2 param_2 = p;
        float2 param_3 = fast::max(_34.zr_size, float2(1.0));
        float param_4 = u.params.z;
        float mask = 1.0 - smoothstep(-aa, aa, rrect_sdf(param_2, param_3, param_4));
        return mix(orig, fx, float4(mask));
    }
    return fx;
}

fragment effect_backdrop_frosted_out effect_backdrop_frosted(effect_backdrop_frosted_in in [[stage_in]], constant EffectBuiltins& _34 [[buffer(0)]], constant BackdropFrosted& u [[buffer(1)]], texture2d<float> zr_backdrop [[texture(0)]], texture2d<float> zr_backdropBlur [[texture(2)]], sampler zr_backdropSmplr [[sampler(0)]], sampler zr_backdropBlurSmplr [[sampler(2)]])
{
    effect_backdrop_frosted_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _34, zr_backdropBlur, zr_backdropBlurSmplr, u);
    return out;
}
