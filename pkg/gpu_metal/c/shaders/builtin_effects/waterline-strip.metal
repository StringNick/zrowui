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

struct WaterlineStrip
{
    float4 caps;
    float4 shape;
    float4 fill;
    float4 edge;
    float4 shade;
};

struct effect_waterline_strip_out
{
    float4 zr_color [[color(0)]];
};

struct effect_waterline_strip_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _28)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_28.zr_origin + ((p - _28.zr_layer.xy) * _28.zr_scale)) / _28.zr_target));
}

static inline __attribute__((always_inline))
float lens_sdf(thread const float2& p, constant WaterlineStrip& u)
{
    float r = u.caps.w;
    float gap = abs(u.caps.x - u.caps.y);
    float stretch = fast::clamp(gap / fast::max(2.0 * (u.caps.z + r), 1.0), 0.0, 1.0);
    float ry = fast::max(r - ((0.5 * u.shape.y) * stretch), 0.5);
    float reach = (u.caps.z + (0.5 * gap)) + (r - ry);
    float2 q = float2(fast::max(0.0, abs(p.x - (0.5 * (u.caps.x + u.caps.y))) - reach), p.y - u.shape.x);
    return mix(1000.0, length(q) - ry, step(1.0, r));
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _28, constant WaterlineStrip& u)
{
    float scale = fast::max(_28.zr_scale, 9.9999997473787516355514526367188e-05);
    float2 param = p;
    float4 original = zr_backdrop_at(param, zr_backdrop, zr_backdropSmplr, _28);
    float aa = 0.5 / scale;
    float2 param_1 = p;
    float d = lens_sdf(param_1, u);
    float mask = 1.0 - smoothstep(-aa, aa, d);
    float blur = fast::max(u.shade.y, 9.9999997473787516355514526367188e-05);
    float2 param_2 = p - float2(0.0, u.shade.x);
    float contact = u.shade.z * (1.0 - smoothstep(-blur, blur, lens_sdf(param_2, u)));
    float ring = u.shade.w * (1.0 - smoothstep(u.shape.w - aa, u.shape.w + aa, d));
    float shadow = (1.0 - ((1.0 - contact) * (1.0 - ring))) * (1.0 - mask);
    float4 under = float4(original.xyz * (1.0 - shadow), original.w + (shadow * (1.0 - original.w)));
    float rim = smoothstep((-u.shape.z) - aa, (-u.shape.z) + aa, d);
    float3 body = mix(u.fill.xyz, u.edge.xyz, float3(u.edge.w * rim));
    return (under * (1.0 - mask)) + (float4(body, 1.0) * mask);
}

fragment effect_waterline_strip_out effect_waterline_strip(effect_waterline_strip_in in [[stage_in]], constant EffectBuiltins& _28 [[buffer(0)]], constant WaterlineStrip& u [[buffer(1)]], texture2d<float> zr_backdrop [[texture(0)]], sampler zr_backdropSmplr [[sampler(0)]])
{
    effect_waterline_strip_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _28, u);
    return out;
}
