#pragma clang diagnostic ignored "-Wmissing-prototypes"
#pragma clang diagnostic ignored "-Wmissing-braces"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

constant bool kCont_tmp [[function_constant(0)]];
constant bool kCont = is_function_constant_defined(kCont_tmp) ? kCont_tmp : true;
constant bool kFillExt_tmp [[function_constant(1)]];
constant bool kFillExt = is_function_constant_defined(kFillExt_tmp) ? kFillExt_tmp : true;
constant bool kBorder_tmp [[function_constant(2)]];
constant bool kBorder = is_function_constant_defined(kBorder_tmp) ? kBorder_tmp : true;
constant bool kShadow_tmp [[function_constant(3)]];
constant bool kShadow = is_function_constant_defined(kShadow_tmp) ? kShadow_tmp : true;
constant bool kGlyph_tmp [[function_constant(4)]];
constant bool kGlyph = is_function_constant_defined(kGlyph_tmp) ? kGlyph_tmp : true;
constant bool kClip_tmp [[function_constant(5)]];
constant bool kClip = is_function_constant_defined(kClip_tmp) ? kClip_tmp : true;
constant bool kImage_tmp [[function_constant(6)]];
constant bool kImage = is_function_constant_defined(kImage_tmp) ? kImage_tmp : true;

// shaders/out/render.vert.metal
namespace zr_vs {


struct Inst
{
    float4 rect;
    float4 radii;
    float4 color;
    float kind;
    float extra;
    uint border;
    uint clip;
};

struct Inst_1
{
    float4 rect;
    float4 radii;
    float4 color;
    float kind;
    float extra;
    uint border;
    uint clip;
};

struct Instances
{
    Inst_1 insts[1];
};

struct RenderPush
{
    float2 frame;
    float2 target_origin;
};

struct Push
{
    RenderPush push;
};

struct InstWords
{
    uint inst_words[1];
};

struct vs_out
{
    float2 v_p [[user(locn0)]];
    float2 v_tex [[user(locn1)]];
    uint v_inst [[user(locn2)]];
    float4 gl_Position [[position]];
};

}
vertex zr_vs::vs_out vs(const device zr_vs::Instances& _27 [[buffer(0)]], constant zr_vs::Push& _169 [[buffer(1)]], uint gl_InstanceIndex [[instance_id]], uint gl_VertexIndex [[vertex_id]])
{
    using namespace zr_vs;
    vs_out out = {};
    uint iid = uint(int(gl_InstanceIndex));
    uint vid = uint(int(gl_VertexIndex));
    Inst i;
    i.rect = _27.insts[iid].rect;
    i.radii = _27.insts[iid].radii;
    i.color = _27.insts[iid].color;
    i.kind = _27.insts[iid].kind;
    i.extra = _27.insts[iid].extra;
    i.border = _27.insts[iid].border;
    i.clip = _27.insts[iid].clip;
    out.v_inst = iid;
    bool _62 = i.kind > 3.5;
    bool _69;
    if (_62)
    {
        _69 = i.kind < 5.5;
    }
    else
    {
        _69 = _62;
    }
    if (_69)
    {
        out.gl_Position = float4(0.0, 0.0, 2.0, 1.0);
        out.v_p = float2(0.0);
        out.v_tex = float2(0.0);
        out.gl_Position.y = -(out.gl_Position.y);    // Invert Y-axis for Metal
        return out;
    }
    float2 corner = float2(float(vid & 1u), float(vid >> 1u));
    float _103;
    if (i.kind < 0.5)
    {
        _103 = 1.0;
    }
    else
    {
        float _111;
        if (i.kind < 1.5)
        {
            _111 = (3.0 * i.extra) + 1.0;
        }
        else
        {
            _111 = 0.0;
        }
        _103 = _111;
    }
    float e = _103;
    if ((i.clip & 1073741824u) != 0u)
    {
        e = ((device float*)&_27.insts[(i.clip & 1073741823u) - 1u].color)[1u];
    }
    float4 r = float4(i.rect.xy - float2(e), i.rect.zw + float2(2.0 * e));
    float2 p = r.xy + (corner * r.zw);
    float2 frame = _169.push.frame;
    float2 origin = _169.push.target_origin;
    out.gl_Position = float4((((p - origin) / frame) * 2.0) - float2(1.0), 0.0, 1.0);
    if ((i.clip & 1073741824u) != 0u)
    {
        uint _198 = (i.clip & 1073741823u) - 1u;
        Inst m;
        m.rect = _27.insts[_198].rect;
        m.radii = _27.insts[_198].radii;
        m.color = _27.insts[_198].color;
        m.kind = _27.insts[_198].kind;
        m.extra = _27.insts[_198].extra;
        m.border = _27.insts[_198].border;
        m.clip = _27.insts[_198].clip;
        float3 q = float3(dot(m.rect.xyz, float3(p, 1.0)), dot(float3(m.rect.w, m.radii.xy), float3(p, 1.0)), dot(float3(m.radii.zw, m.color.x), float3(p, 1.0)));
        out.gl_Position = float4((((q.xy - (origin * q.z)) / frame) * 2.0) - float2(q.z), 0.0, q.z);
    }
    out.v_p = p;
    out.v_tex = float2(0.0);
    if (i.kind > 5.5)
    {
        float4 uvr = _27.insts[iid + 1u].rect;
        out.v_tex = uvr.xy + (((p - i.rect.xy) / i.rect.zw) * (uvr.zw - uvr.xy));
    }
    out.gl_Position.y = -(out.gl_Position.y);    // Invert Y-axis for Metal
    return out;
}


