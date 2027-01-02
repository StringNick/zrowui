#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

// Implementation of the GLSL mod() function, which is slightly different than Metal fmod()
template<typename Tx, typename Ty>
inline Tx mod(Tx x, Ty y)
{
    return x - y * floor(x / y);
}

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
    float4 base;
    float4 peak;
    float4 timing;
    float4 style;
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
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _31)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_31.zr_origin + ((p - _31.zr_layer.xy) * _31.zr_scale)) / _31.zr_target));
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
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _31, constant ShimmerParams& u)
{
    float scale = fast::max(_31.zr_scale, 9.9999997473787516355514526367188e-05);
    float2 param = p;
    float4 bg = zr_backdrop_at(param, zr_backdrop, zr_backdropSmplr, _31);
    float _117;
    if (u.style.x >= 0.0)
    {
        _117 = u.style.x;
    }
    else
    {
        _117 = _31.zr_time;
    }
    float t = _117;
    float cycle = fast::max(u.timing.x, 0.00999999977648258209228515625);
    float cross_frac = fast::clamp(u.timing.y, 0.00999999977648258209228515625, 1.0);
    float band_frac = fast::clamp(u.timing.z, 0.0199999995529651641845703125, 2.0);
    float angle = u.timing.w;
    float2 dir = float2(cos(angle), sin(angle));
    float2 sz = fast::max(_31.zr_size, float2(1.0));
    float span = abs(sz.x * dir.x) + abs(sz.y * dir.y);
    float bw = fast::max(span * band_frac, 1.0);
    float u_pos = dot(p - (sz * 0.5), dir) + (span * 0.5);
    float cyc = mod(fast::max(t, 0.0), cycle) / cycle;
    float band = 0.0;
    if (cyc < cross_frac)
    {
        float local_t = cyc / cross_frac;
        float sweep = mix((-bw) * 0.5, span + (bw * 0.5), local_t);
        float d = (u_pos - sweep) / (bw * 0.5);
        if (abs(d) < 1.0)
        {
            band = 0.5 + (0.5 * cos(3.1415927410125732421875 * d));
        }
    }
    float k = fast::clamp(band * fast::max(u.style.y, 0.0), 0.0, 1.0);
    float aa = 0.5 / scale;
    float2 param_1 = p;
    float2 param_2 = sz;
    float param_3 = u.style.z;
    float mask = 1.0 - smoothstep(-aa, aa, rrect_sdf(param_1, param_2, param_3));
    float4 fx;
    if (u.style.w > 0.5)
    {
        float pa = fast::clamp(u.peak.w * k, 0.0, 1.0);
        fx = float4(u.peak.xyz * pa, pa) + (bg * (1.0 - pa));
    }
    else
    {
        float4 s = mix(u.base, u.peak, float4(k));
        float sa = fast::clamp(s.w, 0.0, 1.0);
        fx = float4(s.xyz * sa, sa) + (bg * (1.0 - sa));
    }
    return mix(bg, fx, float4(mask));
}

fragment effect_shimmer_out effect_shimmer(effect_shimmer_in in [[stage_in]], constant EffectBuiltins& _31 [[buffer(0)]], constant ShimmerParams& u [[buffer(1)]], texture2d<float> zr_backdrop [[texture(0)]], sampler zr_backdropSmplr [[sampler(0)]])
{
    effect_shimmer_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _31, u);
    return out;
}
