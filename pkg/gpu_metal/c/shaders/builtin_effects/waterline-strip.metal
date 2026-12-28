#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

// Faithful Metal port of zrow2 waterline-strip.effect.glsl (interface version 2).
// Buffer 0: EffectBuiltins (48 B). Buffer 1: WaterlineStrip (80 B, 20 u32 words).
// Texture/Sampler 0: zr_backdrop.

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
    float4 caps;  // front centre x, back centre x, pill half length (width / 2 - radius), radius
    float4 shape; // centre y, height lost at full stretch (DIP), inner edge width (DIP), ring width (DIP)
    float4 fill;  // lens body, opaque RGB
    float4 edge;  // inner edge RGB and alpha (alpha 0: none)
    float4 shade; // contact shadow offset y, blur, alpha; ring alpha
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
float4 zr_backdrop_at(float2 p, texture2d<float> zr_backdrop, sampler zr_backdropSmplr, constant EffectBuiltins& b)
{
    float2 uv = (b.zr_origin + ((p - b.zr_layer.xy) * b.zr_scale)) / max(b.zr_target, float2(1.0));
    return zr_backdrop.sample(zr_backdropSmplr, uv);
}

static inline __attribute__((always_inline))
float lens_sdf(float2 p, constant WaterlineStrip& u)
{
    float r = u.caps.w;
    float gap = fabs(u.caps.x - u.caps.y);
    float stretch = clamp(gap / max(2.0 * (u.caps.z + r), 1.0), 0.0, 1.0);
    float ry = max(r - 0.5 * u.shape.y * stretch, 0.5);
    float reach = u.caps.z + 0.5 * gap + (r - ry);
    float2 q = float2(max(0.0, fabs(p.x - 0.5 * (u.caps.x + u.caps.y)) - reach), p.y - u.shape.x);
    return mix(1000.0, length(q) - ry, step(1.0, r));
}

fragment effect_waterline_strip_out effect_waterline_strip(
    effect_waterline_strip_in in [[stage_in]],
    constant EffectBuiltins& b [[buffer(0)]],
    constant WaterlineStrip& u [[buffer(1)]],
    texture2d<float> zr_backdrop [[texture(0)]],
    sampler zr_backdropSmplr [[sampler(0)]])
{
    effect_waterline_strip_out out = {};
    float2 p = in.zr_local;
    float scale = max(b.zr_scale, 1e-4);
    float4 original = zr_backdrop_at(p, zr_backdrop, zr_backdropSmplr, b);
    float aa = 0.5 / scale;
    float d = lens_sdf(p, u);
    float mask = 1.0 - smoothstep(-aa, aa, d);
    float blur = max(u.shade.y, 1e-4);
    float contact = u.shade.z * (1.0 - smoothstep(-blur, blur, lens_sdf(p - float2(0.0, u.shade.x), u)));
    float ring = u.shade.w * (1.0 - smoothstep(u.shape.w - aa, u.shape.w + aa, d));
    float shadow = (1.0 - (1.0 - contact) * (1.0 - ring)) * (1.0 - mask);
    float4 under = float4(original.xyz * (1.0 - shadow), original.w + shadow * (1.0 - original.w));
    float rim = smoothstep(-u.shape.z - aa, -u.shape.z + aa, d);
    float3 body = mix(u.fill.xyz, u.edge.xyz, u.edge.w * rim);
    out.zr_color = under * (1.0 - mask) + float4(body, 1.0) * mask;
    return out;
}