// shaders/out/render.frag.metal
namespace zr_ps {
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
struct ContCorner
{
    float r;
    float e;
    float eff;
    float cx;
    float cy;
};
struct Inst
{
    float4 rect;
    float4 radii;
    float4 color;
    float kind;
    float extra;
    uint border;
    uint clip;
};
struct GlyphTap
{
    uint2 t00;
    uint2 t11;
    float2 f;
};
struct Inst_1
{
    float4 rect;
    float4 radii;
    float4 color;
    float kind;
    float extra;
    uint border;
    uint clip;
};
struct Instances
{
    Inst_1 insts[1];
};
struct RenderPush
{
    float2 frame;
    float2 target_origin;
};
struct Push
{
    RenderPush push;
};
struct InstWords
{
    uint inst_words[1];
};
constant bool _7028 = (!kBorder);
constant bool _7267 = (!kGlyph);
struct ps_out
{
    float4 outColor [[color(0)]];
};
struct ps_in
{
    float2 v_p [[user(locn0)]];
    float2 v_tex [[user(locn1)]];
    uint v_inst [[user(locn2)]];
};
static
bool ownShape(Inst i)
{
    if (i.kind > 5.5)
    {
        bool _6686;
        if (kImage)
        {
            _6686 = (i.border & 8u) == 0u;
        }
        else
        {
            _6686 = kImage;
        }
        return _6686;
    }
    bool _6690 = i.kind < 0.5;
    bool _6716;
    if (!_6690)
    {
        bool _6700;
        if (kShadow)
        {
            _6700 = i.kind < 1.5;
        }
        else
        {
            _6700 = kShadow;
        }
        bool _6715;
        if (_6700)
        {
            bool _6705 = i.extra <= 0.0;
            bool _6714;
            if (!_6705)
            {
                _6714 = (i.clip & 2147483648u) != 0u;
            }
            else
            {
                _6714 = _6705;
            }
            _6715 = _6714;
        }
        else
        {
            _6715 = _6700;
        }
        _6716 = _6715;
    }
    else
    {
        _6716 = _6690;
    }
    return _6716;
}
static inline __attribute__((always_inline))
float2 sat(float2 x)
{
    return clamp(x, float2(0.0), float2(1.0));
}
static
float areaCoverage(float2 p, float4 rect, bool projected)
{
    if (!projected)
    {
        float2 param = min(rect.xy + rect.zw, p + float2(0.5)) - max(rect.xy, p - float2(0.5));
        float2 c = sat(param);
        return c.x * c.y;
    }
    float2 footprint = max(fwidth(p), float2(9.9999999747524270787835121154785e-07));
    float2 param_1 = (min(rect.xy + rect.zw, p + (footprint * 0.5)) - max(rect.xy, p - (footprint * 0.5))) / footprint;
    float2 c_1 = sat(param_1);
    return c_1.x * c_1.y;
}
static inline __attribute__((always_inline))
float sat(float x)
{
    return clamp(x, 0.0, 1.0);
}
static
ContCorner contCorner(float r, float rh, float rv, float w, float h)
{
    ContCorner c;
    c.r = r;
    c.e = 1.52866494655609130859375 * r;
    float param = (1.52866494655609130859375 - (w / max(r + rh, 9.9999999747524270787835121154785e-07))) / 0.52866494655609130859375;
    c.cx = sat(param);
    float param_1 = (1.52866494655609130859375 - (h / max(r + rv, 9.9999999747524270787835121154785e-07))) / 0.52866494655609130859375;
    c.cy = sat(param_1);
    c.eff = c.e + ((r - c.e) * max(c.cx, c.cy));
    return c;
}
static inline __attribute__((always_inline))
float contDist(ContCorner c, float u, float v)
{
    float2 a = max(float2(1.0) - (float2(u, v) / float2(c.e)), float2(0.0));
    float l = length(a);
    float hi = max(a.x, a.y);
    float _700;
    if (hi > 0.0)
    {
        _700 = min(min(a.x, a.y) / hi, 1.0);
    }
    else
    {
        _700 = 0.0;
    }
    float rho = _700;
    float p = ((((((((-0.9260540008544921875) * rho) + 3.1560099124908447265625) * rho) - 3.6412200927734375) * rho) + 1.26803004741668701171875) * rho) + 0.2685309946537017822265625;
    float f1 = (l + 1.0) - (1.0 / (1.0 - (((rho * rho) * min(l, 1.0)) * p)));
    float f2 = (length(max((a * 1.52866494655609130859375) - float2(0.52866494655609130859375), float2(0.0))) * 0.6541659832000732421875) + 0.3458339869976043701171875;
    float s = (a.y > a.x) ? 1.0 : (-1.0);
    float param = (0.5 - s) + (s * rho);
    float w = sat(param);
    float fx = f1 + ((f2 - f1) * c.cx);
    float fy = f1 + ((f2 - f1) * c.cy);
    return min(max(c.eff - u, c.eff - v), 0.0) + (c.e * ((fx + ((fy - fx) * w)) - 1.0));
}
static
float contValue(float2 p, float4 rect, thread const spvUnsafeArray<ContCorner, 4>& c, thread bool& curved)
{
    float4 d = float4(p - rect.xy, (rect.xy + rect.zw) - p);
    float4 u = d.xzzx;
    float4 v = d.yyww;
    float value = max(max(-d.x, -d.y), max(-d.z, -d.w));
    curved = false;
    for (int i = 0; i < 4; i++)
    {
        bool _1073 = c[i].r > 0.0;
        bool _1083;
        if (_1073)
        {
            _1083 = u[i] < c[i].e;
        }
        else
        {
            _1083 = _1073;
        }
        bool _1093;
        if (_1083)
        {
            _1093 = v[i] < c[i].e;
        }
        else
        {
            _1093 = _1083;
        }
        if (_1093)
        {
            ContCorner param = c[i];
            float param_1 = u[i];
            float param_2 = v[i];
            value = max(value, contDist(param, param_1, param_2));
            curved = true;
        }
    }
    return value;
}
static
float coverage(float d, bool projected)
{
    float _614;
    if (projected)
    {
        _614 = max(fwidth(d), 9.9999999747524270787835121154785e-07);
    }
    else
    {
        _614 = 1.0;
    }
    float param = 0.5 - (d / _614);
    return sat(param);
}
static
float contCoverage(float2 p, float4 rect, float4 r, bool projected)
{
    float4 d4 = float4(p - rect.xy, (rect.xy + rect.zw) - p);
    float4 er = r * 1.52866494655609130859375;
    uint4 act = (uint4(d4.xzzx < er) & uint4(d4.yyww < er)) & uint4(r > float4(0.0));
    uint cnt = ((act.x + act.y) + act.z) + act.w;
    if (cnt == 0u)
    {
        float2 param = p;
        float4 param_1 = rect;
        bool param_2 = projected;
        return areaCoverage(param, param_1, param_2);
    }
    if ((!projected) && (cnt == 1u))
    {
        uint4 near = (uint4(d4.xzzx < (er + float4(0.125))) & uint4(d4.yyww < (er + float4(0.125)))) & uint4(r > float4(0.0));
        if ((((near.x + near.y) + near.z) + near.w) == 1u)
        {
            ContCorner c;
            float uk;
            float vk;
            float sx;
            float sy;
            if (act.x != 0u)
            {
                float param_3 = r.x;
                float param_4 = r.y;
                float param_5 = r.w;
                float param_6 = rect.z;
                float param_7 = rect.w;
                c = contCorner(param_3, param_4, param_5, param_6, param_7);
                uk = d4.x;
                vk = d4.y;
                sx = 1.0;
                sy = 1.0;
            }
            else
            {
                if (act.y != 0u)
                {
                    float param_8 = r.y;
                    float param_9 = r.x;
                    float param_10 = r.z;
                    float param_11 = rect.z;
                    float param_12 = rect.w;
                    c = contCorner(param_8, param_9, param_10, param_11, param_12);
                    uk = d4.z;
                    vk = d4.y;
                    sx = -1.0;
                    sy = 1.0;
                }
                else
                {
                    if (act.z != 0u)
                    {
                        float param_13 = r.z;
                        float param_14 = r.w;
                        float param_15 = r.y;
                        float param_16 = rect.z;
                        float param_17 = rect.w;
                        c = contCorner(param_13, param_14, param_15, param_16, param_17);
                        uk = d4.z;
                        vk = d4.w;
                        sx = -1.0;
                        sy = -1.0;
                    }
                    else
                    {
                        float param_18 = r.w;
                        float param_19 = r.z;
                        float param_20 = r.x;
                        float param_21 = rect.z;
                        float param_22 = rect.w;
                        c = contCorner(param_18, param_19, param_20, param_21, param_22);
                        uk = d4.x;
                        vk = d4.w;
                        sx = 1.0;
                        sy = -1.0;
                    }
                }
            }
            float edge = max(max(-d4.x, -d4.y), max(-d4.z, -d4.w));
            ContCorner param_23 = c;
            float param_24 = uk;
            float param_25 = vk;
            float d = max(edge, contDist(param_23, param_24, param_25));
            if (abs(d) > 2.0)
            {
                return float(d < 0.0);
            }
            float u1 = uk + (sx * 0.0625);
            float edgeX = max(max(-(d4.x + 0.0625), -d4.y), max(-(d4.z - 0.0625), -d4.w));
            bool _1387 = u1 < c.e;
            bool _1394;
            if (_1387)
            {
                _1394 = vk < c.e;
            }
            else
            {
                _1394 = _1387;
            }
            float _1395;
            if (_1394)
            {
                ContCorner param_26 = c;
                float param_27 = u1;
                float param_28 = vk;
                _1395 = max(edgeX, contDist(param_26, param_27, param_28));
            }
            else
            {
                _1395 = edgeX;
            }
            float dx = _1395;
            float v1 = vk + (sy * 0.0625);
            float edgeY = max(max(-d4.x, -(d4.y + 0.0625)), max(-d4.z, -(d4.w - 0.0625)));
            bool _1437 = uk < c.e;
            bool _1444;
            if (_1437)
            {
                _1444 = v1 < c.e;
            }
            else
            {
                _1444 = _1437;
            }
            float _1445;
            if (_1444)
            {
                ContCorner param_29 = c;
                float param_30 = uk;
                float param_31 = v1;
                _1445 = max(edgeY, contDist(param_29, param_30, param_31));
            }
            else
            {
                _1445 = edgeY;
            }
            float dy = _1445;
            float param_32 = 0.5 - ((d * 0.0625) / max(abs(dx - d) + abs(dy - d), 9.9999999747524270787835121154785e-07));
            return sat(param_32);
        }
    }
    float param_33 = r.x;
    float param_34 = r.y;
    float param_35 = r.w;
    float param_36 = rect.z;
    float param_37 = rect.w;
    float param_38 = r.y;
    float param_39 = r.x;
    float param_40 = r.z;
    float param_41 = rect.z;
    float param_42 = rect.w;
    float param_43 = r.z;
    float param_44 = r.w;
    float param_45 = r.y;
    float param_46 = rect.z;
    float param_47 = rect.w;
    float param_48 = r.w;
    float param_49 = r.z;
    float param_50 = r.x;
    float param_51 = rect.z;
    float param_52 = rect.w;
    spvUnsafeArray<ContCorner, 4> _1542 = spvUnsafeArray<ContCorner, 4>({ contCorner(param_33, param_34, param_35, param_36, param_37), contCorner(param_38, param_39, param_40, param_41, param_42), contCorner(param_43, param_44, param_45, param_46, param_47), contCorner(param_48, param_49, param_50, param_51, param_52) });
    spvUnsafeArray<ContCorner, 4> c_1 = _1542;
    float2 param_53 = p;
    float4 param_54 = rect;
    spvUnsafeArray<ContCorner, 4> param_55 = c_1;
    bool param_56;
    float _1552 = contValue(param_53, param_54, param_55, param_56);
    bool curved = param_56;
    float d_1 = _1552;
    if (!curved)
    {
        float2 param_57 = p;
        float4 param_58 = rect;
        bool param_59 = projected;
        return areaCoverage(param_57, param_58, param_59);
    }
    if (projected)
    {
        float param_60 = d_1;
        bool param_61 = true;
        return coverage(param_60, param_61);
    }
    if (abs(d_1) > 2.0)
    {
        return float(d_1 < 0.0);
    }
    float2 param_62 = p + float2(0.0625, 0.0);
    float4 param_63 = rect;
    spvUnsafeArray<ContCorner, 4> param_64 = c_1;
    bool param_65;
    float _1594 = contValue(param_62, param_63, param_64, param_65);
    bool ignored = param_65;
    float dx_1 = _1594;
    float2 param_66 = p + float2(0.0, 0.0625);
    float4 param_67 = rect;
    spvUnsafeArray<ContCorner, 4> param_68 = c_1;
    bool param_69;
    float _1606 = contValue(param_66, param_67, param_68, param_69);
    ignored = param_69;
    float dy_1 = _1606;
    float param_70 = 0.5 - ((d_1 * 0.0625) / max(abs(dx_1 - d_1) + abs(dy_1 - d_1), 9.9999999747524270787835121154785e-07));
    return sat(param_70);
}
static
float sdRoundRect(float2 p, float4 rect, float4 radii)
{
    float2 h = rect.zw * 0.5;
    float2 q = (p - rect.xy) - h;
    float _560;
    if (q.x < 0.0)
    {
        float _566;
        if (q.y < 0.0)
        {
            _566 = radii.x;
        }
        else
        {
            _566 = radii.w;
        }
        _560 = _566;
    }
    else
    {
        float _579;
        if (q.y < 0.0)
        {
            _579 = radii.y;
        }
        else
        {
            _579 = radii.z;
        }
        _560 = _579;
    }
    float r = _560;
    float2 a = (abs(q) - h) + float2(r);
    return (length(max(a, float2(0.0))) + min(max(a.x, a.y), 0.0)) - r;
}
static
float rectCoverage(float2 p, float4 rect, float4 radii, bool projected)
{
    bool _1632;
    if (kCont)
    {
        _1632 = any(radii < float4(0.0));
    }
    else
    {
        _1632 = kCont;
    }
    if (_1632)
    {
        float2 param = p;
        float4 param_1 = rect;
        float4 param_2 = -radii;
        bool param_3 = projected;
        return contCoverage(param, param_1, param_2, param_3);
    }
    float2 q = (p - rect.xy) - (rect.zw * 0.5);
    float _1659;
    if (q.x < 0.0)
    {
        float _1665;
        if (q.y < 0.0)
        {
            _1665 = radii.x;
        }
        else
        {
            _1665 = radii.w;
        }
        _1659 = _1665;
    }
    else
    {
        float _1678;
        if (q.y < 0.0)
        {
            _1678 = radii.y;
        }
        else
        {
            _1678 = radii.z;
        }
        _1659 = _1678;
    }
    float r = _1659;
    if (r > 0.0)
    {
        float2 param_4 = p;
        float4 param_5 = rect;
        float4 param_6 = radii;
        float param_7 = sdRoundRect(param_4, param_5, param_6);
        bool param_8 = projected;
        return coverage(param_7, param_8);
    }
    float2 param_9 = p;
    float4 param_10 = rect;
    bool param_11 = projected;
    return areaCoverage(param_9, param_10, param_11);
}
static
float2 levelSize(uint lod, thread const array<texture2d<float>, 14>& imageLevels)
{
    switch (lod)
    {
        case 0u:
        {
            return float2(int2(imageLevels[0].get_width(), imageLevels[0].get_height()));
        }
        case 1u:
        {
            return float2(int2(imageLevels[1].get_width(), imageLevels[1].get_height()));
        }
        case 2u:
        {
            return float2(int2(imageLevels[2].get_width(), imageLevels[2].get_height()));
        }
        case 3u:
        {
            return float2(int2(imageLevels[3].get_width(), imageLevels[3].get_height()));
        }
        case 4u:
        {
            return float2(int2(imageLevels[4].get_width(), imageLevels[4].get_height()));
        }
        case 5u:
        {
            return float2(int2(imageLevels[5].get_width(), imageLevels[5].get_height()));
        }
        case 6u:
        {
            return float2(int2(imageLevels[6].get_width(), imageLevels[6].get_height()));
        }
        case 7u:
        {
            return float2(int2(imageLevels[7].get_width(), imageLevels[7].get_height()));
        }
        case 8u:
        {
            return float2(int2(imageLevels[8].get_width(), imageLevels[8].get_height()));
        }
        case 9u:
        {
            return float2(int2(imageLevels[9].get_width(), imageLevels[9].get_height()));
        }
        case 10u:
        {
            return float2(int2(imageLevels[10].get_width(), imageLevels[10].get_height()));
        }
        case 11u:
        {
            return float2(int2(imageLevels[11].get_width(), imageLevels[11].get_height()));
        }
        case 12u:
        {
            return float2(int2(imageLevels[12].get_width(), imageLevels[12].get_height()));
        }
        default:
        {
            return float2(int2(imageLevels[13].get_width(), imageLevels[13].get_height()));
        }
    }
}
static
float4 levelTexel(uint lod, float2 uv, thread const array<texture2d<float>, 14>& imageLevels, sampler imageSampler)
{
    switch (lod)
    {
        case 0u:
        {
            return imageLevels[0].sample(imageSampler, uv, level(0.0));
        }
        case 1u:
        {
            return imageLevels[1].sample(imageSampler, uv, level(0.0));
        }
        case 2u:
        {
            return imageLevels[2].sample(imageSampler, uv, level(0.0));
        }
        case 3u:
        {
            return imageLevels[3].sample(imageSampler, uv, level(0.0));
        }
        case 4u:
        {
            return imageLevels[4].sample(imageSampler, uv, level(0.0));
        }
        case 5u:
        {
            return imageLevels[5].sample(imageSampler, uv, level(0.0));
        }
        case 6u:
        {
            return imageLevels[6].sample(imageSampler, uv, level(0.0));
        }
        case 7u:
        {
            return imageLevels[7].sample(imageSampler, uv, level(0.0));
        }
        case 8u:
        {
            return imageLevels[8].sample(imageSampler, uv, level(0.0));
        }
        case 9u:
        {
            return imageLevels[9].sample(imageSampler, uv, level(0.0));
        }
        case 10u:
        {
            return imageLevels[10].sample(imageSampler, uv, level(0.0));
        }
        case 11u:
        {
            return imageLevels[11].sample(imageSampler, uv, level(0.0));
        }
        case 12u:
        {
            return imageLevels[12].sample(imageSampler, uv, level(0.0));
        }
        default:
        {
            return imageLevels[13].sample(imageSampler, uv, level(0.0));
        }
    }
}
static
float4 centerBitmapColor(float2 uv, float2 size, thread const array<texture2d<float>, 14>& imageLevels, sampler imageSampler, float4 gl_FragCoord, constant Push& _3600)
{
    float2 texel = clamp((uv * size) - float2(0.5), float2(0.0), size - float2(1.0));
    int2 a = int2(floor(texel));
    int2 b = min((a + int2(1)), (int2(size) - int2(1)));
    float4 c00 = imageLevels[0].read(uint2(a), 0);
    float4 c10 = imageLevels[0].read(uint2(int2(b.x, a.y)), 0);
    float4 c01 = imageLevels[0].read(uint2(int2(a.x, b.y)), 0);
    float4 c11 = imageLevels[0].read(uint2(b), 0);
    if (min(min(c00.w, c10.w), min(c01.w, c11.w)) < 1.0)
    {
        uint param = 0u;
        float2 param_1 = uv;
        return levelTexel(param, param_1, imageLevels, imageSampler);
    }
    float2 f = fract(texel);
    float3 rgb = mix(mix(c00.xyz, c10.xyz, float3(f.x)), mix(c01.xyz, c11.xyz, float3(f.x)), float3(f.y));
    int2 p = int2(floor(gl_FragCoord.xy + _3600.push.target_origin));
    int rank = 0;
    for (int bit = 0; bit < 3; bit++)
    {
        rank = ((rank << 2) | ((((p.x ^ p.y) >> bit) & 1) << 1)) | ((p.x >> bit) & 1);
    }
    return float4(floor((rgb * 255.0) + float3((float(rank) + 0.5) / 64.0)) / float3(255.0), 1.0);
}
static inline __attribute__((always_inline))
float4 premul(float4 c)
{
    return float4(c.xyz * c.w, c.w);
}
static
float3 toSRGB(float3 c)
{
    float3 a = abs(c);
    return sign(c) * select((powr(a, float3(0.4166666567325592041015625)) * 1.05499994754791259765625) - float3(0.054999999701976776123046875), a * 12.9200000762939453125, a <= float3(0.003130800090730190277099609375));
}
static
float3 fromOklab(float3 lab)
{
    float3 lms = float3((lab.x + (0.3963377773761749267578125 * lab.y)) + (0.21580375730991363525390625 * lab.z), (lab.x - (0.1055613458156585693359375 * lab.y)) - (0.06385417282581329345703125 * lab.z), (lab.x - (0.089484177529811859130859375 * lab.y)) - (1.2914855480194091796875 * lab.z));
    lms = (lms * lms) * lms;
    float3 param = float3(((4.076741695404052734375 * lms.x) - (3.30771160125732421875 * lms.y)) + (0.2309699356555938720703125 * lms.z), (((-1.26843798160552978515625) * lms.x) + (2.60975742340087890625 * lms.y)) - (0.341319382190704345703125 * lms.z), (((-0.0041960864327847957611083984375) * lms.x) - (0.70341861248016357421875 * lms.y)) + (1.7076146602630615234375 * lms.z));
    return toSRGB(param);
}
static inline __attribute__((always_inline))
float3 sat(float3 x)
{
    return clamp(x, float3(0.0), float3(1.0));
}
static
float4 stopsAt(uint first, int n, float t, bool useOklab, const device Instances& _2508)
{
    if (n <= 0)
    {
        return float4(0.0);
    }
    float4 a = _2508.insts[first].rect;
    float4 ap = _2508.insts[first].radii;
    if (t <= ap.x)
    {
        float4 param = a;
        return premul(param);
    }
    float4 last = _2508.insts[(first + uint(n)) - 1u].rect;
    float4 lastp = _2508.insts[(first + uint(n)) - 1u].radii;
    if (t >= lastp.x)
    {
        float4 param_1 = last;
        return premul(param_1);
    }
    float4 b = last;
    float4 bp = lastp;
    for (int i = 1; i < (n - 1); i++)
    {
        float4 c = _2508.insts[first + uint(i)].rect;
        float4 cp = _2508.insts[first + uint(i)].radii;
        if (t < cp.x)
        {
            b = c;
            bp = cp;
            break;
        }
        a = c;
        ap = cp;
    }
    float param_2 = (t - ap.x) / max(bp.x - ap.x, 9.9999999747524270787835121154785e-07);
    float f = sat(param_2);
    float alpha = mix(a.w, b.w, f);
    if (!useOklab)
    {
        return float4(mix(a.xyz * a.w, b.xyz * b.w, float3(f)), alpha);
    }
    if (alpha <= 0.0)
    {
        return float4(0.0);
    }
    float3 param_3 = mix(ap.yzw * a.w, bp.yzw * b.w, float3(f)) / float3(alpha);
    float3 rgb = fromOklab(param_3);
    float3 param_4 = rgb;
    return float4(sat(param_4) * alpha, alpha);
}
static
float3 toLinear(float3 c)
{
    float3 a = abs(c);
    return sign(c) * select(powr((a + float3(0.054999999701976776123046875)) / float3(1.05499994754791259765625), float3(2.400000095367431640625)), a / float3(12.9200000762939453125), a <= float3(0.040449999272823333740234375));
}
static
float3 cbrt3(float3 v)
{
    return sign(v) * powr(abs(v), float3(0.3333333432674407958984375));
}
static
float3 oklab(float3 srgb)
{
    float3 param = srgb;
    float3 c = toLinear(param);
    float3 param_1 = float3(((0.4122214615345001220703125 * c.x) + (0.536332547664642333984375 * c.y)) + (0.0514459945261478424072265625 * c.z), ((0.21190349757671356201171875 * c.x) + (0.680699527263641357421875 * c.y)) + (0.10739696025848388671875 * c.z), ((0.0883024632930755615234375 * c.x) + (0.28171885013580322265625 * c.y)) + (0.629978716373443603515625 * c.z));
    float3 lms = cbrt3(param_1);
    return float3(((0.2104542553424835205078125 * lms.x) + (0.793617784976959228515625 * lms.y)) - (0.004072046838700771331787109375 * lms.z), ((1.9779984951019287109375 * lms.x) - (2.428592205047607421875 * lms.y)) + (0.4505937099456787109375 * lms.z), ((0.025904037058353424072265625 * lms.x) + (0.782771766185760498046875 * lms.y)) - (0.8086757659912109375 * lms.z));
}
static
float4 paint(float2 p, float mode, float4 rect, float4 c1, float4 c2, float4 g, uint stops, int n, bool projected, const device Instances& _2508)
{
    if (mode < 0.5)
    {
        float4 param = c1;
        return premul(param);
    }
    if (mode > 3.5)
    {
        float t;
        if (mode < 5.5)
        {
            float2 d = g.zw - g.xy;
            t = dot(p - g.xy, d) / max(dot(d, d), 9.9999997473787516355514526367188e-05);
        }
        else
        {
            float2 d_1 = p - g.xy;
            t = (precise::atan2(d_1.x, -d_1.y) - g.z) * 0.15915493667125701904296875;
            t -= floor(t);
        }
        uint param_1 = stops;
        int param_2 = n;
        float param_3 = t;
        bool param_4 = ((mode > 4.5) && (mode < 5.5)) || (mode > 6.5);
        return stopsAt(param_1, param_2, param_3, param_4, _2508);
    }
    if (mode < 2.5)
    {
        float2 d_2 = g.zw - g.xy;
        float param_5 = dot(p - g.xy, d_2) / max(dot(d_2, d_2), 9.9999997473787516355514526367188e-05);
        float t_1 = sat(param_5);
        float a = mix(c1.w, c2.w, t_1);
        if (mode < 1.5)
        {
            return float4(mix(c1.xyz * c1.w, c2.xyz * c2.w, float3(t_1)), a);
        }
        float3 param_6 = c1.xyz;
        float3 param_7 = c2.xyz;
        float3 lab = mix(oklab(param_6) * c1.w, oklab(param_7) * c2.w, float3(t_1));
        if (a <= 0.0)
        {
            return float4(0.0);
        }
        float3 param_8 = lab / float3(a);
        float3 rgb = fromOklab(param_8);
        float3 param_9 = rgb;
        return float4(sat(param_9) * a, a);
    }
    float s = dot(p - rect.xy, g.xy);
    float phase = s - (g.w * floor(s / g.w));
    float param_10 = min(max(-phase, phase - g.z), g.w - phase);
    bool param_11 = projected;
    float cov = coverage(param_10, param_11);
    float4 param_12 = c1;
    float4 param_13 = c2;
    return (premul(param_12) * cov) + (premul(param_13) * (1.0 - cov));
}
static
bool clippedBitmapTie(float2 p, float2 a, float2 b, float2 span, bool right, bool inside)
{
    bool _3659 = a.x == b.x;
    bool _3668;
    if (!_3659)
    {
        _3668 = a.y == b.y;
    }
    else
    {
        _3668 = _3659;
    }
    if (_3668)
    {
        return inside;
    }
    float2 xs = clamp(float2(a.x, b.x), float2(span.x), float2(span.y));
    bool _3690 = xs.x == xs.y;
    bool _3703;
    if (!_3690)
    {
        _3703 = all(xs == float2(a.x, b.x));
    }
    else
    {
        _3703 = _3690;
    }
    if (_3703)
    {
        return inside;
    }
    float2 ys = float2(a.y, b.y) + ((xs - float2(a.x, b.x)) * ((b.y - a.y) / (b.x - a.x)));
    float2 _3740;
    if (a.y < b.y)
    {
        _3740 = float2(xs.x, ys.x);
    }
    else
    {
        _3740 = float2(xs.y, ys.y);
    }
    float2 start = trunc(_3740 * 64.0);
    float2 _3763;
    if (a.y < b.y)
    {
        _3763 = float2(xs.y, ys.y);
    }
    else
    {
        _3763 = float2(xs.x, ys.x);
    }
    float2 end = trunc(_3763 * 64.0);
    if (end.y <= start.y)
    {
        return inside;
    }
    float first = floor((start.y + 32.0) / 64.0) + 0.5;
    float stepX = trunc(((end.x - start.x) * 65536.0) / (end.y - start.y));
    float offset = (start.x - (64.0 * p.x)) + floor((stepX * ((64.0 * first) - start.y)) / 65536.0);
    float delta = (offset * 1024.0) + (stepX * (p.y - first));
    bool _3841;
    if (right)
    {
        _3841 = delta >= 0.0;
    }
    else
    {
        _3841 = delta < 0.0;
    }
    return _3841;
}
static
float4 shadeImage(Inst i, float own, thread float& cov, const device Instances& _2508, thread const array<texture2d<float>, 14>& imageLevels, sampler imageSampler, thread float4& gl_FragCoord, constant Push& _3600, uint v_inst, float2 v_tex, float2 v_p)
{
    float4 uvr = _2508.insts[v_inst + 1u].rect;
    float2 uv = v_tex;
    uint lod = min(uint(i.extra), 13u);
    uint param = lod;
    float2 size = levelSize(param, imageLevels);
    float2 lo = min(uvr.xy, uvr.zw);
    float2 hi = max(uvr.xy, uvr.zw);
    if ((i.border & 1u) != 0u)
    {
        float2 dtex = fwidth(uv);
        float2 tc = (uv * size) - float2(0.5);
        float2 f0 = floor(tc);
        float2 param_1 = (((tc - f0) - float2(0.5)) / clamp(dtex * size, float2(9.9999997473787516355514526367188e-06), float2(1.0))) + float2(0.5);
        float2 f = sat(param_1);
        uv = ((f0 + f) + float2(0.5)) / size;
    }
    uv = clamp(uv, lo + (float2(0.5) / size), hi - (float2(0.5) / size));
    float4 _3948;
    if ((i.border == 8u) && (lod == 0u))
    {
        float2 param_2 = uv;
        float2 param_3 = size;
        _3948 = centerBitmapColor(param_2, param_3, imageLevels, imageSampler, gl_FragCoord, _3600);
    }
    else
    {
        uint param_4 = lod;
        float2 param_5 = uv;
        _3948 = levelTexel(param_4, param_5, imageLevels, imageSampler);
    }
    float4 c = _3948;
    bool projected = (i.clip & 1073741824u) != 0u;
    if ((i.border & 4u) != 0u)
    {
        c = float4(0.0, 0.0, 0.0, c.x);
    }
    if ((i.border & 2u) != 0u)
    {
        uint _3986 = v_inst + 1u;
        Inst e;
        e.rect = _2508.insts[_3986].rect;
        e.radii = _2508.insts[_3986].radii;
        e.color = _2508.insts[_3986].color;
        e.kind = _2508.insts[_3986].kind;
        e.extra = _2508.insts[_3986].extra;
        e.border = _2508.insts[_3986].border;
        e.clip = _2508.insts[_3986].clip;
        bool _4006 = e.extra > 0.5;
        bool _4012;
        if (_4006)
        {
            _4012 = e.extra != 3.0;
        }
        else
        {
            _4012 = _4006;
        }
        if (_4012)
        {
            bool atop = (e.border & 1u) != 0u;
            float4 _4023;
            if (atop)
            {
                _4023 = _2508.insts[v_inst + 2u].rect;
            }
            else
            {
                _4023 = i.color;
            }
            float2 param_6 = v_p;
            float param_7 = e.extra;
            float4 param_8 = i.rect;
            float4 param_9 = _4023;
            float4 param_10 = e.color;
            float4 param_11 = e.radii;
            uint param_12 = v_inst + 3u;
            int param_13 = int(e.border >> uint(8));
            bool param_14 = projected;
            float4 g = paint(param_6, param_7, param_8, param_9, param_10, param_11, param_12, param_13, param_14, _2508);
            float4 param_15 = i.color;
            float4 ink = premul(param_15);
            float4 _4066;
            if (atop)
            {
                _4066 = float4((g.xyz * ink.w) + (ink.xyz * (1.0 - g.w)), ink.w);
            }
            else
            {
                _4066 = g;
            }
            c = _4066 * c.w;
        }
        else
        {
            c = float4((i.color.xyz * i.color.w) * c.w, i.color.w * c.w);
        }
    }
    else
    {
        c *= i.color.w;
    }
    if ((i.border & 8u) != 0u)
    {
        cov = 1.0;
        if (projected)
        {
            uint _4131 = (i.clip & 1073741823u) - 1u;
            Inst m;
            m.rect = _2508.insts[_4131].rect;
            m.radii = _2508.insts[_4131].radii;
            m.color = _2508.insts[_4131].color;
            m.kind = _2508.insts[_4131].kind;
            m.extra = _2508.insts[_4131].extra;
            m.border = _2508.insts[_4131].border;
            m.clip = _2508.insts[_4131].clip;
            bool _4152 = all(m.radii.zw == float2(0.0));
            bool _4158;
            if (_4152)
            {
                _4158 = m.color.x == 1.0;
            }
            else
            {
                _4158 = _4152;
            }
            if (_4158)
            {
                float2 x = float2(m.rect.x, m.rect.w);
                float2 y = float2(m.rect.y, m.radii.x);
                float2 center = floor(gl_FragCoord.xy + _3600.push.target_origin) + float2(0.5);
                float2 translation = float2(m.rect.z, m.radii.y);
                float2 p = center - translation;
                float det = (x.x * y.y) - (x.y * y.x);
                float2 q = float2((p.x * y.y) - (p.y * y.x), (x.x * p.y) - (x.y * p.x)) * sign(det);
                float2 low = i.rect.xy * abs(det);
                float2 high = (i.rect.xy + i.rect.zw) * abs(det);
                bool _4253 = all(q >= low);
                bool _4260;
                if (_4253)
                {
                    _4260 = all(q < high);
                }
                else
                {
                    _4260 = _4253;
                }
                bool inside = _4260;
                if (m.color.z < m.color.w)
                {
                    float2 origin = (translation + (x * i.rect.x)) + (y * i.rect.y);
                    bool _4284 = q.y == low.y;
                    bool _4293;
                    if (!_4284)
                    {
                        _4293 = q.y == high.y;
                    }
                    else
                    {
                        _4293 = _4284;
                    }
                    bool _4301;
                    if (_4293)
                    {
                        _4301 = q.x > low.x;
                    }
                    else
                    {
                        _4301 = _4293;
                    }
                    bool _4309;
                    if (_4301)
                    {
                        _4309 = q.x < high.x;
                    }
                    else
                    {
                        _4309 = _4301;
                    }
                    if (_4309)
                    {
                        float _4319;
                        if (q.y == low.y)
                        {
                            _4319 = 0.0;
                        }
                        else
                        {
                            _4319 = i.rect.w;
                        }
                        float2 a = origin + (y * _4319);
                        float2 param_16 = center;
                        float2 param_17 = a;
                        float2 param_18 = a + (x * i.rect.z);
                        float2 param_19 = m.color.zw;
                        bool param_20 = ((x.y * det) > 0.0) == inside;
                        bool param_21 = inside;
                        inside = clippedBitmapTie(param_16, param_17, param_18, param_19, param_20, param_21);
                    }
                    else
                    {
                        bool _4360 = q.x == low.x;
                        bool _4369;
                        if (!_4360)
                        {
                            _4369 = q.x == high.x;
                        }
                        else
                        {
                            _4369 = _4360;
                        }
                        bool _4377;
                        if (_4369)
                        {
                            _4377 = q.y > low.y;
                        }
                        else
                        {
                            _4377 = _4369;
                        }
                        bool _4385;
                        if (_4377)
                        {
                            _4385 = q.y < high.y;
                        }
                        else
                        {
                            _4385 = _4377;
                        }
                        if (_4385)
                        {
                            float _4395;
                            if (q.x == low.x)
                            {
                                _4395 = 0.0;
                            }
                            else
                            {
                                _4395 = i.rect.z;
                            }
                            float2 a_1 = origin + (x * _4395);
                            float2 param_22 = center;
                            float2 param_23 = a_1;
                            float2 param_24 = a_1 + (y * i.rect.w);
                            float2 param_25 = m.color.zw;
                            bool param_26 = ((y.y * det) < 0.0) == inside;
                            bool param_27 = inside;
                            inside = clippedBitmapTie(param_22, param_23, param_24, param_25, param_26, param_27);
                        }
                    }
                }
                cov = float(inside);
            }
        }
    }
    else
    {
        cov = own;
    }
    return c * cov;
}
static
float4 innerRadii(float4 inner, float4 radii, float4 w)
{
    float4 r = max(abs(radii) - max(float4(w.x, w.x, w.z, w.z), float4(w.w, w.y, w.y, w.w)), float4(0.0));
    float f = 1.0;
    float s = r.x + r.y;
    if ((s > inner.z) && (s > 0.0))
    {
        f = min(f, inner.z / s);
    }
    s = r.w + r.z;
    if ((s > inner.z) && (s > 0.0))
    {
        f = min(f, inner.z / s);
    }
    s = r.x + r.w;
    if ((s > inner.w) && (s > 0.0))
    {
        f = min(f, inner.w / s);
    }
    s = r.y + r.z;
    if ((s > inner.w) && (s > 0.0))
    {
        f = min(f, inner.w / s);
    }
    r = max(r * f, float4(0.0));
    float4 _3264;
    if (any(radii < float4(0.0)))
    {
        _3264 = -r;
    }
    else
    {
        _3264 = r;
    }
    return _3264;
}
static
float2 erf2(float2 x)
{
    float2 s = sign(x);
    float2 a = abs(x);
    x = float2(1.0) + ((float2(0.2783930003643035888671875) + ((float2(0.23038899898529052734375) + ((a * a) * 0.07810799777507781982421875)) * a)) * a);
    x *= x;
    return s - (s / (x * x));
}
static
float contInset(ContCorner c, float v)
{
    bool _818 = v >= c.e;
    bool _825;
    if (!_818)
    {
        _825 = c.r <= 0.0;
    }
    else
    {
        _825 = _818;
    }
    if (_825)
    {
        return 0.0;
    }
    float _834;
    if (v < c.r)
    {
        _834 = c.r - sqrt(v * ((2.0 * c.r) - v));
    }
    else
    {
        _834 = 0.0;
    }
    float lo = _834;
    float hi = c.e - sqrt(v * ((2.0 * c.e) - v));
    ContCorner param = c;
    float param_1 = lo;
    float param_2 = v;
    float dlo = contDist(param, param_1, param_2);
    ContCorner param_3 = c;
    float param_4 = hi;
    float param_5 = v;
    float dhi = contDist(param_3, param_4, param_5);
    if (dlo <= 0.0)
    {
        return lo;
    }
    if (dhi >= 0.0)
    {
        return hi;
    }
    int side = 0;
    for (int n = 0; n < 5; n++)
    {
        float m = ((lo * dhi) - (hi * dlo)) / (dhi - dlo);
        ContCorner param_6 = c;
        float param_7 = m;
        float param_8 = v;
        float dm = contDist(param_6, param_7, param_8);
        if (dm > 0.0)
        {
            lo = m;
            dlo = dm;
            if (side == 1)
            {
                dhi *= 0.5;
            }
            side = 1;
        }
        else
        {
            hi = m;
            dhi = dm;
            if (side == (-1))
            {
                dlo *= 0.5;
            }
            side = -1;
        }
    }
    return ((lo * dhi) - (hi * dlo)) / (dhi - dlo);
}
static
float shadowX(float x, float y, float sigma, float corner, float2 h, bool continuous, ContCorner cc)
{
    float curved;
    if (continuous)
    {
        float v = h.y - abs(y);
        curved = h.x;
        if (v < cc.e)
        {
            float2 param = (float2(x) + float2(-(h.x - cc.e), h.x - cc.e)) * (0.707106769084930419921875 / sigma);
            float2 _1803 = erf2(param);
            float2 lo = float2(0.5) + (_1803 * 0.5);
            float2 param_1 = (float2(x) + float2(-h.x, h.x)) * (0.707106769084930419921875 / sigma);
            float2 _1821 = erf2(param_1);
            float2 hi = float2(0.5) + (_1821 * 0.5);
            if ((lo.y - lo.x) == (hi.y - hi.x))
            {
                return hi.y - hi.x;
            }
            ContCorner param_2 = cc;
            float param_3 = v;
            curved = h.x - contInset(param_2, param_3);
        }
    }
    else
    {
        float delta = min((h.y - corner) - abs(y), 0.0);
        float _1864;
        if (delta < 0.0)
        {
            _1864 = (h.x - corner) + sqrt(max(0.0, (corner * corner) - (delta * delta)));
        }
        else
        {
            _1864 = h.x;
        }
        curved = _1864;
    }
    float2 param_4 = (float2(x) + float2(-curved, curved)) * (0.707106769084930419921875 / sigma);
    float2 _1897 = erf2(param_4);
    float2 integral = float2(0.5) + (_1897 * 0.5);
    return integral.y - integral.x;
}
static
float shadowInset(float _distance, float radius, float neighbor, float opposite, float2 size, bool continuous)
{
    bool _1909 = radius == 0.0;
    bool _1919;
    if (!_1909)
    {
        _1919 = _distance >= (radius * (continuous ? 1.52866494655609130859375 : 1.0));
    }
    else
    {
        _1919 = _1909;
    }
    if (_1919)
    {
        return 0.0;
    }
    float v = max(_distance, 0.0);
    if (continuous)
    {
        float param = radius;
        float param_1 = neighbor;
        float param_2 = opposite;
        float param_3 = size.x;
        float param_4 = size.y;
        ContCorner param_5 = contCorner(param, param_1, param_2, param_3, param_4);
        float param_6 = v;
        return contInset(param_5, param_6);
    }
    return radius - sqrt(v * ((2.0 * radius) - v));
}
static
float asymmetricShadowX(float2 p, float2 h, float4 r, float sigma, bool continuous)
{
    float top = h.y + p.y;
    float bottom = h.y - p.y;
    float param = top;
    float param_1 = r.x;
    float param_2 = r.y;
    float param_3 = r.w;
    float2 param_4 = h * 2.0;
    bool param_5 = continuous;
    float param_6 = bottom;
    float param_7 = r.w;
    float param_8 = r.z;
    float param_9 = r.x;
    float2 param_10 = h * 2.0;
    bool param_11 = continuous;
    float left = max(shadowInset(param, param_1, param_2, param_3, param_4, param_5), shadowInset(param_6, param_7, param_8, param_9, param_10, param_11));
    float param_12 = top;
    float param_13 = r.y;
    float param_14 = r.x;
    float param_15 = r.z;
    float2 param_16 = h * 2.0;
    bool param_17 = continuous;
    float param_18 = bottom;
    float param_19 = r.z;
    float param_20 = r.w;
    float param_21 = r.y;
    float2 param_22 = h * 2.0;
    bool param_23 = continuous;
    float right = max(shadowInset(param_12, param_13, param_14, param_15, param_16, param_17), shadowInset(param_18, param_19, param_20, param_21, param_22, param_23));
    float2 param_24 = (float2(p.x) + float2(right - h.x, h.x - left)) * (0.707106769084930419921875 / sigma);
    float2 _2060 = erf2(param_24);
    float2 integral = float2(0.5) + (_2060 * 0.5);
    return max(0.0, integral.y - integral.x);
}
static
float gaussian(float x, float sigma)
{
    return exp((-(x * x)) / ((2.0 * sigma) * sigma)) / (2.5066282749176025390625 * sigma);
}
static
float boxShadow(float2 p, float4 rect, float sigma, float4 radii)
{
    float2 h = rect.zw * 0.5;
    p -= (rect.xy + h);
    float low = p.y - h.y;
    float high = p.y + h.y;
    float from_ = clamp((-3.0) * sigma, low, high);
    float to = clamp(3.0 * sigma, low, high);
    bool _2110 = from_ >= to;
    bool _2124;
    if (!_2110)
    {
        _2124 = abs(p.x) >= (h.x + (8.5 * sigma));
    }
    else
    {
        _2124 = _2110;
    }
    if (_2124)
    {
        return 0.0;
    }
    float4 r = abs(radii);
    bool same = all(r == r.xxxx);
    bool _2143;
    if (kCont)
    {
        _2143 = any(radii < float4(0.0));
    }
    else
    {
        _2143 = kCont;
    }
    bool continuous = _2143;
    ContCorner _2148;
    if (continuous && same)
    {
        float param = r.x;
        float param_1 = r.x;
        float param_2 = r.x;
        float param_3 = rect.z;
        float param_4 = rect.w;
        _2148 = contCorner(param, param_1, param_2, param_3, param_4);
    }
    else
    {
        _2148 = ContCorner{ 0.0, 0.0, 0.0, 0.0, 0.0 };
    }
    ContCorner cc = _2148;
    float dy = (to - from_) / 4.0;
    float y = from_ + (dy * 0.5);
    float v = 0.0;
    float _2192;
    for (int n = 0; n < 4; n++)
    {
        if (same)
        {
            float param_5 = p.x;
            float param_6 = p.y - y;
            float param_7 = sigma;
            float param_8 = r.x;
            float2 param_9 = h;
            bool param_10 = continuous;
            ContCorner param_11 = cc;
            _2192 = shadowX(param_5, param_6, param_7, param_8, param_9, param_10, param_11);
        }
        else
        {
            float2 param_12 = float2(p.x, p.y - y);
            float2 param_13 = h;
            float4 param_14 = r;
            float param_15 = sigma;
            bool param_16 = continuous;
            _2192 = asymmetricShadowX(param_12, param_13, param_14, param_15, param_16);
        }
        float width = _2192;
        float param_17 = y;
        float param_18 = sigma;
        v += ((width * gaussian(param_17, param_18)) * dy);
        y += dy;
    }
    return v;
}
static
int borderSide(float2 p, float4 rect, float4 w)
{
    float2 q = p - rect.xy;
    float _415;
    if (w.x > 0.0)
    {
        _415 = q.y / w.x;
    }
    else
    {
        _415 = 1000000000.0;
    }
    float dt = _415;
    float _431;
    if (w.y > 0.0)
    {
        _431 = (rect.z - q.x) / w.y;
    }
    else
    {
        _431 = 1000000000.0;
    }
    float dr = _431;
    float _449;
    if (w.z > 0.0)
    {
        _449 = (rect.w - q.y) / w.z;
    }
    else
    {
        _449 = 1000000000.0;
    }
    float db = _449;
    float _466;
    if (w.w > 0.0)
    {
        _466 = q.x / w.w;
    }
    else
    {
        _466 = 1000000000.0;
    }
    float dl = _466;
    if (((dt <= dr) && (dt <= db)) && (dt <= dl))
    {
        return 0;
    }
    if ((dr <= db) && (dr <= dl))
    {
        return 1;
    }
    if (db <= dl)
    {
        return 2;
    }
    return 3;
}
static
float dash(float2 p, float4 rect, float4 w, bool projected)
{
    float2 q = p - rect.xy;
    float2 param = p;
    float4 param_1 = rect;
    float4 param_2 = w;
    int side = borderSide(param, param_1, param_2);
    float s;
    float len;
    float bw;
    if (side == 0)
    {
        s = q.x;
        len = rect.z;
        bw = w.x;
    }
    else
    {
        if (side == 1)
        {
            s = q.y;
            len = rect.w;
            bw = w.y;
        }
        else
        {
            if (side == 2)
            {
                s = rect.z - q.x;
                len = rect.z;
                bw = w.z;
            }
            else
            {
                s = rect.w - q.y;
                len = rect.w;
                bw = w.w;
            }
        }
    }
    float n = max(1.0, floor((((len / (3.0 * bw)) + 1.0) * 0.5) + 0.5));
    float period = 6.0 * bw;
    n += float((n * period) <= len);
    n -= float(((n - 1.0) * period) > len);
    float seg = len / ((2.0 * n) - 1.0);
    float k = floor(s / seg);
    float f = s - (k * seg);
    float edge = min(f, seg - f);
    float _3020;
    if ((k - (2.0 * floor(k * 0.5))) < 0.5)
    {
        _3020 = -edge;
    }
    else
    {
        _3020 = edge;
    }
    float param_3 = _3020;
    bool param_4 = projected;
    return coverage(param_3, param_4);
}
static
float dots(float2 p, float4 rect, float4 w, bool projected)
{
    float2 q = p - rect.xy;
    float2 param = p;
    float4 param_1 = rect;
    float4 param_2 = w;
    int side = borderSide(param, param_1, param_2);
    float s;
    float len;
    float bw;
    float d;
    if (side == 0)
    {
        s = q.x;
        len = rect.z;
        bw = w.x;
        d = q.y;
    }
    else
    {
        if (side == 1)
        {
            s = q.y;
            len = rect.w;
            bw = w.y;
            d = rect.z - q.x;
        }
        else
        {
            if (side == 2)
            {
                s = rect.z - q.x;
                len = rect.z;
                bw = w.z;
                d = rect.w - q.y;
            }
            else
            {
                s = rect.w - q.y;
                len = rect.w;
                bw = w.w;
                d = q.x;
            }
        }
    }
    float n = max(1.0, floor((len / (2.0 * bw)) + 0.5));
    float seg = len / n;
    float f = (s - (seg * floor(s / seg))) - (0.5 * seg);
    float r = 0.5 * bw;
    float param_3 = length(float2(f, d - r)) - r;
    bool param_4 = projected;
    return coverage(param_3, param_4);
}
static
float4 shadeShape(Inst i, float own, bool projected, bool extended, const device Instances& _2508, uint v_inst, float2 v_p)
{
    bool _6725;
    if (kShadow)
    {
        _6725 = i.kind > 0.5;
    }
    else
    {
        _6725 = kShadow;
    }
    bool shadow = _6725;
    bool _6730 = (!shadow) && (!extended);
    bool _6741;
    if (_6730)
    {
        bool _6739;
        if (kBorder)
        {
            _6739 = i.extra > 0.0;
        }
        else
        {
            _6739 = kBorder;
        }
        _6741 = !_6739;
    }
    else
    {
        _6741 = _6730;
    }
    if (_6741)
    {
        float4 param = i.color;
        return premul(param) * own;
    }
    uint row = v_inst + 1u;
    Inst e = i;
    if (extended)
    {
        e.rect = _2508.insts[row].rect;
        e.radii = _2508.insts[row].radii;
        e.color = _2508.insts[row].color;
        e.kind = _2508.insts[row].kind;
        e.extra = _2508.insts[row].extra;
        e.border = _2508.insts[row].border;
        e.clip = _2508.insts[row].clip;
    }
    bool paints = (kFillExt && extended) && (!shadow);
    float4 bw = float4(0.0);
    float4 rect = e.rect;
    float4 radii = e.radii;
    bool _6793 = shadow && extended;
    bool _6799;
    if (_6793)
    {
        _6799 = e.rect.z > 0.0;
    }
    else
    {
        _6799 = _6793;
    }
    bool _6805;
    if (_6799)
    {
        _6805 = e.rect.w > 0.0;
    }
    else
    {
        _6805 = _6799;
    }
    bool has = _6805;
    if (!shadow)
    {
        if (paints)
        {
            bw = e.rect;
        }
        else
        {
            bool _6821;
            if (kBorder)
            {
                _6821 = i.extra > 0.0;
            }
            else
            {
                _6821 = kBorder;
            }
            if (_6821)
            {
                bw = float4(i.extra);
            }
        }
        if (any(bw > float4(0.0)))
        {
            float4 _6833;
            if (paints)
            {
                _6833 = float4(i.rect.xy + bw.wx, (i.rect.zw - bw.yz) - bw.wx);
            }
            else
            {
                _6833 = float4(i.rect.xy + float2(i.extra), i.rect.zw - float2(2.0 * i.extra));
            }
            rect = _6833;
            float4 param_1 = rect;
            float4 param_2 = i.radii;
            float4 param_3 = bw;
            radii = innerRadii(param_1, param_2, param_3);
            bool _6888 = rect.z > 0.0;
            bool _6894;
            if (_6888)
            {
                _6894 = rect.w > 0.0;
            }
            else
            {
                _6894 = _6888;
            }
            has = _6894;
        }
    }
    bool _6902;
    if (shadow)
    {
        _6902 = i.extra > 0.0;
    }
    else
    {
        _6902 = shadow;
    }
    bool blurred = _6902;
    bool _6906 = shadow && extended;
    bool _6912;
    if (_6906)
    {
        _6912 = e.extra > 0.5;
    }
    else
    {
        _6912 = _6906;
    }
    bool inwards = _6912;
    bool _6921;
    if (has)
    {
        _6921 = !(blurred && inwards);
    }
    else
    {
        _6921 = has;
    }
    float _6922;
    if (_6921)
    {
        float2 param_4 = v_p;
        float4 param_5 = rect;
        float4 param_6 = radii;
        bool param_7 = projected;
        _6922 = rectCoverage(param_4, param_5, param_6, param_7);
    }
    else
    {
        _6922 = 0.0;
    }
    float second = _6922;
    if (shadow)
    {
        float cut = 1.0 - second;
        bool _6955;
        if (blurred)
        {
            bool _6946;
            if (inwards)
            {
                _6946 = own <= 0.0;
            }
            else
            {
                _6946 = cut <= 0.0;
            }
            _6955 = _6946;
        }
        else
        {
            _6955 = blurred;
        }
        if (_6955)
        {
            return float4(0.0);
        }
        float fall = 0.0;
        bool _6967;
        if (blurred)
        {
            _6967 = has || (!inwards);
        }
        else
        {
            _6967 = blurred;
        }
        if (_6967)
        {
            float4 _6971;
            if (inwards)
            {
                _6971 = rect;
            }
            else
            {
                _6971 = i.rect;
            }
            float4 _6979;
            if (inwards)
            {
                _6979 = radii;
            }
            else
            {
                _6979 = i.radii;
            }
            float2 param_8 = v_p;
            float4 param_9 = _6971;
            float param_10 = i.extra;
            float4 param_11 = _6979;
            float _6995 = boxShadow(param_8, param_9, param_10, param_11);
            fall = _6995;
        }
        if (inwards)
        {
            float4 param_12 = i.color;
            return premul(param_12) * (own * (1.0 - (blurred ? fall : second)));
        }
        float4 param_13 = i.color;
        return premul(param_13) * ((blurred ? fall : own) * cut);
    }
    if (!paints)
    {
        bool _7035;
        if (!_7028)
        {
            _7035 = i.extra <= 0.0;
        }
        else
        {
            _7035 = _7028;
        }
        if (_7035)
        {
            float4 param_14 = i.color;
            return premul(param_14) * own;
        }
        float4 param_15 = unpack_unorm4x8_to_float(i.border);
        float param_16 = own - second;
        float4 b = premul(param_15) * sat(param_16);
        float4 param_17 = i.color;
        return b + ((premul(param_17) * own) * (1.0 - b.w));
    }
    bool dashed = (e.border & 1u) != 0u;
    bool borderPaint = (e.border & 2u) != 0u;
    int stops = int(e.border >> uint(8));
    float2 param_18 = v_p;
    float param_19 = e.extra;
    float4 param_20 = i.rect;
    float4 param_21 = i.color;
    float4 param_22 = e.color;
    float4 param_23 = e.radii;
    uint param_24 = row + 1u;
    int param_25 = stops;
    bool param_26 = projected;
    float4 pc = paint(param_18, param_19, param_20, param_21, param_22, param_23, param_24, param_25, param_26, _2508);
    float4 _7113;
    if (borderPaint)
    {
        float4 param_27 = i.color;
        _7113 = premul(param_27);
    }
    else
    {
        _7113 = pc;
    }
    float4 res = _7113 * own;
    if (any(bw > float4(0.0)))
    {
        float param_28 = own - second;
        float bc = sat(param_28);
        if (dashed)
        {
            float2 param_29 = v_p;
            float4 param_30 = i.rect;
            float4 param_31 = bw;
            bool param_32 = projected;
            bc *= dash(param_29, param_30, param_31, param_32);
        }
        if ((e.border & 8u) != 0u)
        {
            float2 param_33 = v_p;
            float4 param_34 = i.rect;
            float4 param_35 = bw;
            bool param_36 = projected;
            bc *= dots(param_33, param_34, param_35, param_36);
        }
        float4 bcol = unpack_unorm4x8_to_float(i.border);
        if ((e.border & 4u) != 0u)
        {
            float2 param_37 = v_p;
            float4 param_38 = i.rect;
            float4 param_39 = bw;
            bcol = _2508.insts[((row + 1u) + uint(stops)) + uint(borderSide(param_37, param_38, param_39))].color;
        }
        float4 _7198;
        if (borderPaint)
        {
            _7198 = pc * float4(bcol.xyz * bcol.w, bcol.w);
        }
        else
        {
            float4 param_40 = bcol;
            _7198 = premul(param_40);
        }
        float4 b_1 = _7198 * bc;
        res = b_1 + (res * (1.0 - b_1.w));
    }
    return res;
}
static
GlyphTap glyphTap(float4 r, float4 a, float2 p)
{
    float2 s = ((p - r.xy) * (a.zw / r.zw)) - float2(0.5);
    float2 fl = floor(s);
    float2 hi = a.zw - float2(1.0);
    GlyphTap g;
    g.f = s - fl;
    g.t00 = uint2(a.xy) + uint2(clamp(fl, float2(0.0), hi));
    g.t11 = uint2(a.xy) + uint2(clamp(fl + float2(1.0), float2(0.0), hi));
    return g;
}
static
float scaledMask(float4 r, float4 a, float2 p, texture2d<float> maskAtlas)
{
    float4 param = r;
    float4 param_1 = a;
    float2 param_2 = p;
    GlyphTap g = glyphTap(param, param_1, param_2);
    float c00 = maskAtlas.read(uint2(int2(int(g.t00.x), int(g.t00.y))), 0).x;
    float c10 = maskAtlas.read(uint2(int2(int(g.t11.x), int(g.t00.y))), 0).x;
    float c01 = maskAtlas.read(uint2(int2(int(g.t00.x), int(g.t11.y))), 0).x;
    float c11 = maskAtlas.read(uint2(int2(int(g.t11.x), int(g.t11.y))), 0).x;
    return mix(mix(c00, c10, g.f.x), mix(c01, c11, g.f.x), g.f.y);
}
static
float4 scaledColor(float4 r, float4 a, float2 p, texture2d<float> colorAtlas)
{
    float4 param = r;
    float4 param_1 = a;
    float2 param_2 = p;
    GlyphTap g = glyphTap(param, param_1, param_2);
    float4 c00 = colorAtlas.read(uint2(int2(int(g.t00.x), int(g.t00.y))), 0);
    float4 c10 = colorAtlas.read(uint2(int2(int(g.t11.x), int(g.t00.y))), 0);
    float4 c01 = colorAtlas.read(uint2(int2(int(g.t00.x), int(g.t11.y))), 0);
    float4 c11 = colorAtlas.read(uint2(int2(int(g.t11.x), int(g.t11.y))), 0);
    return mix(mix(c00, c10, float4(g.f.x)), mix(c01, c11, float4(g.f.x)), float4(g.f.y));
}
static
float4 shade(Inst i, float own, const device Instances& _2508, thread uint& v_inst, thread float2& v_p, texture2d<float> maskAtlas, texture2d<float> colorAtlas)
{
    bool projected = (i.clip & 1073741824u) != 0u;
    bool extended = (i.clip & 2147483648u) != 0u;
    bool _7243 = i.kind < 0.5;
    bool _7253;
    if (!_7243)
    {
        bool _7252;
        if (kShadow)
        {
            _7252 = i.kind < 1.5;
        }
        else
        {
            _7252 = kShadow;
        }
        _7253 = _7252;
    }
    else
    {
        _7253 = _7243;
    }
    if (_7253)
    {
        Inst param = i;
        float param_1 = own;
        bool param_2 = projected;
        bool param_3 = extended;
        return shadeShape(param, param_1, param_2, param_3, _2508, v_inst, v_p);
    }
    if (_7267)
    {
        return float4(0.0);
    }
    uint2 t = uint2(i.radii.xy) + uint2(floor(v_p - i.rect.xy));
    bool _7288 = (i.border & 1u) != 0u;
    bool _7297;
    if (!_7288)
    {
        _7297 = i.rect.z != i.radii.z;
    }
    else
    {
        _7297 = _7288;
    }
    bool _7306;
    if (!_7297)
    {
        _7306 = i.rect.w != i.radii.w;
    }
    else
    {
        _7306 = _7297;
    }
    bool scaled = _7306;
    if (i.kind < 2.5)
    {
        float _7314;
        if (scaled)
        {
            float4 param_4 = i.rect;
            float4 param_5 = i.radii;
            float2 param_6 = v_p;
            _7314 = scaledMask(param_4, param_5, param_6, maskAtlas);
        }
        else
        {
            _7314 = maskAtlas.read(uint2(int2(t)), 0).x;
        }
        float cov = _7314;
        if (extended)
        {
            uint _7338 = v_inst + 1u;
            Inst e;
            e.rect = _2508.insts[_7338].rect;
            e.radii = _2508.insts[_7338].radii;
            e.color = _2508.insts[_7338].color;
            e.kind = _2508.insts[_7338].kind;
            e.extra = _2508.insts[_7338].extra;
            e.border = _2508.insts[_7338].border;
            e.clip = _2508.insts[_7338].clip;
            bool _7357 = e.extra > 0.5;
            bool _7363;
            if (_7357)
            {
                _7363 = e.extra != 3.0;
            }
            else
            {
                _7363 = _7357;
            }
            if (_7363)
            {
                bool atop = (e.border & 1u) != 0u;
                float4 _7373;
                if (atop)
                {
                    _7373 = e.rect;
                }
                else
                {
                    _7373 = i.color;
                }
                float2 param_7 = v_p;
                float param_8 = e.extra;
                float4 param_9 = i.rect;
                float4 param_10 = _7373;
                float4 param_11 = e.color;
                float4 param_12 = e.radii;
                uint param_13 = v_inst + 2u;
                int param_14 = int(e.border >> uint(8));
                bool param_15 = projected;
                float4 g = paint(param_7, param_8, param_9, param_10, param_11, param_12, param_13, param_14, param_15, _2508);
                float4 param_16 = i.color;
                float4 ink = premul(param_16);
                float4 _7414;
                if (atop)
                {
                    _7414 = float4((g.xyz * ink.w) + (ink.xyz * (1.0 - g.w)), ink.w);
                }
                else
                {
                    _7414 = g;
                }
                return _7414 * cov;
            }
        }
        float4 param_17 = i.color;
        return premul(param_17) * cov;
    }
    float4 _7449;
    if (scaled)
    {
        float4 param_18 = i.rect;
        float4 param_19 = i.radii;
        float2 param_20 = v_p;
        _7449 = scaledColor(param_18, param_19, param_20, colorAtlas);
    }
    else
    {
        _7449 = colorAtlas.read(uint2(int2(t)), 0);
    }
    return _7449 * i.color.w;
}
static
float shapeFast(float2 dp, Inst f)
{
    if (f.clip == 0u)
    {
        return -1.0;
    }
    float reach = as_type<float>(f.clip);
    float2 p = float2(((f.color.x * dp.x) + (f.color.y * dp.y)) + f.color.z, ((f.color.w * dp.x) + (f.extra * dp.y)) + as_type<float>(f.border));
    float4 held = f.radii;
    bool _6093 = p.x > held.x;
    bool _6101;
    if (_6093)
    {
        _6101 = p.x < held.z;
    }
    else
    {
        _6101 = _6093;
    }
    bool _6109;
    if (_6101)
    {
        _6109 = p.y > held.y;
    }
    else
    {
        _6109 = _6101;
    }
    bool _6117;
    if (_6109)
    {
        _6117 = p.y < held.w;
    }
    else
    {
        _6117 = _6109;
    }
    if (_6117)
    {
        return 1.0;
    }
    float4 rect = f.rect;
    bool _6130 = (p.x + reach) < rect.x;
    bool _6144;
    if (!_6130)
    {
        _6144 = (p.x - reach) > (rect.x + rect.z);
    }
    else
    {
        _6144 = _6130;
    }
    bool _6155;
    if (!_6144)
    {
        _6155 = (p.y + reach) < rect.y;
    }
    else
    {
        _6155 = _6144;
    }
    bool _6169;
    if (!_6155)
    {
        _6169 = (p.y - reach) > (rect.y + rect.w);
    }
    else
    {
        _6169 = _6155;
    }
    if (_6169)
    {
        return 0.0;
    }
    return -1.0;
}
static
float2 shapeMap(float2 p, float3 i0, float3 i1, float3 i2, thread bool& ok)
{
    float3 h = float3(p, 1.0);
    float hz = dot(i2, h);
    ok = hz > 0.0;
    float w = ok ? hz : 1.0;
    float2 q = float2(dot(i0, h), dot(i1, h)) / float2(w);
    return select(float2(0.0), q, bool2(ok));
}
static
float2 footprintOf(float2 q, float3 i0, float3 i1, float3 i2, float hz)
{
    float2 jx = float2(i0.x - (q.x * i2.x), i0.y - (q.x * i2.y)) / float2(hz);
    float2 jy = float2(i1.x - (q.y * i2.x), i1.y - (q.y * i2.y)) / float2(hz);
    return max(float2(abs(jx.x) + abs(jx.y), abs(jy.x) + abs(jy.y)), float2(9.9999999747524270787835121154785e-07));
}
static inline __attribute__((always_inline))
bool any4(bool4 a, bool4 b, bool4 c)
{
    return any(((uint4(a) & uint4(b)) & uint4(c)) != uint4(0u));
}
static
float2 sdRoundRectNormal(float2 p, float4 rect, float4 radii)
{
    float2 h = rect.zw * 0.5;
    float2 q = (p - rect.xy) - h;
    float _4602;
    if (q.x < 0.0)
    {
        float _4608;
        if (q.y < 0.0)
        {
            _4608 = radii.x;
        }
        else
        {
            _4608 = radii.w;
        }
        _4602 = _4608;
    }
    else
    {
        float _4621;
        if (q.y < 0.0)
        {
            _4621 = radii.y;
        }
        else
        {
            _4621 = radii.z;
        }
        _4602 = _4621;
    }
    float r = _4602;
    float2 a = (abs(q) - h) + float2(r);
    float2 sg = float2((q.x < 0.0) ? (-1.0) : 1.0, (q.y < 0.0) ? (-1.0) : 1.0);
    bool _4651 = a.x > 0.0;
    bool _4658;
    if (!_4651)
    {
        _4658 = a.y > 0.0;
    }
    else
    {
        _4658 = _4651;
    }
    if (_4658)
    {
        return normalize(max(a, float2(0.0))) * sg;
    }
    float2 _4672;
    if (a.x > a.y)
    {
        _4672 = float2(sg.x, 0.0);
    }
    else
    {
        _4672 = float2(0.0, sg.y);
    }
    return _4672;
}
static
float deviceLength(float2 n, float2 q, float3 i0, float3 i1, float3 i2, float hz)
{
    float2 g = float2(((i0.x - (q.x * i2.x)) * n.x) + ((i1.x - (q.y * i2.x)) * n.y), ((i0.y - (q.x * i2.y)) * n.x) + ((i1.y - (q.y * i2.y)) * n.y)) / float2(hz);
    return length(g);
}
static
float footprintArea(float2 q, float4 rect, float2 fp)
{
    float2 param = (min(rect.xy + rect.zw, q + (fp * 0.5)) - max(rect.xy, q - (fp * 0.5))) / fp;
    float2 c = sat(param);
    return c.x * c.y;
}
static
float cross2(float2 a, float2 b)
{
    return (a.x * b.y) - (a.y * b.x);
}
static
bool halfLine(float alpha, float beta, thread float& t0, thread float& t1)
{
    float r = (-alpha) / ((beta == 0.0) ? 1.0 : beta);
    t0 = (beta > 0.0) ? max(t0, r) : t0;
    t1 = (beta < 0.0) ? min(t1, r) : t1;
    return (beta != 0.0) || (alpha >= 0.0);
}
static
float boxSpan(float2 a, float2 d, float x0, float y0, float x1, float y1)
{
    float t0 = 0.0;
    float t1 = 1.0;
    float param = a.x - x0;
    float param_1 = d.x;
    float param_2 = t0;
    float param_3 = t1;
    bool _4772 = halfLine(param, param_1, param_2, param_3);
    t0 = param_2;
    t1 = param_3;
    bool k0 = _4772;
    float param_4 = x1 - a.x;
    float param_5 = -d.x;
    float param_6 = t0;
    float param_7 = t1;
    bool _4789 = halfLine(param_4, param_5, param_6, param_7);
    t0 = param_6;
    t1 = param_7;
    bool k1 = _4789;
    float param_8 = a.y - y0;
    float param_9 = d.y;
    float param_10 = t0;
    float param_11 = t1;
    bool _4805 = halfLine(param_8, param_9, param_10, param_11);
    t0 = param_10;
    t1 = param_11;
    bool k2 = _4805;
    float param_12 = y1 - a.y;
    float param_13 = -d.y;
    float param_14 = t0;
    float param_15 = t1;
    bool _4822 = halfLine(param_12, param_13, param_14, param_15);
    t0 = param_14;
    t1 = param_15;
    bool k3 = _4822;
    float _4836;
    if ((((k0 && k1) && k2) && k3) && (t1 > t0))
    {
        _4836 = t1 - t0;
    }
    else
    {
        _4836 = 0.0;
    }
    return _4836;
}
static
float quadSpan(float2 p, float2 e, float2 q0, float2 q1, float2 q2, float2 q3, float s)
{
    float t0 = 0.0;
    float t1 = 1.0;
    float2 param = q1 - q0;
    float2 param_1 = p - q0;
    float2 param_2 = q1 - q0;
    float2 param_3 = e;
    float param_4 = s * cross2(param, param_1);
    float param_5 = s * cross2(param_2, param_3);
    float param_6 = t0;
    float param_7 = t1;
    bool _4875 = halfLine(param_4, param_5, param_6, param_7);
    t0 = param_6;
    t1 = param_7;
    bool k0 = _4875;
    float2 param_8 = q2 - q1;
    float2 param_9 = p - q1;
    float2 param_10 = q2 - q1;
    float2 param_11 = e;
    float param_12 = s * cross2(param_8, param_9);
    float param_13 = s * cross2(param_10, param_11);
    float param_14 = t0;
    float param_15 = t1;
    bool _4905 = halfLine(param_12, param_13, param_14, param_15);
    t0 = param_14;
    t1 = param_15;
    bool k1 = _4905;
    float2 param_16 = q3 - q2;
    float2 param_17 = p - q2;
    float2 param_18 = q3 - q2;
    float2 param_19 = e;
    float param_20 = s * cross2(param_16, param_17);
    float param_21 = s * cross2(param_18, param_19);
    float param_22 = t0;
    float param_23 = t1;
    bool _4935 = halfLine(param_20, param_21, param_22, param_23);
    t0 = param_22;
    t1 = param_23;
    bool k2 = _4935;
    float2 param_24 = q0 - q3;
    float2 param_25 = p - q3;
    float2 param_26 = q0 - q3;
    float2 param_27 = e;
    float param_28 = s * cross2(param_24, param_25);
    float param_29 = s * cross2(param_26, param_27);
    float param_30 = t0;
    float param_31 = t1;
    bool _4965 = halfLine(param_28, param_29, param_30, param_31);
    t0 = param_30;
    t1 = param_31;
    bool k3 = _4965;
    float _4979;
    if ((((k0 && k1) && k2) && k3) && (t1 > t0))
    {
        _4979 = t1 - t0;
    }
    else
    {
        _4979 = 0.0;
    }
    return _4979;
}
static
float quadBoxShare(float2 p0, float2 p1, float2 p2, float2 p3, float4 rect)
{
    float2 o = (((p0 + p1) + p2) + p3) * 0.25;
    float2 q0 = p0 - o;
    float2 q1 = p1 - o;
    float2 q2 = p2 - o;
    float2 q3 = p3 - o;
    float2 param = q1 - q0;
    float2 param_1 = q3 - q0;
    float det = cross2(param, param_1);
    float s = (det < 0.0) ? (-1.0) : 1.0;
    float x0 = rect.x - o.x;
    float y0 = rect.y - o.y;
    float x1 = (rect.x + rect.z) - o.x;
    float y1 = (rect.y + rect.w) - o.y;
    float2 param_2 = q0;
    float2 param_3 = q1 - q0;
    float param_4 = x0;
    float param_5 = y0;
    float param_6 = x1;
    float param_7 = y1;
    float2 param_8 = q0;
    float2 param_9 = q1 - q0;
    float sum = ((0.5 * s) * boxSpan(param_2, param_3, param_4, param_5, param_6, param_7)) * cross2(param_8, param_9);
    float2 param_10 = q1;
    float2 param_11 = q2 - q1;
    float param_12 = x0;
    float param_13 = y0;
    float param_14 = x1;
    float param_15 = y1;
    float2 param_16 = q1;
    float2 param_17 = q2 - q1;
    sum += (((0.5 * s) * boxSpan(param_10, param_11, param_12, param_13, param_14, param_15)) * cross2(param_16, param_17));
    float2 param_18 = q2;
    float2 param_19 = q3 - q2;
    float param_20 = x0;
    float param_21 = y0;
    float param_22 = x1;
    float param_23 = y1;
    float2 param_24 = q2;
    float2 param_25 = q3 - q2;
    sum += (((0.5 * s) * boxSpan(param_18, param_19, param_20, param_21, param_22, param_23)) * cross2(param_24, param_25));
    float2 param_26 = q3;
    float2 param_27 = q0 - q3;
    float param_28 = x0;
    float param_29 = y0;
    float param_30 = x1;
    float param_31 = y1;
    float2 param_32 = q3;
    float2 param_33 = q0 - q3;
    sum += (((0.5 * s) * boxSpan(param_26, param_27, param_28, param_29, param_30, param_31)) * cross2(param_32, param_33));
    float2 b0 = float2(x0, y0);
    float2 b1 = float2(x1, y0);
    float2 b2 = float2(x1, y1);
    float2 b3 = float2(x0, y1);
    float2 param_34 = b0;
    float2 param_35 = b1 - b0;
    float2 param_36 = q0;
    float2 param_37 = q1;
    float2 param_38 = q2;
    float2 param_39 = q3;
    float param_40 = s;
    float2 param_41 = b0;
    float2 param_42 = b1 - b0;
    sum += ((0.5 * quadSpan(param_34, param_35, param_36, param_37, param_38, param_39, param_40)) * cross2(param_41, param_42));
    float2 param_43 = b1;
    float2 param_44 = b2 - b1;
    float2 param_45 = q0;
    float2 param_46 = q1;
    float2 param_47 = q2;
    float2 param_48 = q3;
    float param_49 = s;
    float2 param_50 = b1;
    float2 param_51 = b2 - b1;
    sum += ((0.5 * quadSpan(param_43, param_44, param_45, param_46, param_47, param_48, param_49)) * cross2(param_50, param_51));
    float2 param_52 = b2;
    float2 param_53 = b3 - b2;
    float2 param_54 = q0;
    float2 param_55 = q1;
    float2 param_56 = q2;
    float2 param_57 = q3;
    float param_58 = s;
    float2 param_59 = b2;
    float2 param_60 = b3 - b2;
    sum += ((0.5 * quadSpan(param_52, param_53, param_54, param_55, param_56, param_57, param_58)) * cross2(param_59, param_60));
    float2 param_61 = b3;
    float2 param_62 = b0 - b3;
    float2 param_63 = q0;
    float2 param_64 = q1;
    float2 param_65 = q2;
    float2 param_66 = q3;
    float param_67 = s;
    float2 param_68 = b3;
    float2 param_69 = b0 - b3;
    sum += ((0.5 * quadSpan(param_61, param_62, param_63, param_64, param_65, param_66, param_67)) * cross2(param_68, param_69));
    float param_70 = abs(sum) / abs(det);
    return sat(param_70);
}
static
float boxCoverage(float2 dp, float2 q, float4 rect, float2 fp, bool axis, float3 i0, float3 i1, float3 i2, float hz)
{
    if (axis)
    {
        float2 param = q;
        float4 param_1 = rect;
        float2 param_2 = fp;
        return footprintArea(param, param_1, param_2);
    }
    float2 param_3 = dp + float2(-0.5);
    float3 param_4 = i0;
    float3 param_5 = i1;
    float3 param_6 = i2;
    bool param_7;
    float2 _5332 = shapeMap(param_3, param_4, param_5, param_6, param_7);
    bool ok0 = param_7;
    float2 q0 = _5332;
    float2 param_8 = dp + float2(0.5, -0.5);
    float3 param_9 = i0;
    float3 param_10 = i1;
    float3 param_11 = i2;
    bool param_12;
    float2 _5347 = shapeMap(param_8, param_9, param_10, param_11, param_12);
    bool ok1 = param_12;
    float2 q1 = _5347;
    float2 param_13 = dp + float2(0.5);
    float3 param_14 = i0;
    float3 param_15 = i1;
    float3 param_16 = i2;
    bool param_17;
    float2 _5362 = shapeMap(param_13, param_14, param_15, param_16, param_17);
    bool ok2 = param_17;
    float2 q2 = _5362;
    float2 param_18 = dp + float2(-0.5, 0.5);
    float3 param_19 = i0;
    float3 param_20 = i1;
    float3 param_21 = i2;
    bool param_22;
    float2 _5377 = shapeMap(param_18, param_19, param_20, param_21, param_22);
    bool ok3 = param_22;
    float2 q3 = _5377;
    bool _5382 = i2.x == 0.0;
    bool _5388;
    if (_5382)
    {
        _5388 = i2.y == 0.0;
    }
    else
    {
        _5388 = _5382;
    }
    bool affine = _5388;
    bool _5397 = (((affine && ok0) && ok1) && ok2) && ok3;
    bool _5412;
    if (_5397)
    {
        float2 param_23 = q1 - q0;
        float2 param_24 = q3 - q0;
        _5412 = abs(cross2(param_23, param_24)) > 9.9999999600419720025001879548654e-13;
    }
    else
    {
        _5412 = _5397;
    }
    if (_5412)
    {
        float2 param_25 = q0;
        float2 param_26 = q1;
        float2 param_27 = q2;
        float2 param_28 = q3;
        float4 param_29 = rect;
        return quadBoxShare(param_25, param_26, param_27, param_28, param_29);
    }
    float4 sharp = float4(0.0);
    float2 param_30 = q;
    float4 param_31 = rect;
    float4 param_32 = sharp;
    float sd = sdRoundRect(param_30, param_31, param_32);
    float2 param_33 = q;
    float4 param_34 = rect;
    float4 param_35 = sharp;
    float2 param_36 = sdRoundRectNormal(param_33, param_34, param_35);
    float2 param_37 = q;
    float3 param_38 = i0;
    float3 param_39 = i1;
    float3 param_40 = i2;
    float param_41 = hz;
    float g = deviceLength(param_36, param_37, param_38, param_39, param_40, param_41);
    float param_42 = 0.5 - (sd / max(g, 9.9999999747524270787835121154785e-07));
    return sat(param_42);
}
static
float shapeCoverage(float2 dp, Inst a, Inst b)
{
    float3 i0 = a.color.xyz;
    float3 i1 = float3(a.color.w, a.extra, b.rect.x);
    float3 i2 = b.rect.yzw;
    float4 rect = a.rect;
    float2 param = dp;
    float3 param_1 = i0;
    float3 param_2 = i1;
    float3 param_3 = i2;
    bool param_4;
    float2 _5495 = shapeMap(param, param_1, param_2, param_3, param_4);
    bool ok = param_4;
    float2 q = _5495;
    float hz = dot(i2, float3(dp, 1.0));
    bool _5505 = !ok;
    bool _5519;
    if (!_5505)
    {
        _5519 = !(dot(b.radii.xyz, float3(q, 1.0)) > 0.0);
    }
    else
    {
        _5519 = _5505;
    }
    if (_5519)
    {
        return 0.0;
    }
    float2 param_5 = q;
    float3 param_6 = i0;
    float3 param_7 = i1;
    float3 param_8 = i2;
    float param_9 = hz;
    float2 fp = footprintOf(param_5, param_6, param_7, param_8, param_9);
    bool _5538 = i0.y == 0.0;
    bool _5544;
    if (_5538)
    {
        _5544 = i1.x == 0.0;
    }
    else
    {
        _5544 = _5538;
    }
    bool _5550;
    if (_5544)
    {
        _5550 = i2.x == 0.0;
    }
    else
    {
        _5550 = _5544;
    }
    bool _5556;
    if (_5550)
    {
        _5556 = i2.y == 0.0;
    }
    else
    {
        _5556 = _5550;
    }
    bool axis = _5556;
    if (b.color.w != 0.0)
    {
        bool high = dot(b.color.xyz, float3(dp, 1.0)) >= 0.0;
        if (high != (b.color.w > 0.0))
        {
            return 0.0;
        }
        int d = (abs(b.color.w) == 1.0) ? 0 : 1;
        float pad = 2.0 * fp[d];
        if (b.color.w > 0.0)
        {
            rect[d] -= pad;
        }
        int _5603 = d + 2;
        rect[_5603] += pad;
    }
    float4 r4 = -a.radii;
    float4 d4 = float4(q - rect.xy, (rect.xy + rect.zw) - q);
    if (any(a.radii < float4(0.0)))
    {
        bool4 param_10 = d4.xzzx < (r4 * 1.52866494655609130859375);
        bool4 param_11 = d4.yyww < (r4 * 1.52866494655609130859375);
        bool4 param_12 = r4 > float4(0.0);
        if (any4(param_10, param_11, param_12))
        {
            float param_13 = r4.x;
            float param_14 = r4.y;
            float param_15 = r4.w;
            float param_16 = rect.z;
            float param_17 = rect.w;
            float param_18 = r4.y;
            float param_19 = r4.x;
            float param_20 = r4.z;
            float param_21 = rect.z;
            float param_22 = rect.w;
            float param_23 = r4.z;
            float param_24 = r4.w;
            float param_25 = r4.y;
            float param_26 = rect.z;
            float param_27 = rect.w;
            float param_28 = r4.w;
            float param_29 = r4.z;
            float param_30 = r4.x;
            float param_31 = rect.z;
            float param_32 = rect.w;
            spvUnsafeArray<ContCorner, 4> _5719 = spvUnsafeArray<ContCorner, 4>({ contCorner(param_13, param_14, param_15, param_16, param_17), contCorner(param_18, param_19, param_20, param_21, param_22), contCorner(param_23, param_24, param_25, param_26, param_27), contCorner(param_28, param_29, param_30, param_31, param_32) });
            spvUnsafeArray<ContCorner, 4> c = _5719;
            float2 param_33 = q;
            float4 param_34 = rect;
            spvUnsafeArray<ContCorner, 4> param_35 = c;
            bool param_36;
            float _5729 = contValue(param_33, param_34, param_35, param_36);
            bool curved = param_36;
            float d_1 = _5729;
            if (curved)
            {
                if (abs(d_1) > (2.0 * max(fp.x, fp.y)))
                {
                    return float(d_1 < 0.0);
                }
                float2 param_37 = dp + float2(0.0625, 0.0);
                float3 param_38 = i0;
                float3 param_39 = i1;
                float3 param_40 = i2;
                bool param_41;
                float2 _5761 = shapeMap(param_37, param_38, param_39, param_40, param_41);
                bool okx = param_41;
                float2 qx = _5761;
                float2 param_42 = dp - float2(0.0625, 0.0);
                float3 param_43 = i0;
                float3 param_44 = i1;
                float3 param_45 = i2;
                bool param_46;
                float2 _5775 = shapeMap(param_42, param_43, param_44, param_45, param_46);
                bool okxb = param_46;
                float2 qxb = _5775;
                float2 param_47 = dp + float2(0.0, 0.0625);
                float3 param_48 = i0;
                float3 param_49 = i1;
                float3 param_50 = i2;
                bool param_51;
                float2 _5789 = shapeMap(param_47, param_48, param_49, param_50, param_51);
                bool oky = param_51;
                float2 qy = _5789;
                float2 param_52 = dp - float2(0.0, 0.0625);
                float3 param_53 = i0;
                float3 param_54 = i1;
                float3 param_55 = i2;
                bool param_56;
                float2 _5803 = shapeMap(param_52, param_53, param_54, param_55, param_56);
                bool okyb = param_56;
                float2 qyb = _5803;
                float _5809;
                bool ignored;
                if (okx || okxb)
                {
                    float2 param_57 = select(qxb, qx, bool2(okx));
                    float4 param_58 = rect;
                    spvUnsafeArray<ContCorner, 4> param_59 = c;
                    bool param_60;
                    float _5824 = contValue(param_57, param_58, param_59, param_60);
                    ignored = param_60;
                    _5809 = _5824;
                }
                else
                {
                    _5809 = d_1;
                }
                float dx = _5809;
                float _5833;
                if (oky || okyb)
                {
                    float2 param_61 = select(qyb, qy, bool2(oky));
                    float4 param_62 = rect;
                    spvUnsafeArray<ContCorner, 4> param_63 = c;
                    bool param_64;
                    float _5847 = contValue(param_61, param_62, param_63, param_64);
                    ignored = param_64;
                    _5833 = _5847;
                }
                else
                {
                    _5833 = d_1;
                }
                float dy = _5833;
                float param_65 = 0.5 - ((d_1 * 0.0625) / max(abs(dx - d_1) + abs(dy - d_1), 9.9999999747524270787835121154785e-07));
                return sat(param_65);
            }
        }
    }
    else
    {
        float2 c_1 = (q - rect.xy) - (rect.zw * 0.5);
        float _5883;
        if (c_1.x < 0.0)
        {
            float _5889;
            if (c_1.y < 0.0)
            {
                _5889 = a.radii.x;
            }
            else
            {
                _5889 = a.radii.w;
            }
            _5883 = _5889;
        }
        else
        {
            float _5902;
            if (c_1.y < 0.0)
            {
                _5902 = a.radii.y;
            }
            else
            {
                _5902 = a.radii.z;
            }
            _5883 = _5902;
        }
        float r = _5883;
        if (r > 0.0)
        {
            bool _5919 = i2.x == 0.0;
            bool _5925;
            if (_5919)
            {
                _5925 = i2.y == 0.0;
            }
            else
            {
                _5925 = _5919;
            }
            bool affine = _5925;
            float2 offset = abs(c_1) - (rect.zw * 0.5);
            bool _5950;
            if (affine)
            {
                bool _5940 = (offset.x + r) > 0.0;
                bool _5948;
                if (_5940)
                {
                    _5948 = (offset.y + r) > 0.0;
                }
                else
                {
                    _5948 = _5940;
                }
                _5950 = !_5948;
            }
            else
            {
                _5950 = affine;
            }
            if (_5950)
            {
                float sd = max(offset.x, offset.y);
                float _5965;
                if (offset.x > offset.y)
                {
                    _5965 = length(i0.xy);
                }
                else
                {
                    _5965 = length(i1.xy);
                }
                float g = _5965;
                float param_66 = 0.5 - ((sd * hz) / max(g, 9.9999999747524270787835121154785e-07));
                return sat(param_66);
            }
            float2 param_67 = q;
            float4 param_68 = rect;
            float4 param_69 = a.radii;
            float sd_1 = sdRoundRect(param_67, param_68, param_69);
            float2 param_70 = q;
            float4 param_71 = rect;
            float4 param_72 = a.radii;
            float2 param_73 = sdRoundRectNormal(param_70, param_71, param_72);
            float2 param_74 = q;
            float3 param_75 = i0;
            float3 param_76 = i1;
            float3 param_77 = i2;
            float param_78 = hz;
            float g_1 = deviceLength(param_73, param_74, param_75, param_76, param_77, param_78);
            float param_79 = 0.5 - (sd_1 / max(g_1, 9.9999999747524270787835121154785e-07));
            return sat(param_79);
        }
    }
    float2 param_80 = dp;
    float2 param_81 = q;
    float4 param_82 = rect;
    float2 param_83 = fp;
    bool param_84 = axis;
    float3 param_85 = i0;
    float3 param_86 = i1;
    float3 param_87 = i2;
    float param_88 = hz;
    return boxCoverage(param_80, param_81, param_82, param_83, param_84, param_85, param_86, param_87, param_88);
}
static
float analyticChain(float2 dp, Inst m, const device Instances& _2508)
{
    float4 held = m.radii;
    bool _6182 = held.z > held.x;
    bool _6190;
    if (_6182)
    {
        _6190 = held.w > held.y;
    }
    else
    {
        _6190 = _6182;
    }
    bool _6198;
    if (_6190)
    {
        _6198 = dp.x > held.x;
    }
    else
    {
        _6198 = _6190;
    }
    bool _6206;
    if (_6198)
    {
        _6206 = dp.x < held.z;
    }
    else
    {
        _6206 = _6198;
    }
    bool _6214;
    if (_6206)
    {
        _6214 = dp.y > held.y;
    }
    else
    {
        _6214 = _6206;
    }
    bool _6222;
    if (_6214)
    {
        _6222 = dp.y < held.w;
    }
    else
    {
        _6222 = _6214;
    }
    if (_6222)
    {
        return 1.0;
    }
    uint first = m.border - 1u;
    uint count = uint(m.rect.x);
    float c = 1.0;
    Inst param_1;
    Inst param_3;
    Inst param_4;
    for (uint k = count; k > 0u; k--)
    {
        uint s = k - 1u;
        uint f = first + (3u * s);
        float2 param = dp;
        param_1.rect = _2508.insts[f].rect;
        param_1.radii = _2508.insts[f].radii;
        param_1.color = _2508.insts[f].color;
        param_1.kind = _2508.insts[f].kind;
        param_1.extra = _2508.insts[f].extra;
        param_1.border = _2508.insts[f].border;
        param_1.clip = _2508.insts[f].clip;
        float fast = shapeFast(param, param_1);
        if (fast == 0.0)
        {
            return 0.0;
        }
        if (fast < 0.0)
        {
            uint _6284 = f + 1u;
            uint _6286 = f + 2u;
            float2 param_2 = dp;
            param_3.rect = _2508.insts[_6284].rect;
            param_3.radii = _2508.insts[_6284].radii;
            param_3.color = _2508.insts[_6284].color;
            param_3.kind = _2508.insts[_6284].kind;
            param_3.extra = _2508.insts[_6284].extra;
            param_3.border = _2508.insts[_6284].border;
            param_3.clip = _2508.insts[_6284].clip;
            param_4.rect = _2508.insts[_6286].rect;
            param_4.radii = _2508.insts[_6286].radii;
            param_4.color = _2508.insts[_6286].color;
            param_4.kind = _2508.insts[_6286].kind;
            param_4.extra = _2508.insts[_6286].extra;
            param_4.border = _2508.insts[_6286].border;
            param_4.clip = _2508.insts[_6286].clip;
            c *= shapeCoverage(param_2, param_3, param_4);
            if (c <= 0.0)
            {
                break;
            }
        }
    }
    return c;
}
static
uint maskByte(uint first, uint i, const device InstWords& _6348)
{
    uint row = first + (i / 48u);
    uint at = i % 48u;
    return (_6348.inst_words[(row * 16u) + (at / 4u)] >> (8u * (at % 4u))) & 255u;
}
static
float maskCoverage(float2 pixel, Inst m, const device InstWords& _6348)
{
    uint x = uint(pixel.x);
    uint y = uint(pixel.y);
    uint first = m.border - 1u;
    uint width = uint(m.rect.z);
    if (m.extra < 0.5)
    {
        uint param = first;
        uint param_1 = (y * width) + x;
        return float(maskByte(param, param_1, _6348)) / 255.0;
    }
    uint blocks_wide = (width + 31u) / 32u;
    uint blocks = blocks_wide * ((uint(m.rect.w) + 31u) / 32u);
    uint block = ((y / 32u) * blocks_wide) + (x / 32u);
    uint param_2 = first;
    uint param_3 = 4u * block;
    uint param_4 = first;
    uint param_5 = (4u * block) + 1u;
    uint param_6 = first;
    uint param_7 = (4u * block) + 2u;
    uint param_8 = first;
    uint param_9 = (4u * block) + 3u;
    uint code = ((maskByte(param_2, param_3, _6348) | (maskByte(param_4, param_5, _6348) << 8u)) | (maskByte(param_6, param_7, _6348) << 16u)) | (maskByte(param_8, param_9, _6348) << 24u);
    if (code == 0u)
    {
        return 0.0;
    }
    if (code == 1u)
    {
        return 1.0;
    }
    uint param_10 = first;
    uint param_11 = (((4u * blocks) + ((code - 2u) * 1024u)) + ((y % 32u) * 32u)) + (x % 32u);
    return float(maskByte(param_10, param_11, _6348)) / 255.0;
}
static
float4 shapeFactors(Inst i, float4 c, thread float& k, const device Instances& _2508, float4 gl_FragCoord, constant Push& _3600, uint v_inst, float2 v_p, const device InstWords& _6348)
{
    uint row = i.clip & 1073741823u;
    if (kClip && (i.clip & 1073741824u) != 0u)
    {
        Inst m;
        m.rect = _2508.insts[row].rect;
        m.radii = _2508.insts[row].radii;
        m.color = _2508.insts[row].color;
        m.kind = _2508.insts[row].kind;
        m.extra = _2508.insts[row].extra;
        m.border = _2508.insts[row].border;
        m.clip = _2508.insts[row].clip;
        if (m.extra > 1.5)
        {
            float2 param = floor(gl_FragCoord.xy + _3600.push.target_origin) + float2(0.5);
            Inst param_1 = m;
            float f = analyticChain(param, param_1, _2508);
            c *= f;
            k *= f;
        }
        else
        {
            if (m.border != 0u)
            {
                float2 pixel = floor(gl_FragCoord.xy + _3600.push.target_origin) - m.rect.xy;
                bool _7543 = any(pixel < float2(0.0));
                bool _7553;
                if (!_7543)
                {
                    _7553 = any(pixel >= m.rect.zw);
                }
                else
                {
                    _7553 = _7543;
                }
                if (_7553)
                {
                    k = 0.0;
                    return float4(0.0);
                }
                float2 param_2 = pixel;
                Inst param_3 = m;
                float f_1 = maskCoverage(param_2, param_3, _6348);
                c *= f_1;
                k *= f_1;
            }
        }
    }
    else
    {
        if (kClip && (row != 0u))
        {
            uint r = row;
            Inst s;
            for (uint q = 0u; (r != 0u) && (q < 256u); q++)
            {
                uint _7592 = r - 1u;
                s.rect = _2508.insts[_7592].rect;
                s.radii = _2508.insts[_7592].radii;
                s.color = _2508.insts[_7592].color;
                s.kind = _2508.insts[_7592].kind;
                s.extra = _2508.insts[_7592].extra;
                s.border = _2508.insts[_7592].border;
                s.clip = _2508.insts[_7592].clip;
                float2 param_4 = v_p;
                float4 param_5 = s.rect;
                float4 param_6 = s.radii;
                bool param_7 = false;
                float f_2 = rectCoverage(param_4, param_5, param_6, param_7);
                c *= f_2;
                k *= f_2;
                r = s.clip & 1073741823u;
            }
        }
    }
    float _7636;
    if ((i.clip & 2147483648u) != 0u)
    {
        _7636 = as_type<float>(_2508.insts[v_inst + 1u].clip);
    }
    else
    {
        _7636 = 1.0;
    }
    float opacity = _7636;
    k *= opacity;
    return c * opacity;
}
}
fragment zr_ps::ps_out ps(zr_ps::ps_in in [[stage_in]], const device void* spvBufferAliasSet0Binding0 [[buffer(0)]], constant zr_ps::Push& _3600 [[buffer(1)]], array<texture2d<float>, 14> imageLevels [[texture(0)]], texture2d<float> maskAtlas [[texture(14)]], texture2d<float> colorAtlas [[texture(15)]], sampler imageSampler [[sampler(0)]], float4 gl_FragCoord [[position]])
{
    using namespace zr_ps;
    const device auto& _2508 = *(const device Instances*)spvBufferAliasSet0Binding0;
    const device auto& _6348 = *(const device InstWords*)spvBufferAliasSet0Binding0;
    ps_out out = {};
    Inst i;
    i.rect = _2508.insts[in.v_inst].rect;
    i.radii = _2508.insts[in.v_inst].radii;
    i.color = _2508.insts[in.v_inst].color;
    i.kind = _2508.insts[in.v_inst].kind;
    i.extra = _2508.insts[in.v_inst].extra;
    i.border = _2508.insts[in.v_inst].border;
    i.clip = _2508.insts[in.v_inst].clip;
    Inst param = i;
    float _7676;
    if (ownShape(param))
    {
        float2 param_1 = in.v_p;
        float4 param_2 = i.rect;
        float4 param_3 = i.radii;
        bool param_4 = (i.clip & 1073741824u) != 0u;
        _7676 = rectCoverage(param_1, param_2, param_3, param_4);
    }
    else
    {
        _7676 = 0.0;
    }
    float own = _7676;
    float cov = 1.0;
    bool _7702;
    if (kImage)
    {
        _7702 = i.kind > 5.5;
    }
    else
    {
        _7702 = kImage;
    }
    float4 _7703;
    if (_7702)
    {
        Inst param_5 = i;
        float param_6 = own;
        float param_7;
        float4 _7711 = shadeImage(param_5, param_6, param_7, _2508, imageLevels, imageSampler, gl_FragCoord, _3600, in.v_inst, in.v_tex, in.v_p);
        cov = param_7;
        _7703 = _7711;
    }
    else
    {
        Inst param_8 = i;
        float param_9 = own;
        _7703 = shade(param_8, param_9, _2508, in.v_inst, in.v_p, maskAtlas, colorAtlas);
    }
    float4 c = _7703;
    float k = cov;
    Inst param_10 = i;
    float4 param_11 = c;
    float param_12 = k;
    float4 _7730 = shapeFactors(param_10, param_11, param_12, _2508, gl_FragCoord, _3600, in.v_inst, in.v_p, _6348);
    k = param_12;
    out.outColor = _7730;
    return out;
}


