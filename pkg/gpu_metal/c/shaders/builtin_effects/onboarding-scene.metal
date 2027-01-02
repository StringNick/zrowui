#pragma clang diagnostic ignored "-Wmissing-prototypes"
#pragma clang diagnostic ignored "-Wmissing-braces"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

template<typename T, uint Num>
struct spvUnsafeArray
{
    T elements[Num ? Num : 1];

    thread T& operator [] (size_t pos) thread
    {
        return elements[pos];
    }
    constexpr const thread T& operator [] (size_t pos) const thread
    {
        return elements[pos];
    }

    device T& operator [] (size_t pos) device
    {
        return elements[pos];
    }
    constexpr const device T& operator [] (size_t pos) const device
    {
        return elements[pos];
    }

    constexpr const constant T& operator [] (size_t pos) const constant
    {
        return elements[pos];
    }

    threadgroup T& operator [] (size_t pos) threadgroup
    {
        return elements[pos];
    }
    constexpr const threadgroup T& operator [] (size_t pos) const threadgroup
    {
        return elements[pos];
    }
};

struct Hand
{
    float2 at;
    float2 lean;
    float on;
    float stir;
};

struct SceneParams
{
    float4 a;
    float4 b;
    float4 c;
    float4 d;
};

struct EffectBuiltins
{
    float2 zr_size;
    float zr_scale;
    float zr_time;
    float2 zr_origin;
    float2 zr_target;
    float4 zr_layer;
};

constant spvUnsafeArray<uint, 27> _1133 = spvUnsafeArray<uint, 27>({ 16u, 16u, 124u, 254u, 254u, 254u, 124u, 40u, 108u, 68u, 40u, 254u, 254u, 254u, 254u, 84u, 84u, 0u, 0u, 124u, 254u, 402u, 511u, 254u, 186u, 130u, 198u });

struct effect_onboarding_scene_out
{
    float4 zr_color [[color(0)]];
};

struct effect_onboarding_scene_in
{
    float2 zr_local [[user(locn0)]];
};

static inline __attribute__((always_inline))
float3 pick4(thread const float3& a, thread const float3& b, thread const float3& c, thread const float3& d, thread const float& ph)
{
    float3 r = mix(a, b, float3(smoothstep(0.0, 1.0, ph)));
    r = mix(r, c, float3(smoothstep(1.0, 2.0, ph)));
    return mix(r, d, float3(smoothstep(2.0, 3.0, ph)));
}

static inline __attribute__((always_inline))
float h21(thread const float2& p)
{
    float3 q = fract(p.xyx * 0.103100001811981201171875);
    q += float3(dot(q, q.yzx + float3(33.3300018310546875)));
    return fract((q.x + q.y) * q.z);
}

static inline __attribute__((always_inline))
float pick4f(thread const float& a, thread const float& b, thread const float& c, thread const float& d, thread const float& ph)
{
    float3 param = float3(a);
    float3 param_1 = float3(b);
    float3 param_2 = float3(c);
    float3 param_3 = float3(d);
    float param_4 = ph;
    return pick4(param, param_1, param_2, param_3, param_4).x;
}

static inline __attribute__((always_inline))
float vnoise(thread const float2& p)
{
    float2 i = floor(p);
    float2 f = fract(p);
    f = (f * f) * (float2(3.0) - (f * 2.0));
    float2 param = i;
    float2 param_1 = i + float2(1.0, 0.0);
    float2 param_2 = i + float2(0.0, 1.0);
    float2 param_3 = i + float2(1.0);
    return mix(mix(h21(param), h21(param_1), f.x), mix(h21(param_2), h21(param_3), f.x), f.y);
}

static inline __attribute__((always_inline))
float fbm(thread const float2& p)
{
    float2 param = p;
    float2 param_1 = (p * 2.0299999713897705078125) + float2(7.099999904632568359375);
    float2 param_2 = (p * 4.099999904632568359375) + float2(3.7000000476837158203125);
    return ((0.5 * vnoise(param)) + (0.300000011920928955078125 * vnoise(param_1))) + (0.20000000298023223876953125 * vnoise(param_2));
}

