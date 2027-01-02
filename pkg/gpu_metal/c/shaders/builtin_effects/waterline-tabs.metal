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

struct WaterlineTabs
{
    float4 caps;
    float4 drops;
    float4 layoutBox;
    float4 impact;
    float4 base;
    float4 tint;
    float4 hue;
};

struct effect_waterline_tabs_out
{
    float4 zr_color [[color(0)]];
};

struct effect_waterline_tabs_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float cap_sdf(thread const float2& p, thread const float& x, thread const float& q, thread const float& r, thread const float& sy, constant WaterlineTabs& u)
{
    float2 d = float2(fast::max(0.0, abs(p.x - x) - q), (p.y - u.layoutBox.w) / fast::max(sy, 9.9999997473787516355514526367188e-05));
    return (length(d) - r) * fast::min(1.0, sy);
}

static inline __attribute__((always_inline))
float zr_smin(thread const float& a, thread const float& b, thread const float& k)
{
    float h = fast::clamp(0.5 + ((0.5 * (b - a)) / k), 0.0, 1.0);
    return mix(b, a, h) - ((k * h) * (1.0 - h));
}

static inline __attribute__((always_inline))
float bead_sdf(thread const float2& p, thread const float& x, thread const float& factor, thread const float& lift, thread const float& r, constant WaterlineTabs& u)
{
    float amount = smoothstep(0.2199999988079071044921875 * r, 1.5499999523162841796875 * r, fast::min(abs(x - u.caps.x), abs(x - u.caps.y)));
    float2 center = float2(x, u.layoutBox.w + ((lift * amount) * r));
    return (length(p - center) - ((r * factor) * amount)) + (((1.0 - amount) * 2.0) * r);
}

static inline __attribute__((always_inline))
float2 water_sdf(thread const float2& p, constant WaterlineTabs& u)
{
    float r = u.caps.w;
    if (r < 1.0)
    {
        return float2(1000.0);
    }
    float d = abs(u.caps.x - u.caps.y);
    float thin = fast::clamp(d / fast::max(2.0 * (u.caps.z + r), 1.0), 0.0, 1.0);
    float sy = 1.0 - (0.20000000298023223876953125 * thin);
    float2 param = p;
    float param_1 = u.caps.x;
    float param_2 = u.caps.z * (1.0 - (0.25 * thin));
    float param_3 = r * (1.0 - (0.119999997317790985107421875 * thin));
    float param_4 = sy;
    float head = cap_sdf(param, param_1, param_2, param_3, param_4, u);
    float2 param_5 = p;
    float param_6 = u.caps.y;
    float param_7 = u.caps.z * (1.0 - (0.800000011920928955078125 * thin));
    float param_8 = r * (0.62000000476837158203125 - (0.119999997317790985107421875 * thin));
    float param_9 = sy;
    float tail = cap_sdf(param_5, param_6, param_7, param_8, param_9, u);
    float param_10 = head;
    float param_11 = tail;
    float param_12 = fast::max(r * mix(0.07999999821186065673828125, 0.62000000476837158203125, smoothstep(0.0, 0.20000000298023223876953125, thin)), 9.9999997473787516355514526367188e-06);
    float main_d = zr_smin(param_10, param_11, param_12);
    float k = fast::max(r * 0.62000000476837158203125, 9.9999997473787516355514526367188e-06);
    float2 param_13 = p;
    float param_14 = u.drops.x;
    float param_15 = 0.4000000059604644775390625;
    float param_16 = 0.2599999904632568359375;
    float param_17 = r;
    float param_18 = main_d;
    float param_19 = bead_sdf(param_13, param_14, param_15, param_16, param_17, u);
    float param_20 = k;
    float d0 = zr_smin(param_18, param_19, param_20);
    float2 param_21 = p;
    float param_22 = u.drops.y;
    float param_23 = 0.319999992847442626953125;
    float param_24 = -0.2800000011920928955078125;
    float param_25 = r;
    float param_26 = d0;
    float param_27 = bead_sdf(param_21, param_22, param_23, param_24, param_25, u);
    float param_28 = k;
    float d1 = zr_smin(param_26, param_27, param_28);
    float2 param_29 = p;
    float param_30 = u.drops.z;
    float param_31 = 0.2599999904632568359375;
    float param_32 = 0.2199999988079071044921875;
    float param_33 = r;
    float param_34 = d1;
    float param_35 = bead_sdf(param_29, param_30, param_31, param_32, param_33, u);
    float param_36 = k;
    float d2 = zr_smin(param_34, param_35, param_36);
    return float2(d2, main_d);
}