// shaders/out/render_core.frag.metal
namespace zr_ps_core {



struct Inst
{
    float4 rect;
    float4 radii;
    float4 color;
    float kind;
    float extra;
    uint border;
    uint clip;
};

struct Instances
{
    Inst insts[1];
};

struct InstWords
{
    uint inst_words[1];
};

struct RenderPush
{
    float2 frame;
    float2 target_origin;
};

struct Push
{
    RenderPush push;
};

struct ps_core_out
{
    float4 outColor [[color(0)]];
};

struct ps_core_in
{
    uint v_inst [[user(locn2)]];
};

static inline __attribute__((always_inline))
float4 premul(thread const float4& c)
{
    return float4(c.xyz * c.w, c.w);
}

}
fragment zr_ps_core::ps_core_out ps_core(zr_ps_core::ps_core_in in [[stage_in]], const device zr_ps_core::Instances& _36 [[buffer(0)]])
{
    using namespace zr_ps_core;
    ps_core_out out = {};
    float4 param = _36.insts[in.v_inst].color;
    out.outColor = premul(param);
    return out;
}


// shaders/out/render_replace.frag.metal
namespace zr_ps_replace {
struct ps_replace_out
{
    float4 outColor [[color(0), index(0)]];
    float4 outCoverage [[color(0), index(1)]];
};
struct ps_replace_in
{
    float2 v_p [[user(locn0)]];
    float2 v_tex [[user(locn1)]];
    uint v_inst [[user(locn2)]];
};
}
fragment zr_ps_replace::ps_replace_out ps_replace(zr_ps_replace::ps_replace_in in [[stage_in]], const device void* spvBufferAliasSet0Binding0 [[buffer(0)]], constant zr_ps::Push& _2336 [[buffer(1)]], array<texture2d<float>, 14> imageLevels [[texture(0)]], sampler imageSampler [[sampler(0)]], float4 gl_FragCoord [[position]])
{
    using namespace zr_ps_replace;
    using namespace zr_ps;
    const device auto& _1619 = *(const device Instances*)spvBufferAliasSet0Binding0;
    const device auto& _5085 = *(const device InstWords*)spvBufferAliasSet0Binding0;
    ps_replace_out out = {};
    Inst i;
    i.rect = _1619.insts[in.v_inst].rect;
    i.radii = _1619.insts[in.v_inst].radii;
    i.color = _1619.insts[in.v_inst].color;
    i.kind = _1619.insts[in.v_inst].kind;
    i.extra = _1619.insts[in.v_inst].extra;
    i.border = _1619.insts[in.v_inst].border;
    i.clip = _1619.insts[in.v_inst].clip;
    float _5431;
    if ((i.border & 8u) == 0u)
    {
        float2 param = in.v_p;
        float4 param_1 = i.rect;
        float4 param_2 = i.radii;
        bool param_3 = (i.clip & 1073741824u) != 0u;
        _5431 = rectCoverage(param, param_1, param_2, param_3);
    }
    else
    {
        _5431 = 0.0;
    }
    float own = _5431;
    float cov = 1.0;
    Inst param_4 = i;
    float param_5 = own;
    float param_6;
    float4 _5457 = shadeImage(param_4, param_5, param_6, _1619, imageLevels, imageSampler, gl_FragCoord, _2336, in.v_inst, in.v_tex, in.v_p);
    cov = param_6;
    float4 c = _5457;
    float k = cov;
    Inst param_7 = i;
    float4 param_8 = c;
    float param_9 = k;
    float4 _5469 = shapeFactors(param_7, param_8, param_9, _1619, gl_FragCoord, _2336, in.v_inst, in.v_p, _5085);
    k = param_9;
    out.outColor = _5469;
    out.outCoverage = float4(k);
    return out;
}