static inline __attribute__((always_inline))
float ridge(thread const float& x, thread const float& k, thread const float& t)
{
    float2 param = float2(((x * (1.10000002384185791015625 + (0.5 * k))) + (k * 11.30000019073486328125)) + ((t * 0.006000000052154064178466796875) * (k + 1.0)), k * 3.099999904632568359375);
    return fbm(param);
}

static inline __attribute__((always_inline))
float3 pixels(thread const float2& p, thread const float2& sz, thread const float& ph, thread const float& t, thread const Hand& hand, thread const float& reveal, constant SceneParams& u)
{
    float cell = 9.0;
    float2 id = floor(p / float2(cell));
    float2 f = fract(p / float2(cell)) - float2(0.5);
    float2 hv = ((id + float2(0.5)) * cell) - hand.at;
    float hd = length(hv);
    float near = hand.on * exp(((-hd) * hd) / 14400.0);
    float wave = ((hand.on * hand.stir) * exp((-hd) / 210.0)) * sin((hd * 0.054999999701976776123046875) - (t * 9.0));
    float2 tile_id = id;
    id = floor((id - ((hv / float2(fast::max(hd, 1.0))) * ((near * 2.400000095367431640625) + (wave * 1.60000002384185791015625)))) + float2(0.5));
    float2 g = sz / float2(cell);
    float2 q = ((id + float2(0.5)) * cell) / float2(sz.y);
    float asp = sz.x / sz.y;
    float3 param = float3(0.37999999523162841796875, 0.560000002384185791015625, 0.89999997615814208984375);
    float3 param_1 = float3(0.4699999988079071044921875, 0.5, 0.7400000095367431640625);
    float3 param_2 = float3(0.2199999988079071044921875, 0.17000000178813934326171875, 0.4199999868869781494140625);
    float3 param_3 = float3(0.017999999225139617919921875, 0.0199999995529651641845703125, 0.04500000178813934326171875);
    float param_4 = ph;
    float3 top = pick4(param, param_1, param_2, param_3, param_4);
    float3 param_5 = float3(0.959999978542327880859375, 0.86000001430511474609375, 0.819999992847442626953125);
    float3 param_6 = float3(1.0, 0.730000019073486328125, 0.4000000059604644775390625);
    float3 param_7 = float3(0.939999997615814208984375, 0.449999988079071044921875, 0.4199999868869781494140625);
    float3 param_8 = float3(0.0949999988079071044921875, 0.104999996721744537353515625, 0.2599999904632568359375);
    float param_9 = ph;
    float3 hor = pick4(param_5, param_6, param_7, param_8, param_9);
    float3 param_10 = float3(1.0, 0.9700000286102294921875, 0.86000001430511474609375);
    float3 param_11 = float3(1.0, 0.89999997615814208984375, 0.519999980926513671875);
    float3 param_12 = float3(1.0, 0.62000000476837158203125, 0.36000001430511474609375);
    float3 param_13 = float3(0.87999999523162841796875, 0.89999997615814208984375, 1.0);
    float param_14 = ph;
    float3 sun = pick4(param_10, param_11, param_12, param_13, param_14);
    float2 param_15 = id;
    float dith = (h21(param_15) - 0.5) * 0.100000001490116119384765625;
    float yy = fast::clamp((q.y / 0.7400000095367431640625) + dith, 0.0, 1.0);
    float3 c = mix(top, hor, float3(powr(yy, 1.5)));
    float param_16 = 0.4199999868869781494140625;
    float param_17 = 0.5;
    float param_18 = 0.62000000476837158203125;
    float param_19 = 0.2199999988079071044921875;
    float param_20 = ph;
    float2 sc = float2(asp * 0.699999988079071044921875, pick4f(param_16, param_17, param_18, param_19, param_20) + ((1.0 - reveal) * 0.60000002384185791015625)) - (hand.lean * 0.01400000043213367462158203125);
    float r = length(q - sc);
    float param_21 = 0.12999999523162841796875;
    float param_22 = 0.1550000011920928955078125;
    float param_23 = 0.185000002384185791015625;
    float param_24 = 0.061999998986721038818359375;
    float param_25 = ph;
    float R = pick4f(param_21, param_22, param_23, param_24, param_25);
    float param_26 = 0.449999988079071044921875;
    float param_27 = 0.550000011920928955078125;
    float param_28 = 0.5;
    float param_29 = 0.2199999988079071044921875;
    float param_30 = ph;
    c = mix(c, sun, float3(exp((-fast::max(r - R, 0.0)) * 6.0) * pick4f(param_26, param_27, param_28, param_29, param_30)));
    int hill = -1;
    float line = 0.0;
    for (int k = 3; k >= 0; k--)
    {
        float fk = float(k);
        float highest = ((0.60000002384185791015625 + (fk * 0.0949999988079071044921875)) - (0.14519999921321868896484375 * (1.0 - (fk * 0.1599999964237213134765625)))) - ((2.0 * cell) / sz.y);
        if (q.y < highest)
        {
            continue;
        }
        float param_31 = q.x;
        float param_32 = fk;
        float param_33 = t;
        line = ((0.60000002384185791015625 + (fk * 0.0949999988079071044921875)) - ((0.2199999988079071044921875 * (ridge(param_31, param_32, param_33) - 0.3499999940395355224609375)) * (1.0 - (fk * 0.1599999964237213134765625)))) + ((1.0 - reveal) * (0.5 + (0.1500000059604644775390625 * fk)));
        line = (floor((line * sz.y) / cell) * cell) / sz.y;
        if (q.y >= line)
        {
            hill = k;
            break;
        }
    }
    if (hill < 0)
    {
        float2 param_34 = float2((q.x * 1.5) + (t * 0.0199999995529651641845703125), q.y * 7.0);
        float cl = fbm(param_34);
        float param_35 = 0.60000002384185791015625;
        float param_36 = 0.5;
        float param_37 = 0.319999992847442626953125;
        float param_38 = 0.02999999932944774627685546875;
        float param_39 = ph;
        c = mix(c, mix(hor, float3(1.0), float3(0.449999988079071044921875)), float3((smoothstep(0.560000002384185791015625, 0.699999988079071044921875, cl + dith) * (1.0 - smoothstep(0.4199999868869781494140625, 0.62000000476837158203125, q.y))) * pick4f(param_35, param_36, param_37, param_38, param_39)));
        if (r < (R + (dith * 0.100000001490116119384765625)))
        {
            c = sun;
        }
        float2 param_40 = id + float2(17.0);
        float star = ((step(0.992500007152557373046875, h21(param_40)) * (1.0 - smoothstep(0.3499999940395355224609375, 0.62000000476837158203125, q.y))) * step(R + 0.0199999995529651641845703125, r)) * smoothstep(1.89999997615814208984375, 3.0, ph);
        float2 param_41 = id;
        c += float3(star * (0.550000011920928955078125 + (0.449999988079071044921875 * sin((t * 1.60000002384185791015625) + (h21(param_41) * 40.0)))));
    }
    float3 param_42 = float3(0.17000000178813934326171875, 0.36000001430511474609375, 0.3300000131130218505859375);
    float3 param_43 = float3(0.25, 0.2700000107288360595703125, 0.1500000059604644775390625);
    float3 param_44 = float3(0.12999999523162841796875, 0.0900000035762786865234375, 0.20000000298023223876953125);
    float3 param_45 = float3(0.0199999995529651641845703125, 0.026000000536441802978515625, 0.0500000007450580596923828125);
    float param_46 = ph;
    float3 front = pick4(param_42, param_43, param_44, param_45, param_46);
    front = mix(front, u.b.xyz * 0.300000011920928955078125, float3(u.b.w));
    if (hill >= 0)
    {
        float fk_1 = float(hill);
        float3 hc = mix(hor * 0.800000011920928955078125, front, float3(0.319999992847442626953125 + (0.22599999606609344482421875 * fk_1)));
        float lip = step(q.y, line + ((1.5 * cell) / sz.y));
        float param_47 = 0.5;
        float param_48 = 0.75;
        float param_49 = 0.699999988079071044921875;
        float param_50 = 0.3499999940395355224609375;
        float param_51 = ph;
        hc = mix(hc, sun, float3((lip * exp((-abs(q.x - sc.x)) * 2.599999904632568359375)) * pick4f(param_47, param_48, param_49, param_50, param_51)));
        float2 param_52 = id + float2(fk_1 * 31.0);
        hc *= (1.0 + ((h21(param_52) - 0.5) * 0.119999997317790985107421875));
        float2 param_53 = (id * 1.7000000476837158203125) + float2(fk_1 * 5.0);
        float win = (step(0.984000027179718017578125, h21(param_53)) * step(line + 0.0199999995529651641845703125, q.y)) * smoothstep(1.39999997615814208984375, 2.7000000476837158203125, ph);
        float2 param_54 = id;
        hc = mix(hc, float3(1.0, 0.7799999713897705078125, 0.4000000059604644775390625), float3(win * (0.64999997615814208984375 + (0.3499999940395355224609375 * sin((t * 0.800000011920928955078125) + (h21(param_54) * 30.0))))));
        c = hc;
    }
    float _979;
    float3 _1160;
    for (int k_1 = 0; k_1 < 3; k_1++)
    {
        float fk_2 = float(k_1);
        float px = 1.0;
        float path = fract(((0.4600000083446502685546875 + (fk_2 * 0.125)) + (step(1.5, fk_2) * 0.100000001490116119384765625)) + ((t * 0.006000000052154064178466796875) * (1.0 + (0.300000011920928955078125 * fk_2))));
        float cx = floor(path * (g.x + 30.0)) - 15.0;
        bool _848 = id.x < cx;
        bool _857;
        if (!_848)
        {
            _857 = id.x >= (cx + 9.0);
        }
        else
        {
            _857 = _848;
        }
        if (_857)
        {
            continue;
        }
        float wx = ((cx + 9.0) * cell) / sz.y;
        float param_55 = wx;
        float param_56 = 3.0;
        float param_57 = t;
        float ground = (0.8849999904632568359375 - ((0.2199999988079071044921875 * (ridge(param_55, param_56, param_57) - 0.3499999940395355224609375)) * 0.519999980926513671875)) + ((1.0 - reveal) * 0.949999988079071044921875);
        float gy = floor((ground * sz.y) / cell);
        float dx = (((hand.at.x / cell) - cx) - 4.5) / 26.0;
        float seen = hand.on * exp((-dx) * dx);
        float hop = step(0.0, sin((t * 5.0) + (fk_2 * 2.0))) + floor(((4.0 * seen) * hand.stir) * abs(sin((t * 7.0) + fk_2)));
        float2 lc = floor((id - float2(cx, ((gy - (9.0 * px)) - hop) + 1.0)) / float2(px));
        bool _955 = lc.x >= 0.0;
        bool _961;
        if (_955)
        {
            _961 = lc.x < 9.0;
        }
        else
        {
            _961 = _955;
        }
        bool _967;
        if (_961)
        {
            _967 = lc.y >= 0.0;
        }
        else
        {
            _967 = _961;
        }
        bool _973;
        if (_967)
        {
            _973 = lc.y < 9.0;
        }
        else
        {
            _973 = _967;
        }
        if (_973)
        {
            if (seen > 0.0500000007450580596923828125)
            {
                _979 = sign(((hand.at.x / cell) - cx) - 4.5);
            }
            else
            {
                _979 = 0.0;
            }
            float look = _979;
            bool _993 = k_1 < 2;
            bool _1002;
            if (_993)
            {
                _1002 = lc.y == ((k_1 == 0) ? 4.0 : 3.0);
            }
            else
            {
                _1002 = _993;
            }
            bool _1008;
            if (_1002)
            {
                _1008 = lc.x > 1.0;
            }
            else
            {
                _1008 = _1002;
            }
            bool _1014;
            if (_1008)
            {
                _1014 = lc.x < 7.0;
            }
            else
            {
                _1014 = _1008;
            }
            lc.x -= (_1014 ? look : 0.0);
            bool _1022 = k_1 == 0;
            bool _1028;
            if (_1022)
            {
                _1028 = lc.y == 4.0;
            }
            else
            {
                _1028 = _1022;
            }
            bool _1041;
            if (_1028)
            {
                bool _1033 = lc.x == 3.0;
                bool _1040;
                if (!_1033)
                {
                    _1040 = lc.x == 5.0;
                }
                else
                {
                    _1040 = _1033;
                }
                _1041 = _1040;
            }
            else
            {
                _1041 = _1028;
            }
            bool _1066;
            if (!_1041)
            {
                bool _1046 = k_1 == 1;
                bool _1052;
                if (_1046)
                {
                    _1052 = lc.y == 3.0;
                }
                else
                {
                    _1052 = _1046;
                }
                bool _1065;
                if (_1052)
                {
                    bool _1057 = lc.x == 3.0;
                    bool _1064;
                    if (!_1057)
                    {
                        _1064 = lc.x == 5.0;
                    }
                    else
                    {
                        _1064 = _1057;
                    }
                    _1065 = _1064;
                }
                else
                {
                    _1065 = _1052;
                }
                _1066 = _1065;
            }
            else
            {
                _1066 = _1041;
            }
            bool _1090;
            if (!_1066)
            {
                bool _1071 = k_1 == 2;
                bool _1077;
                if (_1071)
                {
                    _1077 = lc.y == 3.0;
                }
                else
                {
                    _1077 = _1071;
                }
                bool _1083;
                if (_1077)
                {
                    _1083 = lc.x > 1.0;
                }
                else
                {
                    _1083 = _1077;
                }
                bool _1089;
                if (_1083)
                {
                    _1089 = lc.x < 7.0;
                }
                else
                {
                    _1089 = _1083;
                }
                _1090 = _1089;
            }
            else
            {
                _1090 = _1066;
            }
            if (_1090)
            {
                float open = step(0.0599999986588954925537109375, fract((t * 0.20999999344348907470703125) + (fk_2 * 0.37000000476837158203125)));
                c = mix(float3(0.100000001490116119384765625, 0.0900000035762786865234375, 0.12999999523162841796875), float3(1.0, 0.920000016689300537109375, 0.62000000476837158203125), float3(smoothstep(1.60000002384185791015625, 2.7999999523162841796875, ph)));
                c = mix(float3(0.100000001490116119384765625, 0.0900000035762786865234375, 0.12999999523162841796875), c, float3(open));
                continue;
            }
            uint row = _1133[(k_1 * 9) + int(lc.y)];
            if (((row >> uint(8 - int(lc.x))) & 1u) != 0u)
            {
                if (k_1 == 0)
                {
                    _1160 = float3(0.980000019073486328125, 0.560000002384185791015625, 0.3499999940395355224609375);
                }
                else
                {
                    _1160 = select(float3(0.660000026226043701171875, 0.60000002384185791015625, 0.980000019073486328125), float3(0.449999988079071044921875, 0.7799999713897705078125, 0.660000026226043701171875), bool3(k_1 == 1));
                }
                float3 tint = _1160;
                float param_58 = 1.0;
                float param_59 = 0.959999978542327880859375;
                float param_60 = 0.86000001430511474609375;
                float param_61 = 0.800000011920928955078125;
                float param_62 = ph;
                c = (tint * pick4f(param_58, param_59, param_60, param_61, param_62)) * ((lc.y < 3.0) ? 1.08000004291534423828125 : 0.939999997615814208984375);
            }
        }
    }
    float lift = fast::clamp(near + (0.699999988079071044921875 * wave), 0.0, 1.0);
    float cr = mix(0.20000000298023223876953125, 0.439999997615814208984375, lift);
    float2 b = (abs(f) - float2(mix(0.5, 0.4550000131130218505859375, lift))) + float2(cr);
    float d = length(fast::max(b, float2(0.0))) - cr;
    float tile = 1.0 - smoothstep(-0.100000001490116119384765625, 0.0199999995529651641845703125, d);
    float2 param_63 = tile_id + float2(3.0);
    float spark = step(0.89999997615814208984375, h21(param_63)) * near;
    c = mix(c, mix(c, mix(sun, u.b.xyz, float3(u.b.w)), float3(0.449999988079071044921875)), float3(fast::clamp((0.4199999868869781494140625 * lift) + (0.449999988079071044921875 * spark), 0.0, 1.0)));
    c *= mix(mix(0.86000001430511474609375, 0.60000002384185791015625, lift), 1.0 + (0.100000001490116119384765625 * lift), tile);
    c += ((float3(0.300000011920928955078125) + c) * (((0.02999999932944774627685546875 + (0.100000001490116119384765625 * lift)) * smoothstep(0.100000001490116119384765625, -0.5, f.y)) * tile));
    return c;
}

