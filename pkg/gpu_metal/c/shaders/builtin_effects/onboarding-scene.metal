#pragma clang diagnostic ignored "-Wmissing-prototypes"

#include <metal_stdlib>
#include <simd/simd.h>

using namespace metal;

// Full-window first-run scene: a landscape of cells with robots on it. One place, four times of day; `phase` moves between them.
// Buffer 0: EffectBuiltins (48 B). Buffer 1: SceneParams (64 B, 16 u32 words).

struct EffectBuiltins
{
    float2 zr_size;
    float zr_scale;
    float zr_time;
    float2 zr_origin;
    float2 zr_target;
    float4 zr_layer;
};

struct SceneParams
{
    float4 a; // time_override (< 0 uses zr_time), phase 0..3, unused, reveal 0..1
    float4 b; // accent rgb, accent mix
    float4 c; // pointer: xy in points of the box, presence 0..1, stir 0..1 (written by the engine every frame)
    float4 d; // light 0..1 (0 dark look, 1 as painted), grain, recede 0..1 (the scene calms down behind a panel), unused
};

// The pointer as the scene uses it.
struct Hand
{
    float2 at;   // points
    float2 lean; // -1..1 over the box, for parallax
    float on;    // presence, less while the scene is receded
    float stir;
};

struct effect_onboarding_scene_out { float4 zr_color [[color(0)]]; };
struct effect_onboarding_scene_in { float2 zr_local [[user(locn0)]]; };

#define INL static inline __attribute__((always_inline))