// shaders/out/halve.comp.metal
namespace zr_halve {


constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(8u, 8u, 1u);

}
kernel void halve(texture2d<float, access::write> dst [[texture(0)]], texture2d<float> src [[texture(1)]], uint3 gl_GlobalInvocationID [[thread_position_in_grid]])
{
    using namespace zr_halve;
    uint2 gid = gl_GlobalInvocationID.xy;
    uint2 size = uint2(int2(dst.get_width(), dst.get_height()));
    bool _32 = gid.x >= size.x;
    bool _42;
    if (!_32)
    {
        _42 = gid.y >= size.y;
    }
    else
    {
        _42 = _32;
    }
    if (_42)
    {
        return;
    }
    uint2 last = uint2(int2(src.get_width(), src.get_height())) - uint2(1u);
    uint2 p0 = uint2(2u) * gid;
    uint2 p1 = min((p0 + uint2(1u)), last);
    uint4 sum = ((uint4(round(src.read(uint2(int2(int(p0.x), int(p0.y))), 0) * 255.0)) + uint4(round(src.read(uint2(int2(int(p1.x), int(p0.y))), 0) * 255.0))) + uint4(round(src.read(uint2(int2(int(p0.x), int(p1.y))), 0) * 255.0))) + uint4(round(src.read(uint2(int2(int(p1.x), int(p1.y))), 0) * 255.0));
    dst.write(float4((sum + uint4(2u)) / uint4(4u)) / float4(255.0), uint2(int2(gid)));
}