static inline __attribute__((always_inline))
float4 effect(thread const float2& p, constant SceneParams& u, constant EffectBuiltins& _1285)
{
    float2 sz = fast::max(_1285.zr_size, float2(1.0));
    float _1294;
    if (u.a.x >= 0.0)
    {
        _1294 = u.a.x;
    }
    else
    {
        _1294 = _1285.zr_time;
    }
    float t = _1294;
    float ph = fast::clamp(u.a.y, 0.0, 3.0);
    float rv = fast::clamp(u.a.w, 0.0, 1.0);
    rv = 1.0 - powr(1.0 - rv, 3.0);
    float rec = fast::clamp(u.d.z, 0.0, 1.0);
    Hand hand;
    hand.at = u.c.xy;
    hand.on = u.c.z * mix(1.0, 0.2199999988079071044921875, rec);
    hand.stir = u.c.w;
    hand.lean = (((u.c.xy / sz) * 2.0) - float2(1.0)) * hand.on;
    float2 param = p;
    float2 param_1 = sz;
    float param_2 = ph;
    float param_3 = t;
    Hand param_4 = hand;
    float param_5 = rv;
    float3 col = pixels(param, param_1, param_2, param_3, param_4, param_5, u);
    float3 param_6 = float3(0.60000002384185791015625, 0.680000007152557373046875, 0.86000001430511474609375);
    float3 param_7 = float3(0.7200000286102294921875, 0.579999983310699462890625, 0.560000002384185791015625);
    float3 param_8 = float3(0.439999997615814208984375, 0.2800000011920928955078125, 0.439999997615814208984375);
    float3 param_9 = float3(0.0419999994337558746337890625, 0.046999998390674591064453125, 0.10999999940395355224609375);
    float param_10 = ph;
    float3 calm = pick4(param_6, param_7, param_8, param_9, param_10);
    col = mix(col, calm, float3(0.4199999868869781494140625 * rec));
    float2 uv = p / sz;
    float vig = 1.0 - (0.20000000298023223876953125 * smoothstep(0.449999988079071044921875, 1.0499999523162841796875, length((uv - float2(0.5)) * float2(1.0, 0.89999997615814208984375)) * 1.25));
    col *= vig;
    col *= mix(0.0, 1.0, smoothstep(0.0, 0.3499999940395355224609375, fast::clamp(u.a.w, 0.0, 1.0)));
    float2 param_11 = (p * _1285.zr_scale) + float2(fract(t));
    col += float3((h21(param_11) - 0.5) * u.d.y);
    return float4(fast::clamp(col, float3(0.0), float3(1.0)), 1.0);
}

fragment effect_onboarding_scene_out effect_onboarding_scene(effect_onboarding_scene_in in [[stage_in]], constant EffectBuiltins& _1285 [[buffer(0)]], constant SceneParams& u [[buffer(1)]])
{
    effect_onboarding_scene_out out = {};
    float2 param = in.zr_local;
    out.zr_color = effect(param, u, _1285);
    return out;
}