INL float h21(float2 p)
{
    float3 q = fract(float3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
INL float vnoise(float2 p)
{
    float2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(h21(i), h21(i + float2(1, 0)), f.x), mix(h21(i + float2(0, 1)), h21(i + float2(1, 1)), f.x), f.y);
}
INL float fbm(float2 p) { return 0.5 * vnoise(p) + 0.3 * vnoise(p * 2.03 + 7.1) + 0.2 * vnoise(p * 4.1 + 3.7); }
INL float3 pick4(float3 a, float3 b, float3 c, float3 d, float ph)
{
    float3 r = mix(a, b, smoothstep(0.0, 1.0, ph));
    r = mix(r, c, smoothstep(1.0, 2.0, ph));
    return mix(r, d, smoothstep(2.0, 3.0, ph));
}
INL float pick4f(float a, float b, float c, float d, float ph) { return pick4(float3(a), float3(b), float3(c), float3(d), ph).x; }

// ---------------------------------------------------------------- the landscape

INL float ridge(float x, float k, float t) { return fbm(float2(x * (1.1 + 0.5 * k) + k * 11.3 + t * 0.006 * (k + 1.0), k * 3.1)); }

// 9x9 robots, one row per 9 bits, top first.
constant uint ROBOTS[3][9] = {
    { 0x010, 0x010, 0x07C, 0x0FE, 0x0FE, 0x0FE, 0x07C, 0x028, 0x06C },
    { 0x044, 0x028, 0x0FE, 0x0FE, 0x0FE, 0x0FE, 0x054, 0x054, 0x000 },
    { 0x000, 0x07C, 0x0FE, 0x192, 0x1FF, 0x0FE, 0x0BA, 0x082, 0x0C6 },
};

INL float3 pixels(float2 p, float2 sz, float ph, float t, constant SceneParams& u, Hand hand, float reveal)
{
    float cell = 9.0;
    float2 id = floor(p / cell), f = fract(p / cell) - 0.5;
    // Everything about the hand is the same over one cell.
    float2 hv = (id + 0.5) * cell - hand.at;
    float hd = length(hv);
    float near = hand.on * exp(-hd * hd / (120.0 * 120.0));
    float wave = hand.on * hand.stir * exp(-hd / 210.0) * sin(hd * 0.055 - t * 9.0);
    float2 tile_id = id;
    id = floor(id - hv / max(hd, 1.0) * (near * 2.4 + wave * 1.6) + 0.5);
    float2 g = sz / cell;
    float2 q = (id + 0.5) * cell / sz.y;
    float asp = sz.x / sz.y;
    float3 top = pick4(float3(0.38, 0.56, 0.90), float3(0.47, 0.50, 0.74), float3(0.22, 0.17, 0.42), float3(0.018, 0.020, 0.045), ph);
    float3 hor = pick4(float3(0.96, 0.86, 0.82), float3(1.00, 0.73, 0.40), float3(0.94, 0.45, 0.42), float3(0.095, 0.105, 0.26), ph);
    float3 sun = pick4(float3(1.0, 0.97, 0.86), float3(1.0, 0.90, 0.52), float3(1.0, 0.62, 0.36), float3(0.88, 0.90, 1.0), ph);
    float dith = (h21(id) - 0.5) * 0.10;
    float yy = saturate(q.y / 0.74 + dith);
    float3 c = mix(top, hor, pow(yy, 1.5));
    float2 sc = float2(asp * 0.70, pick4f(0.42, 0.50, 0.62, 0.22, ph) + (1.0 - reveal) * 0.6) - hand.lean * 0.014;
    float r = length(q - sc);
    float R = pick4f(0.13, 0.155, 0.185, 0.062, ph);
    c = mix(c, sun, exp(-max(r - R, 0.0) * 6.0) * pick4f(0.45, 0.55, 0.50, 0.22, ph));
    // The nearest hill hides what is behind it, so the search goes from near to far and the sky is painted only where no hill is. `ridge` stays
    // within 0..1: above `highest` there is no line of this hill, whatever the noise says.
    int hill = -1;
    float line = 0.0;
    for (int k = 3; k >= 0; k--)
    {
        float fk = float(k);
        float highest = 0.60 + fk * 0.095 - 0.22 * 0.66 * (1.0 - fk * 0.16) - 2.0 * cell / sz.y;
        if (q.y < highest) continue;
        line = 0.60 + fk * 0.095 - 0.22 * (ridge(q.x, fk, t) - 0.35) * (1.0 - fk * 0.16) + (1.0 - reveal) * (0.5 + 0.15 * fk);
        line = floor(line * sz.y / cell) * cell / sz.y;
        if (q.y >= line) { hill = k; break; }
    }
    if (hill < 0)
    {
        // Clouds in long steps.
        float cl = fbm(float2(q.x * 1.5 + t * 0.020, q.y * 7.0));
        c = mix(c, mix(hor, float3(1.0), 0.45), smoothstep(0.56, 0.70, cl + dith) * (1.0 - smoothstep(0.42, 0.62, q.y)) * pick4f(0.60, 0.50, 0.32, 0.03, ph));
        if (r < R + dith * 0.10) c = sun;
        float star = step(0.9925, h21(id + 17.0)) * (1.0 - smoothstep(0.35, 0.62, q.y)) * step(R + 0.02, r) * smoothstep(1.9, 3.0, ph);
        c += star * (0.55 + 0.45 * sin(t * 1.6 + h21(id) * 40.0));
    }
    float3 front = pick4(float3(0.17, 0.36, 0.33), float3(0.25, 0.27, 0.15), float3(0.13, 0.09, 0.20), float3(0.020, 0.026, 0.050), ph);
    front = mix(front, u.b.xyz * 0.30, u.b.w);
    if (hill >= 0)
    {
        float fk = float(hill);
        float3 hc = mix(hor * 0.80, front, 0.32 + 0.226 * fk);
        float lip = step(q.y, line + 1.5 * cell / sz.y);
        hc = mix(hc, sun, lip * exp(-fabs(q.x - sc.x) * 2.6) * pick4f(0.50, 0.75, 0.70, 0.35, ph));
        hc *= 1.0 + (h21(id + fk * 31.0) - 0.5) * 0.12;
        // Lights in the valley when it gets dark: somebody is still working.
        float win = step(0.984, h21(id * 1.7 + fk * 5.0)) * step(line + 0.02, q.y) * smoothstep(1.4, 2.7, ph);
        hc = mix(hc, float3(1.0, 0.78, 0.40), win * (0.65 + 0.35 * sin(t * 0.8 + h21(id) * 30.0)));
        c = hc;
    }
    // Robots walk along the front ridge, two cells per pixel.
    for (int k = 0; k < 3; k++)
    {
        float fk = float(k);
        float px = 1.0;
        float path = fract(0.46 + fk * 0.125 + step(1.5, fk) * 0.10 + t * 0.0060 * (1.0 + 0.3 * fk));
        float cx = floor(path * (g.x + 30.0)) - 15.0;
        // Outside its nine columns a robot needs no ground to stand on.
        if (id.x < cx || id.x >= cx + 9.0) continue;
        float wx = (cx + 9.0) * cell / sz.y;
        float ground = 0.60 + 3.0 * 0.095 - 0.22 * (ridge(wx, 3.0, t) - 0.35) * 0.52 + (1.0 - reveal) * 0.95;
        float gy = floor(ground * sz.y / cell);
        // They walk, and jump when the hand comes by.
        float seen = hand.on * exp(-pow((hand.at.x / cell - cx - 4.5) / 26.0, 2.0));
        float hop = step(0.0, sin(t * 5.0 + fk * 2.0)) + floor(4.0 * seen * hand.stir * fabs(sin(t * 7.0 + fk)));
        float2 lc = floor((id - float2(cx, gy - 9.0 * px - hop + 1.0)) / px);
        if (lc.x >= 0.0 && lc.x < 9.0 && lc.y >= 0.0 && lc.y < 9.0)
        {
            // Their eyes follow the hand.
            float look = seen > 0.05 ? sign(hand.at.x / cell - cx - 4.5) : 0.0;
            lc.x -= (k < 2 && lc.y == (k == 0 ? 4.0 : 3.0) && lc.x > 1.0 && lc.x < 7.0) ? look : 0.0;
            if ((k == 0 && lc.y == 4.0 && (lc.x == 3.0 || lc.x == 5.0)) || (k == 1 && lc.y == 3.0 && (lc.x == 3.0 || lc.x == 5.0)) || (k == 2 && lc.y == 3.0 && lc.x > 1.0 && lc.x < 7.0))
            {
                // Eyes blink now and then, and light up at night.
                float open = step(0.06, fract(t * 0.21 + fk * 0.37));
                c = mix(float3(0.10, 0.09, 0.13), float3(1.0, 0.92, 0.62), smoothstep(1.6, 2.8, ph));
                c = mix(float3(0.10, 0.09, 0.13), c, open);
                continue;
            }
            uint row = ROBOTS[k][int(lc.y)];
            if ((row >> uint(8 - int(lc.x))) & 1u)
            {
                float3 tint = k == 0 ? float3(0.98, 0.56, 0.35) : (k == 1 ? float3(0.45, 0.78, 0.66) : float3(0.66, 0.60, 0.98));
                c = tint * pick4f(1.0, 0.96, 0.86, 0.80, ph) * (lc.y < 3.0 ? 1.08 : 0.94);
            }
        }
    }
    // Each cell is a small tile with a soft corner; under the hand it turns into a lit bead.
    float lift = saturate(near + 0.7 * wave);
    float cr = mix(0.20, 0.44, lift);
    float2 b = fabs(f) - mix(0.5, 0.455, lift) + cr;
    float d = length(max(b, 0.0)) - cr;
    float tile = 1.0 - smoothstep(-0.10, 0.02, d);
    float spark = step(0.90, h21(tile_id + 3.0)) * near;
    c = mix(c, mix(c, mix(sun, u.b.xyz, u.b.w), 0.45), saturate(0.42 * lift + 0.45 * spark));
    c *= mix(mix(0.86, 0.60, lift), 1.0 + 0.10 * lift, tile);
    c += (0.030 + 0.10 * lift) * smoothstep(0.1, -0.5, f.y) * tile * (0.3 + c);
    return c;
}

// ---------------------------------------------------------------- frame

fragment effect_onboarding_scene_out effect_onboarding_scene(
    effect_onboarding_scene_in in [[stage_in]],
    constant EffectBuiltins& b [[buffer(0)]],
    constant SceneParams& u [[buffer(1)]])
{
    effect_onboarding_scene_out out = {};
    float2 sz = max(b.zr_size, float2(1.0));
    float2 p = in.zr_local;
    float t = u.a.x >= 0.0 ? u.a.x : b.zr_time;
    float ph = clamp(u.a.y, 0.0, 3.0);
    float rv = saturate(u.a.w);
    rv = 1.0 - pow(1.0 - rv, 3.0);
    float rec = saturate(u.d.z);

    Hand hand;
    hand.at = u.c.xy;
    hand.on = u.c.z * mix(1.0, 0.22, rec);
    hand.stir = u.c.w;
    hand.lean = (u.c.xy / sz * 2.0 - 1.0) * hand.on;

    float3 col = pixels(p, sz, ph, t, u, hand, rv);

    // Behind a panel the picture keeps its colours and loses its contrast.
    float3 calm = pick4(float3(0.60, 0.68, 0.86), float3(0.72, 0.58, 0.56), float3(0.44, 0.28, 0.44), float3(0.042, 0.047, 0.110), ph);
    col = mix(col, calm, 0.42 * rec);
    float2 uv = p / sz;
    float vig = 1.0 - 0.20 * smoothstep(0.45, 1.05, length((uv - 0.5) * float2(1.0, 0.9)) * 1.25);
    col *= vig;
    col *= mix(0.0, 1.0, smoothstep(0.0, 0.35, saturate(u.a.w)));
    col += (h21(p * b.zr_scale + fract(t)) - 0.5) * u.d.y;
    out.zr_color = float4(saturate(col), 1.0);
    return out;
}