// shaders/out/fx6a_down.comp.metal
namespace zr_fx6a_down {


struct Fx6aArgs
{
    uint d;
    uint radius;
    float sigma;
    uint vertical;
    int2 origin;
    uint tint;
    uint rgba;
    int2 dst;
};

struct Push
{
    Fx6aArgs a;
};

constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(8u, 8u, 1u);

}
kernel void fx6a_down(constant zr_fx6a_down::Push& _23 [[buffer(0)]], texture2d<float, access::write> target [[texture(0)]], texture2d<float> source [[texture(1)]], uint3 gl_GlobalInvocationID [[thread_position_in_grid]])
{
    using namespace zr_fx6a_down;
    uint2 p = gl_GlobalInvocationID.xy;
    uint2 t = p + uint2(_23.a.dst);
    int2 tsize = int2(target.get_width(), target.get_height());
    bool _47 = t.x >= uint(tsize.x);
    bool _58;
    if (!_47)
    {
        _58 = t.y >= uint(tsize.y);
    }
    else
    {
        _58 = _47;
    }
    if (_58)
    {
        return;
    }
    int2 ssize = int2(source.get_width(), source.get_height());
    float4 sum = float4(0.0);
    uint n = 0u;
    for (uint y = 0u; y < _23.a.d; y++)
    {
        for (uint x = 0u; x < _23.a.d; x++)
        {
            int2 q = _23.a.origin + int2((p * uint2(_23.a.d)) + uint2(x, y));
            bool _114 = all(q >= int2(0));
            bool _122;
            if (_114)
            {
                _122 = q.x < ssize.x;
            }
            else
            {
                _122 = _114;
            }
            bool _130;
            if (_122)
            {
                _130 = q.y < ssize.y;
            }
            else
            {
                _130 = _122;
            }
            if (_130)
            {
                float4 s = source.read(uint2(q), 0);
                bool _140 = _23.a.tint == 0u;
                bool _149;
                if (!_140)
                {
                    _149 = s.w > 0.0;
                }
                else
                {
                    _149 = _140;
                }
                if (_149)
                {
                    sum += s;
                    n++;
                }
            }
        }
    }
    float4 _168;
    if (_23.a.tint != 0u)
    {
        float4 _173;
        if (n != 0u)
        {
            _173 = sum / float4(float(n));
        }
        else
        {
            _173 = float4(0.0);
        }
        _168 = _173;
    }
    else
    {
        _168 = sum / float4(float(_23.a.d * _23.a.d));
    }
    target.write(_168, uint2(int2(t)));
}