static inline __attribute__((always_inline))
float ripple(thread const float2& p, thread const float& x, thread const float& t, thread const float& s, constant WaterlineTabs& u)
{
    float front = length(p - float2(x, u.layoutBox.w)) - ((240.0 * s) * fast::max(t, 0.0));
    return ((step(0.0, t) * exp((-1.7000000476837158203125) * t)) * sin((front * 0.300000011920928955078125) / fast::max(s, 9.9999997473787516355514526367188e-05))) * exp(((-front) * front) / fast::max((700.0 * s) * s, 9.9999997473787516355514526367188e-05));
}

static inline __attribute__((always_inline))
float dome(thread const float& d, thread const float& w)
{
    float t = fast::clamp((-d) / fast::max(w, 9.9999997473787516355514526367188e-05), 0.0, 1.0);
    return sqrt(fast::max(0.0, 1.0 - ((1.0 - t) * (1.0 - t))));
}

static inline __attribute__((always_inline))
float4 zr_backdrop_at(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _116)
{
    return zr_backdrop.sample(zr_backdropSmplr, ((_116.zr_origin + ((p - _116.zr_layer.xy) * _116.zr_scale)) / _116.zr_target));
}

static inline __attribute__((always_inline))
float4 zr_backdrop_blur_at(thread const float2& p, constant EffectBuiltins& _116, texture2d<float> zr_backdropBlur, sampler zr_backdropBlurSmplr)
{
    return zr_backdropBlur.sample(zr_backdropBlurSmplr, ((p - _116.zr_layer.xy) / fast::max(_116.zr_layer.zw, float2(1.0))));
}

static inline __attribute__((always_inline))
float2 fold(thread const float2& q, thread const float& t)
{
    return q + (float2(sin((q.y * 1.10000002384185791015625) + t), cos((q.x * 1.2999999523162841796875) - (t * 0.699999988079071044921875))) * 0.60000002384185791015625);
}

static inline __attribute__((always_inline))
float caustic_cell(thread const float2& q)
{
    return 1.0 / (1.0 + (16.0 * abs(sin(q.x) * sin(q.y))));
}

static inline __attribute__((always_inline))
float caustics(thread const float2& p, thread const float& t)
{
    float2 param = p;
    float param_1 = t;
    float2 q1 = fold(param, param_1);
    float2 param_2 = q1;
    float param_3 = t;
    float2 q2 = fold(param_2, param_3);
    float2 param_4 = q2;
    float param_5 = t;
    float2 q3 = fold(param_4, param_5);
    float2 param_6 = q1;
    float2 param_7 = q2;
    float2 param_8 = q3;
    return ((caustic_cell(param_6) + caustic_cell(param_7)) + caustic_cell(param_8)) / 3.0;
}

static inline __attribute__((always_inline))
float3 reading_ground(thread const float3& c, constant WaterlineTabs& u)
{
    float y = dot(c, float3(0.2125999927520751953125, 0.715200006961822509765625, 0.072200000286102294921875));
    if (u.tint.w > 0.5)
    {
        return c * fast::min(1.0, 0.3499999940395355224609375 / fast::max(0.001000000047497451305389404296875, y));
    }
    return mix(c, float3(1.0), float3(fast::max(0.0, 0.699999988079071044921875 - y) / fast::max(0.001000000047497451305389404296875, 1.0 - y)));
}