// shaders/out/fx6a_gaussian.comp.metal
namespace zr_fx6a_gaussian {


struct Fx6aArgs
{
    uint d;
    uint radius;
    float sigma;
    uint vertical;
    int2 origin;
    uint tint;
    uint rgba;
    int2 dst;
};

struct Push
{
    Fx6aArgs a;
};

constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(8u, 8u, 1u);

}
kernel void fx6a_gaussian(constant zr_fx6a_gaussian::Push& _67 [[buffer(0)]], texture2d<float, access::write> target [[texture(0)]], texture2d<float> source [[texture(1)]], uint3 gl_GlobalInvocationID [[thread_position_in_grid]])
{
    using namespace zr_fx6a_gaussian;
    uint2 p = gl_GlobalInvocationID.xy;
    int2 tsize = int2(target.get_width(), target.get_height());
    bool _34 = p.x >= uint(tsize.x);
    bool _45;
    if (!_34)
    {
        _45 = p.y >= uint(tsize.y);
    }
    else
    {
        _45 = _34;
    }
    if (_45)
    {
        return;
    }
    int2 ssize = int2(source.get_width(), source.get_height());
    float4 sum = float4(0.0);
    float weight = 0.0;
    int _73 = -int(_67.a.radius);
    float _87;
    int2 _116;
    float4 _151;
    for (int i = _73; i <= int(_67.a.radius); i++)
    {
        if (i == 0)
        {
            _87 = 1.0;
        }
        else
        {
            _87 = exp((-float(i * i)) / ((2.0 * _67.a.sigma) * _67.a.sigma));
        }
        float w = _87;
        if (_67.a.vertical != 0u)
        {
            _116 = int2(0, i);
        }
        else
        {
            _116 = int2(i, 0);
        }
        int2 q = int2(p) + _116;
        bool _132 = all(q >= int2(0));
        bool _140;
        if (_132)
        {
            _140 = q.x < ssize.x;
        }
        else
        {
            _140 = _132;
        }
        bool _148;
        if (_140)
        {
            _148 = q.y < ssize.y;
        }
        else
        {
            _148 = _140;
        }
        bool inside = _148;
        if (inside)
        {
            _151 = source.read(uint2(q), 0);
        }
        else
        {
            _151 = float4(0.0);
        }
        float4 s = _151;
        bool _162 = _67.a.tint == 0u;
        bool _170;
        if (!_162)
        {
            _170 = s.w > 0.0;
        }
        else
        {
            _170 = _162;
        }
        if (_170)
        {
            sum += (s * w);
            weight += w;
        }
    }
    float4 _186;
    if (weight > 0.0)
    {
        _186 = sum / float4(weight);
    }
    else
    {
        _186 = float4(0.0);
    }
    float4 result = _186;
    bool _197 = _67.a.tint != 0u;
    bool _203;
    if (_197)
    {
        _203 = _67.a.vertical != 0u;
    }
    else
    {
        _203 = _197;
    }
    if (_203)
    {
        if (_67.a.rgba == 553648127u)
        {
            result = float4(0.12549020349979400634765625) + (result * 0.8745098114013671875);
        }
        else
        {
            float alpha = float(_67.a.rgba >> uint(24)) / 255.0;
            float3 rgb = float3(float(_67.a.rgba & 255u), float((_67.a.rgba >> uint(8)) & 255u), float((_67.a.rgba >> uint(16)) & 255u)) / float3(255.0);
            result = float4(rgb * alpha, alpha) + (result * (1.0 - alpha));
        }
    }
    target.write(result, uint2(int2(p)));
}