static inline __attribute__((always_inline))
float specular_lobe(thread const float3& n, thread const float3& l, thread const float& power)
{
    float nd = fast::max(dot(reflect(-fast::normalize(l), n), float3(0.0, 0.0, 1.0)), 0.0);
    float _582;
    if (nd > 0.0)
    {
        _582 = powr(nd, power);
    }
    else
    {
        _582 = 0.0;
    }
    return _582;
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& _116, texture2d<float> zr_backdropBlur, sampler zr_backdropBlurSmplr, constant WaterlineTabs& u)
{
    float scale = fast::max(_116.zr_scale, 9.9999997473787516355514526367188e-05);
    float dark = step(0.5, u.tint.w);
    float2 halved = u.layoutBox.xy * 0.5;
    float2 q = abs((p - float2(u.layoutBox.z)) - halved);
    float tr = length(float2(fast::max(0.0, q.x - fast::max(0.0, halved.x - halved.y)), q.y)) - halved.y;
    float2 param = p;
    float2 d = water_sdf(param, u);
    float s = fast::max(u.caps.w, 1.0) / 21.0;
    float ts = fast::max(u.layoutBox.y, 1.0) / 54.0;
    float age = fast::clamp((1.0 + u.drops.w) - u.impact.z, 0.0, 1.0);
    float seconds = age * 1.10000002384185791015625;
    float fade = 1.0 - smoothstep(0.7200000286102294921875, 1.0, age);
    float amp = u.impact.w * fade;
    float2 param_1 = p;
    float param_2 = u.impact.x;
    float param_3 = seconds;
    float param_4 = s;
    float2 param_5 = p;
    float param_6 = u.impact.y;
    float param_7 = seconds - 0.300000011920928955078125;
    float param_8 = s;
    float waves = ((0.800000011920928955078125 * ripple(param_1, param_2, param_3, param_4, u)) + (0.800000011920928955078125 * ripple(param_5, param_6, param_7, param_8, u))) * amp;
    waves *= (smoothstep(0.0, 7.0 * s, -tr) * (1.0 - (0.60000002384185791015625 * (1.0 - smoothstep(-1.0, 1.0, d.x)))));
    float param_9 = tr;
    float param_10 = u.layoutBox.y * 0.36000001430511474609375;
    float param_11 = d.x;
    float param_12 = 11.0 * s;
    float height = (((2.400000095367431640625 * ts) * dome(param_9, param_10)) + ((7.5 * s) * dome(param_11, param_12))) + waves;
    float3 n = fast::normalize(float3((-dfdx(height)) * scale, (-dfdy(height)) * scale, 1.0));
    float2 grad_tr = float2(dfdx(tr), dfdy(tr));
    float aa = 0.85000002384185791015625 / scale;
    float pm = 1.0 - smoothstep(-aa, aa, tr);
    float dm = (1.0 - smoothstep(-aa, aa, d.x)) * (1.0 - smoothstep(-2.0, 1.0, tr));
    float2 param_13 = p;
    float4 original = zr_backdrop_at(param_13, zr_backdrop, zr_backdropSmplr, _116);
    float under = tr + (fast::max(0.0, (u.layoutBox.z + halved.y) - p.y) * 1.89999997615814208984375);
    float glow = ((0.2199999988079071044921875 + (0.0599999986588954925537109375 * dark)) * (1.0 - smoothstep(0.20000000298023223876953125, 11.0, under))) * (1.0 - pm);
    if ((pm + glow) <= 0.0)
    {
        return original;
    }
    float3 deep = mix(u.hue.xyz * 0.449999988079071044921875, u.hue.xyz, float3(dark));
    float3 scene = mix(original.xyz, deep * original.w, float3(glow));
    float2 param_14 = p - ((n.xy * 9.0) * s);
    float3 behind = zr_backdrop_blur_at(param_14, _116, zr_backdropBlur, zr_backdropBlurSmplr).xyz;
    float rim = 1.0 - smoothstep(0.0, fast::max(u.layoutBox.y * 0.36000001430511474609375, 9.9999997473787516355514526367188e-05), -tr);
    float3 ground = mix(mix(behind, float3(1.0), float3(0.1599999964237213134765625)), u.base.xyz, float3(mix(0.4199999868869781494140625, 0.14000000059604644775390625, rim)));
    ground = mix(ground, mix(behind, u.base.xyz, float3(mix(0.5, 0.23999999463558197021484375, rim))), float3(dark));
    float2 param_15 = p - float2(0.0, 5.0 * s);
    float shade = ((1.0 - smoothstep((-9.0) * s, 9.0 * s, water_sdf(param_15, u).x)) * (1.0 - dm)) * pm;
    ground = mix(ground, deep, float3(shade * (0.12999999523162841796875 + (0.0900000035762786865234375 * dark))));
    float body = 0.5 + (0.5 * fast::clamp((-n.y) * 3.0, -1.0, 1.0));
    float3 tone = mix(float3(1.0), u.hue.xyz, float3(mix(0.4199999868869781494140625, 0.4799999892711639404296875, dark)));
    float da = (dm * (0.319999992847442626953125 + (0.14000000059604644775390625 * body))) * (1.0 - (0.4000000059604644775390625 * dark));
    ground = mix(ground, mix(tone, float3(1.0), float3(body * 0.60000002384185791015625)), float3(da));
    float param_16 = d.x;
    float param_17 = 11.0 * s;
    float th = dome(param_16, param_17);
    float phase = (u.drops.w * 2.599999904632568359375) + (u.caps.x * 0.01200000010430812835693359375);
    float2 param_18 = (p + (((n.xy * th) * 18.0) * s)) * (0.085000000894069671630859375 / fast::max(s, 9.9999997473787516355514526367188e-05));
    float param_19 = phase;
    float cs = caustics(param_18, param_19);
    ground = mix(ground, float3(1.0), float3(fast::clamp(((smoothstep(0.660000026226043701171875, 1.0, cs) * 0.1599999964237213134765625) * th) * dm, 0.0, 1.0)));
    float3 param_20 = ground;
    float3 color = reading_ground(param_20, u);
    float3 param_21 = n;
    float3 param_22 = float3(-0.449999988079071044921875, -0.800000011920928955078125, 0.85000002384185791015625);
    float param_23 = 70.0;
    float spec = specular_lobe(param_21, param_22, param_23);
    float3 param_24 = n;
    float3 param_25 = float3(0.60000002384185791015625, 0.75, 0.699999988079071044921875);
    float param_26 = 22.0;
    float spec2 = specular_lobe(param_24, param_25, param_26) * 0.300000011920928955078125;
    float fres = fast::clamp((1.0 - n.z) * 4.0, 0.0, 1.0);
    float3 spectral = float3(0.5) + (cos((((float3(0.0, 0.3300000131130218505859375, 0.670000016689300537109375) + float3(fres * 0.85000002384185791015625)) + float3((p.x * 0.002799999900162220001220703125) / fast::max(s, 9.9999997473787516355514526367188e-05))) + float3(phase * 0.0500000007450580596923828125)) * 6.28318023681640625) * 0.5);
    float3 edge = mix(spectral, mix(u.hue.xyz, float3(1.0), float3(0.25)), float3(0.449999988079071044921875));
    float2 outward = fast::normalize(grad_tr + float2(9.9999997473787516355514526367188e-06));
    float lit = fast::clamp(0.5 - (0.699999988079071044921875 * dot(outward, float2(0.547785937786102294921875, 0.83661854267120361328125))), 0.0, 1.0);
    float rail = (pm * (1.0 - smoothstep(0.0, 1.60000002384185791015625, -tr))) * (1.0 - dm);
    color = mix(color, mix(mix(u.hue.xyz, deep, float3(0.3499999940395355224609375)), float3(1.0), float3(lit)), float3(rail * mix(0.62000000476837158203125, 0.5, dark)));
    float glass = fast::clamp((pm * (1.0 - dm)) * (((fres * 0.5) + (spec * 0.89999997615814208984375)) + spec2), 0.0, 1.0);
    color = mix(color, mix(float3(1.0), edge, float3(0.5 * fres)), float3(glass));
    float band = dm * (1.0 - smoothstep(0.0, 7.0 * s, -d.x));
    color = mix(color, mix(u.hue.xyz * 0.699999988079071044921875, mix(u.hue.xyz, float3(1.0), float3(0.100000001490116119384765625)), float3(dark)), float3(band * 0.2599999904632568359375));
    float crescent = (dm * smoothstep(0.119999997317790985107421875, 0.550000011920928955078125, dot(n.xy, float2(0.5432512760162353515625, 0.83957016468048095703125)))) * smoothstep(0.0, 3.0 * s, -d.x);
    color = mix(color, float3(1.0), float3(fast::clamp(crescent * 0.699999988079071044921875, 0.0, 1.0)));
    color = mix(color, float3(1.0), float3(fast::clamp(dm * ((spec * 1.2000000476837158203125) + (spec2 * 0.5)), 0.0, 1.0)));
    color = mix(color, mix(float3(1.0), edge, float3(0.550000011920928955078125)), float3((dm * smoothstep((-2.0) * s, 0.0, d.x)) * 0.449999988079071044921875));
    float wet = (fast::clamp(abs(waves) * 0.2199999988079071044921875, 0.0, 0.3499999940395355224609375) * pm) * (1.0 - dm);
    color = mix(color, mix(edge, float3(1.0), float3(0.4000000059604644775390625)), float3(wet));
    return float4(mix(scene, color, float3(pm)), mix(original.w, 1.0, pm));
}

fragment effect_waterline_tabs_out effect_waterline_tabs(effect_waterline_tabs_in in [[stage_in]], constant EffectBuiltins& _116 [[buffer(0)]], constant WaterlineTabs& u [[buffer(1)]], texture2d<float> zr_backdrop [[texture(0)]], texture2d<float> zr_backdropBlur [[texture(2)]], sampler zr_backdropSmplr [[sampler(0)]], sampler zr_backdropBlurSmplr [[sampler(2)]])
{
    effect_waterline_tabs_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, zr_backdrop, zr_backdropSmplr, _116, zr_backdropBlur, zr_backdropBlurSmplr, u);
    return out;
}