// shaders/out/fx6a.vert.metal
namespace zr_fx6a_vs {


struct fx6a_vs_out
{
    float2 v_uv [[user(locn0)]];
    float4 gl_Position [[position]];
};

}
vertex zr_fx6a_vs::fx6a_vs_out fx6a_vs(uint gl_VertexIndex [[vertex_id]])
{
    using namespace zr_fx6a_vs;
    fx6a_vs_out out = {};
    uint id = uint(int(gl_VertexIndex));
    float2 p = float2(float(id & 1u), float(id >> 1u));
    out.gl_Position = float4((p.x * 2.0) - 1.0, (p.y * 2.0) - 1.0, 0.0, 1.0);
    out.v_uv = p;
    out.gl_Position.y = -(out.gl_Position.y);    // Invert Y-axis for Metal
    return out;
}


// shaders/out/fx6a_copy.frag.metal
namespace zr_fx6a_copy {


struct fx6a_copy_out
{
    float4 outColor [[color(0)]];
};

struct fx6a_copy_in
{
    float2 v_uv [[user(locn0)]];
};

}
fragment zr_fx6a_copy::fx6a_copy_out fx6a_copy(zr_fx6a_copy::fx6a_copy_in in [[stage_in]], texture2d<float> source [[texture(0)]], sampler sourceSmplr [[sampler(0)]])
{
    using namespace zr_fx6a_copy;
    fx6a_copy_out out = {};
    out.outColor = source.sample(sourceSmplr, in.v_uv);
    return out;
}


// shaders/out/effect.vert.metal
namespace zr_effect_vs {


struct EffectPush
{
    float2 frame;
    float2 origin;
    float2 size;
    float2 local;
};

struct effect_vs_out
{
    float2 zr_local [[user(locn0)]];
    float4 gl_Position [[position]];
};

}
vertex zr_effect_vs::effect_vs_out effect_vs(constant zr_effect_vs::EffectPush& push [[buffer(0)]], uint gl_VertexIndex [[vertex_id]])
{
    using namespace zr_effect_vs;
    effect_vs_out out = {};
    uint id = uint(int(gl_VertexIndex));
    float2 corner = float2(float(id & 1u), float(id >> 1u));
    out.zr_local = push.local + (corner * push.size);
    float2 p = push.origin + (corner * push.size);
    out.gl_Position = float4(((p / push.frame) * 2.0) - float2(1.0), 0.0, 1.0);
    out.gl_Position.y = -(out.gl_Position.y);    // Invert Y-axis for Metal
    return out;
}


