// The renderer's fragment stage without its outputs and entry point, shared by render.frag (`ps`) and render_replace.frag (`ps_replace`).
// The renderer's fragment stage, the port of `ps` in gpu/metal/render.metal (docs/decisions/shaders.md), line for line: the comments
// there are the reference for the math, the comments here say where the port differs. The fragment shader computes coverage from
// signed distances. Colors are straight sRGB, premultiplied in the shader, and blended in sRGB space (no gamma conversion, no
// dithering except for center-sampled bitmaps). Reference for the math: MyGo internal/gpu/metal/shader.metal
// (MIT), at e96d628062a8bccff7a1b220a7dbd0eede37f366: continuous corners, shadows with the casting box cut out and inner shadows, borders
// painted over the fill with CSS inner radii, per-side and dashed borders, linear/conic gradients with stops (sRGB or Oklab mixing),
// stripes. Rounded clips, glyphs and the instance layout are ours. Radii are signed as in MyGo: a negative radius is a continuous corner.
//
// Differences from the MSL, all of form only: MSL `saturate` is `clamp(x, 0, 1)`, `select(a, b, c)` is `mix(a, b, c)`, `as_type<float>`
// is `uintBitsToFloat`, a `thread` reference is an `out`/`inout` parameter, a texture `read` is `texelFetch`, a picture `sample` is
// `textureLod(.., 0)` (each level is a texture of one level; an explicit level needs no derivatives in non-uniform control flow), and the
// picture level array is read through `levelSize` / `levelTexel`, a switch whose every case indexes the array with a literal (draws of one
// batch may sample different levels, so the index is not uniform; a literal index needs neither VK_EXT_descriptor_indexing's non-uniform
// indexing nor dynamic indexing of sampled image arrays, which the Vulkan 1.1 floor does not guarantee: docs/decisions/vulkan.md
// "Device selection"). Metal indexes `imageLevels[lod]` directly; the result is the same texel.
#ifndef ZROWUI_RENDER_FRAG_GLSL
#define ZROWUI_RENDER_FRAG_GLSL

#include "render_common.glsl"

// Specialization constants: the fragment function compiled for the instances a batch holds (render/batch.zig `class_*`, one bit each,
// the same indices), so the code of paths a batch never takes, and the registers they would need, are not in its pipeline. A constant
// a pipeline leaves unset is true (the general pipeline, class 0).
layout(constant_id = kCont_ID) const bool kCont = true;       // some instance has continuous corners (own or in its clip shape)
layout(constant_id = kFillExt_ID) const bool kFillExt = true; // fills with extension rows: paints, per-side or dashed borders
layout(constant_id = kBorder_ID) const bool kBorder = true;   // fills with a uniform plain border
layout(constant_id = kShadow_ID) const bool kShadow = true;   // shadows
layout(constant_id = kGlyph_ID) const bool kGlyph = true;     // glyphs
layout(constant_id = kClip_ID) const bool kClip = true;       // draws cut by a clip shape
layout(constant_id = kImage_ID) const bool kImage = true;     // pictures (class bit 7; bit 6 is the blend state, not a constant)

layout(set = 0, binding = 1) uniform texture2D maskAtlas;
layout(set = 0, binding = 2) uniform texture2D colorAtlas;
// Set 1: the picture a batch samples (one set per picture, docs/decisions/vulkan.md "Descriptors"), level k at k, and its sampler
// (linear, clamp to edge; immutable in the set layout).
layout(set = 1, binding = 0) uniform texture2D imageLevels[image_levels];
layout(set = 1, binding = 1) uniform sampler imageSampler;

layout(location = 0) in vec2 v_p;
layout(location = 1) in vec2 v_tex;
layout(location = 2) flat in uint v_inst;

float sat(float x) { return clamp(x, 0.0, 1.0); }
vec2 sat(vec2 x) { return clamp(x, 0.0, 1.0); }
vec3 sat(vec3 x) { return clamp(x, 0.0, 1.0); }

bool any4(bvec4 a, bvec4 b, bvec4 c) {
    return any(bvec4(uvec4(a) & uvec4(b) & uvec4(c)));
}

float sdRoundRect(vec2 p, vec4 rect, vec4 radii) {
    vec2 h = rect.zw * 0.5;
    vec2 q = p - rect.xy - h;
    float r = q.x < 0.0 ? (q.y < 0.0 ? radii.x : radii.w) : (q.y < 0.0 ? radii.y : radii.z);
    vec2 a = abs(q) - h + r;
    return length(max(a, vec2(0.0))) + min(max(a.x, a.y), 0.0) - r;
}

// Identity draws keep the reference's one-pixel distance ramp; only projected
// draws normalize drawing-space distances to the framebuffer footprint.
float coverage(float d, bool projected) { return sat(0.5 - d / (projected ? max(fwidth(d), 1e-6) : 1.0)); }

const float contExtent = 1.528665;
// glslang folds `contExtent - 1.0` in higher precision (+1 ULP) than float32 `1.528665f - 1.0f` (`0.52866495` rounds identically).
const float contExtentMinusOne = 0.52866495;

struct ContCorner {
    float r, e, eff, cx, cy;
};

ContCorner contCorner(float r, float rh, float rv, float w, float h) {
    ContCorner c;
    c.r = r;
    c.e = contExtent * r;
    c.cx = sat((contExtent - w / max(r + rh, 1e-6)) / contExtentMinusOne);
    c.cy = sat((contExtent - h / max(r + rv, 1e-6)) / contExtentMinusOne);
    c.eff = c.e + (r - c.e) * max(c.cx, c.cy);
    return c;
}

float contDist(ContCorner c, float u, float v) {
    vec2 a = max(1.0 - vec2(u, v) / c.e, vec2(0.0));
    float l = length(a);
    float hi = max(a.x, a.y);
    float rho = hi > 0.0 ? min(min(a.x, a.y) / hi, 1.0) : 0.0;
    float p = (((-0.926054 * rho + 3.15601) * rho - 3.64122) * rho + 1.26803) * rho + 0.268531;
    float f1 = l + 1.0 - 1.0 / (1.0 - rho * rho * min(l, 1.0) * p);
    float f2 = length(max(a * contExtent - contExtentMinusOne, vec2(0.0))) * 0.654166 + 0.345834;
    float s = a.y > a.x ? 1.0 : -1.0;
    float w = sat(0.5 - s + s * rho);
    float fx = f1 + (f2 - f1) * c.cx, fy = f1 + (f2 - f1) * c.cy;
    return min(max(c.eff - u, c.eff - v), 0.0) + c.e * (fx + (fy - fx) * w - 1.0);
}

float contInset(ContCorner c, float v) {
    if (v >= c.e || c.r <= 0.0) {
        return 0.0;
    }
    float lo = v < c.r ? c.r - sqrt(v * (2.0 * c.r - v)) : 0.0;
    float hi = c.e - sqrt(v * (2.0 * c.e - v));
    float dlo = contDist(c, lo, v), dhi = contDist(c, hi, v);
    if (dlo <= 0.0) {
        return lo;
    }
    if (dhi >= 0.0) {
        return hi;
    }
    int side = 0;
    for (int n = 0; n < 5; n++) {
        float m = (lo * dhi - hi * dlo) / (dhi - dlo);
        float dm = contDist(c, m, v);
        if (dm > 0.0) {
            lo = m;
            dlo = dm;
            if (side == 1) {
                dhi *= 0.5;
            }
            side = 1;
        } else {
            hi = m;
            dhi = dm;
            if (side == -1) {
                dlo *= 0.5;
            }
            side = -1;
        }
    }
    return (lo * dhi - hi * dlo) / (dhi - dlo);
}

float areaCoverage(vec2 p, vec4 rect, bool projected) {
    if (!projected) {
        vec2 c = sat(min(rect.xy + rect.zw, p + 0.5) - max(rect.xy, p - 0.5));
        return c.x * c.y;
    }
    vec2 footprint = max(fwidth(p), vec2(1e-6));
    vec2 c = sat((min(rect.xy + rect.zw, p + footprint * 0.5) - max(rect.xy, p - footprint * 0.5)) / footprint);
    return c.x * c.y;
}

float contValue(vec2 p, vec4 rect, ContCorner c[4], out bool curved) {
    vec4 d = vec4(p - rect.xy, rect.xy + rect.zw - p); // left, top, right, bottom
    vec4 u = d.xzzx, v = d.yyww;
    float value = max(max(-d.x, -d.y), max(-d.z, -d.w));
    curved = false;
    for (int i = 0; i < 4; i++) {
        if (c[i].r > 0.0 && u[i] < c[i].e && v[i] < c[i].e) {
            value = max(value, contDist(c[i], u[i], v[i]));
            curved = true;
        }
    }
    return value;
}

float contCoverage(vec2 p, vec4 rect, vec4 r, bool projected) {
    vec4 d4 = vec4(p - rect.xy, rect.xy + rect.zw - p);
    vec4 er = contExtent * r;
    uvec4 act = uvec4(lessThan(d4.xzzx, er)) & uvec4(lessThan(d4.yyww, er)) & uvec4(greaterThan(r, vec4(0.0)));
    uint cnt = act.x + act.y + act.z + act.w;
    if (cnt == 0u) {
        return areaCoverage(p, rect, projected);
    }
    if (!projected && cnt == 1u) {
        const float eps = 0.125;
        uvec4 near = uvec4(lessThan(d4.xzzx, er + eps)) & uvec4(lessThan(d4.yyww, er + eps)) & uvec4(greaterThan(r, vec4(0.0)));
        if (near.x + near.y + near.z + near.w == 1u) {
            ContCorner c;
            float uk, vk, sx, sy;
            if (act.x != 0u) {
                c = contCorner(r.x, r.y, r.w, rect.z, rect.w);
                uk = d4.x;
                vk = d4.y;
                sx = 1.0;
                sy = 1.0;
            } else if (act.y != 0u) {
                c = contCorner(r.y, r.x, r.z, rect.z, rect.w);
                uk = d4.z;
                vk = d4.y;
                sx = -1.0;
                sy = 1.0;
            } else if (act.z != 0u) {
                c = contCorner(r.z, r.w, r.y, rect.z, rect.w);
                uk = d4.z;
                vk = d4.w;
                sx = -1.0;
                sy = -1.0;
            } else {
                c = contCorner(r.w, r.z, r.x, rect.z, rect.w);
                uk = d4.x;
                vk = d4.w;
                sx = 1.0;
                sy = -1.0;
            }
            float edge = max(max(-d4.x, -d4.y), max(-d4.z, -d4.w));
            float d = max(edge, contDist(c, uk, vk));
            if (abs(d) > 2.0) {
                return d < 0.0 ? 1.0 : 0.0;
            }
            const float h = 1.0 / 16.0;
            float u1 = uk + sx * h;
            float edgeX = max(max(-(d4.x + h), -d4.y), max(-(d4.z - h), -d4.w));
            float dx = (u1 < c.e && vk < c.e) ? max(edgeX, contDist(c, u1, vk)) : edgeX;
            float v1 = vk + sy * h;
            float edgeY = max(max(-d4.x, -(d4.y + h)), max(-d4.z, -(d4.w - h)));
            float dy = (uk < c.e && v1 < c.e) ? max(edgeY, contDist(c, uk, v1)) : edgeY;
            return sat(0.5 - d * h / max(abs(dx - d) + abs(dy - d), 1e-6));
        }
    }
    ContCorner c[4] = ContCorner[4](
        contCorner(r.x, r.y, r.w, rect.z, rect.w),
        contCorner(r.y, r.x, r.z, rect.z, rect.w),
        contCorner(r.z, r.w, r.y, rect.z, rect.w),
        contCorner(r.w, r.z, r.x, rect.z, rect.w));
    bool curved, ignored;
    float d = contValue(p, rect, c, curved);
    if (!curved) {
        return areaCoverage(p, rect, projected);
    }
    if (projected) return coverage(d, true);
    if (abs(d) > 2.0) {
        return d < 0.0 ? 1.0 : 0.0;
    }
    const float h = 1.0 / 16.0;
    float dx = contValue(p + vec2(h, 0.0), rect, c, ignored);
    float dy = contValue(p + vec2(0.0, h), rect, c, ignored);
    return sat(0.5 - d * h / max(abs(dx - d) + abs(dy - d), 1e-6));
}

float rectCoverage(vec2 p, vec4 rect, vec4 radii, bool projected) {
    if (kCont && any(lessThan(radii, vec4(0.0)))) {
        return contCoverage(p, rect, -radii, projected);
    }
    vec2 q = p - rect.xy - rect.zw * 0.5;
    float r = q.x < 0.0 ? (q.y < 0.0 ? radii.x : radii.w) : (q.y < 0.0 ? radii.y : radii.z);
    if (r > 0.0) {
        return coverage(sdRoundRect(p, rect, radii), projected);
    }
    return areaCoverage(p, rect, projected);
}

// Error function, Abramowitz and Stegun 7.1.27.
vec2 erf2(vec2 x) {
    vec2 s = sign(x);
    vec2 a = abs(x);
    x = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;
    x *= x;
    return s - s / (x * x);
}

float gaussian(float x, float sigma) {
    return exp(-(x * x) / (2.0 * sigma * sigma)) / (2.50662827463 * sigma);
}

float shadowX(float x, float y, float sigma, float corner, vec2 h, bool continuous, ContCorner cc) {
    float curved;
    if (continuous) {
        float v = h.y - abs(y);
        curved = h.x;
        if (v < cc.e) {
            vec2 lo = 0.5 + 0.5 * erf2((x + vec2(-(h.x - cc.e), h.x - cc.e)) * (sqrt(0.5) / sigma));
            vec2 hi = 0.5 + 0.5 * erf2((x + vec2(-h.x, h.x)) * (sqrt(0.5) / sigma));
            if (lo.y - lo.x == hi.y - hi.x) return hi.y - hi.x;
            curved = h.x - contInset(cc, v);
        }
    } else {
        float delta = min(h.y - corner - abs(y), 0.0);
        curved = (delta < 0.0) ? (h.x - corner + sqrt(max(0.0, corner * corner - delta * delta))) : h.x;
    }
    vec2 integral = 0.5 + 0.5 * erf2((x + vec2(-curved, curved)) * (sqrt(0.5) / sigma));
    return integral.y - integral.x;
}

// Each end of a horizontal slice can meet a different corner. A large
// radius can extend past the vertical midpoint of the casting box.
float shadowInset(float distance, float radius, float neighbor, float opposite, vec2 size, bool continuous) {
    if (radius == 0.0 || distance >= radius * (continuous ? contExtent : 1.0)) return 0.0;
    float v = max(distance, 0.0);
    if (continuous) return contInset(contCorner(radius, neighbor, opposite, size.x, size.y), v);
    return radius - sqrt(v * (2.0 * radius - v));
}

float asymmetricShadowX(vec2 p, vec2 h, vec4 r, float sigma, bool continuous) {
    float top = h.y + p.y, bottom = h.y - p.y;
    float left = max(shadowInset(top, r.x, r.y, r.w, 2.0 * h, continuous),
                     shadowInset(bottom, r.w, r.z, r.x, 2.0 * h, continuous));
    float right = max(shadowInset(top, r.y, r.x, r.z, 2.0 * h, continuous),
                      shadowInset(bottom, r.z, r.w, r.y, 2.0 * h, continuous));
    vec2 integral = 0.5 + 0.5 * erf2((p.x + vec2(right - h.x, h.x - left)) * (sqrt(0.5) / sigma));
    return max(0.0, integral.y - integral.x);
}

float boxShadow(vec2 p, vec4 rect, float sigma, vec4 radii) {
    vec2 h = rect.zw * 0.5;
    p -= rect.xy + h;
    float low = p.y - h.y;
    float high = p.y + h.y;
    float from_ = clamp(-3.0 * sigma, low, high);
    float to = clamp(3.0 * sigma, low, high);
    if (from_ >= to || abs(p.x) >= h.x + 8.5 * sigma) return 0.0;
    vec4 r = abs(radii);
    bool same = all(equal(r, r.xxxx));
    bool continuous = kCont && any(lessThan(radii, vec4(0.0)));
    ContCorner cc = continuous && same ? contCorner(r.x, r.x, r.x, rect.z, rect.w) : ContCorner(0.0, 0.0, 0.0, 0.0, 0.0);
    float dy = (to - from_) / 4.0;
    float y = from_ + dy * 0.5;
    float v = 0.0;
    for (int n = 0; n < 4; n++) {
        float width = same ? shadowX(p.x, p.y - y, sigma, r.x, h, continuous, cc)
                           : asymmetricShadowX(vec2(p.x, p.y - y), h, r, sigma, continuous);
        v += width * gaussian(y, sigma) * dy;
        y += dy;
    }
    return v;
}

vec3 toLinear(vec3 c) {
    vec3 a = abs(c);
    return sign(c) * mix(pow((a + 0.055) / 1.055, vec3(2.4)), a / 12.92, lessThanEqual(a, vec3(0.04045)));
}

vec3 toSRGB(vec3 c) {
    vec3 a = abs(c);
    return sign(c) * mix(1.055 * pow(a, vec3(1.0 / 2.4)) - 0.055, a * 12.92, lessThanEqual(a, vec3(0.0031308)));
}

vec3 cbrt3(vec3 v) { return sign(v) * pow(abs(v), vec3(1.0 / 3.0)); }

vec3 oklab(vec3 srgb) {
    vec3 c = toLinear(srgb);
    vec3 lms = cbrt3(vec3(0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b,
                          0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b,
                          0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b));
    return vec3(0.2104542553 * lms.x + 0.7936177850 * lms.y - 0.0040720468 * lms.z,
                1.9779984951 * lms.x - 2.4285922050 * lms.y + 0.4505937099 * lms.z,
                0.0259040371 * lms.x + 0.7827717662 * lms.y - 0.8086757660 * lms.z);
}

vec3 fromOklab(vec3 lab) {
    vec3 lms = vec3(lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z,
                    lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z,
                    lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z);
    lms = lms * lms * lms;
    return toSRGB(vec3(4.0767416621 * lms.x - 3.3077115913 * lms.y + 0.2309699292 * lms.z,
                       -1.2684380046 * lms.x + 2.6097574011 * lms.y - 0.3413193965 * lms.z,
                       -0.0041960863 * lms.x - 0.7034186147 * lms.y + 1.7076147010 * lms.z));
}

vec4 stopsAt(uint first, int n, float t, bool useOklab) {
    if (n <= 0) {
        return vec4(0.0);
    }
    vec4 a = insts[first].rect, ap = insts[first].radii;
    if (t <= ap.x) {
        return premul(a);
    }
    vec4 last = insts[first + uint(n) - 1u].rect, lastp = insts[first + uint(n) - 1u].radii;
    if (t >= lastp.x) {
        return premul(last);
    }
    vec4 b = last, bp = lastp;
    for (int i = 1; i < n - 1; i++) {
        vec4 c = insts[first + uint(i)].rect, cp = insts[first + uint(i)].radii;
        if (t < cp.x) {
            b = c;
            bp = cp;
            break;
        }
        a = c;
        ap = cp;
    }
    float f = sat((t - ap.x) / max(bp.x - ap.x, 1e-6));
    float alpha = mix(a.a, b.a, f);
    if (!useOklab) {
        return vec4(mix(a.rgb * a.a, b.rgb * b.a, f), alpha);
    }
    if (alpha <= 0.0) {
        return vec4(0.0);
    }
    vec3 rgb = fromOklab(mix(ap.yzw * a.a, bp.yzw * b.a, f) / alpha);
    return vec4(sat(rgb) * alpha, alpha);
}

vec4 paint(vec2 p, float mode, vec4 rect, vec4 c1, vec4 c2, vec4 g, uint stops, int n, bool projected) {
    if (mode < 0.5) {
        return premul(c1);
    }
    if (mode > 3.5) {
        float t;
        if (mode < 5.5) {
            vec2 d = g.zw - g.xy;
            t = dot(p - g.xy, d) / max(dot(d, d), 0.0001);
        } else {
            vec2 d = p - g.xy;
            t = (atan(d.x, -d.y) - g.z) * 0.15915494309189535;
            t -= floor(t);
        }
        return stopsAt(stops, n, t, (mode > 4.5 && mode < 5.5) || mode > 6.5);
    }
    if (mode < 2.5) {
        vec2 d = g.zw - g.xy;
        float t = sat(dot(p - g.xy, d) / max(dot(d, d), 0.0001));
        float a = mix(c1.a, c2.a, t);
        if (mode < 1.5) {
            return vec4(mix(c1.rgb * c1.a, c2.rgb * c2.a, t), a);
        }
        vec3 lab = mix(oklab(c1.rgb) * c1.a, oklab(c2.rgb) * c2.a, t);
        if (a <= 0.0) {
            return vec4(0.0);
        }
        vec3 rgb = fromOklab(lab / a);
        return vec4(sat(rgb) * a, a);
    }
    float s = dot(p - rect.xy, g.xy);
    float phase = s - g.w * floor(s / g.w);
    float cov = coverage(min(max(-phase, phase - g.z), g.w - phase), projected);
    return premul(c1) * cov + premul(c2) * (1.0 - cov);
}

float dash(vec2 p, vec4 rect, vec4 w, bool projected) {
    vec2 q = p - rect.xy;
    float s, len, bw;
    int side = borderSide(p, rect, w);
    if (side == 0) {
        s = q.x;
        len = rect.z;
        bw = w.x;
    } else if (side == 1) {
        s = q.y;
        len = rect.w;
        bw = w.y;
    } else if (side == 2) {
        s = rect.z - q.x;
        len = rect.z;
        bw = w.z;
    } else {
        s = rect.w - q.y;
        len = rect.w;
        bw = w.w;
    }
    float n = max(1.0, floor((len / (3.0 * bw) + 1.0) * 0.5 + 0.5));
    float period = 6.0 * bw;
    n += n * period <= len ? 1.0 : 0.0;
    n -= (n - 1.0) * period > len ? 1.0 : 0.0;
    float seg = len / (2.0 * n - 1.0);
    float k = floor(s / seg);
    float f = s - k * seg;
    float edge = min(f, seg - f);
    return coverage(k - 2.0 * floor(k * 0.5) < 0.5 ? -edge : edge, projected);
}

// dots returns how much of a dotted border (style v42 outlineStyle dotted) shows at p: each side, which the pixel belongs to as for dash, carries a whole
// number of round dots one width across, centred in equal cells of about two widths along the side.
float dots(vec2 p, vec4 rect, vec4 w, bool projected) {
    vec2 q = p - rect.xy;
    float s, len, bw, d;
    int side = borderSide(p, rect, w);
    if (side == 0) {
        s = q.x;
        len = rect.z;
        bw = w.x;
        d = q.y;
    } else if (side == 1) {
        s = q.y;
        len = rect.w;
        bw = w.y;
        d = rect.z - q.x;
    } else if (side == 2) {
        s = rect.z - q.x;
        len = rect.z;
        bw = w.z;
        d = rect.w - q.y;
    } else {
        s = rect.w - q.y;
        len = rect.w;
        bw = w.w;
        d = q.x;
    }
    float n = max(1.0, floor(len / (2.0 * bw) + 0.5));
    float seg = len / n;
    float f = s - seg * floor(s / seg) - 0.5 * seg;
    float r = 0.5 * bw;
    return coverage(length(vec2(f, d - r)) - r, projected);
}

vec4 innerRadii(vec4 inner, vec4 radii, vec4 w) {
    vec4 r = max(abs(radii) - max(vec4(w.x, w.x, w.z, w.z), vec4(w.w, w.y, w.y, w.w)), vec4(0.0));
    float f = 1.0;
    float s = r.x + r.y;
    if (s > inner.z && s > 0.0) f = min(f, inner.z / s);
    s = r.w + r.z;
    if (s > inner.z && s > 0.0) f = min(f, inner.z / s);
    s = r.x + r.w;
    if (s > inner.w && s > 0.0) f = min(f, inner.w / s);
    s = r.y + r.z;
    if (s > inner.w && s > 0.0) f = min(f, inner.w / s);
    r = max(r * f, vec4(0.0));
    return any(lessThan(radii, vec4(0.0))) ? -r : r;
}

// The size and a sample of level `lod` (at most image_levels - 1) of the batch's picture: one case per level, each indexing the array with
// a literal (see the header), the last level in `default`. gpu/shader_layout.zig pins image_levels at 14 (levels up to 8192).
vec2 levelSize(uint lod) {
    switch (lod) {
    case 0u: return vec2(textureSize(imageLevels[0], 0));
    case 1u: return vec2(textureSize(imageLevels[1], 0));
    case 2u: return vec2(textureSize(imageLevels[2], 0));
    case 3u: return vec2(textureSize(imageLevels[3], 0));
    case 4u: return vec2(textureSize(imageLevels[4], 0));
    case 5u: return vec2(textureSize(imageLevels[5], 0));
    case 6u: return vec2(textureSize(imageLevels[6], 0));
    case 7u: return vec2(textureSize(imageLevels[7], 0));
    case 8u: return vec2(textureSize(imageLevels[8], 0));
    case 9u: return vec2(textureSize(imageLevels[9], 0));
    case 10u: return vec2(textureSize(imageLevels[10], 0));
    case 11u: return vec2(textureSize(imageLevels[11], 0));
    case 12u: return vec2(textureSize(imageLevels[12], 0));
    default: return vec2(textureSize(imageLevels[image_levels - 1u], 0));
    }
}

vec4 levelTexel(uint lod, vec2 uv) {
    switch (lod) {
    case 0u: return textureLod(sampler2D(imageLevels[0], imageSampler), uv, 0.0);
    case 1u: return textureLod(sampler2D(imageLevels[1], imageSampler), uv, 0.0);
    case 2u: return textureLod(sampler2D(imageLevels[2], imageSampler), uv, 0.0);
    case 3u: return textureLod(sampler2D(imageLevels[3], imageSampler), uv, 0.0);
    case 4u: return textureLod(sampler2D(imageLevels[4], imageSampler), uv, 0.0);
    case 5u: return textureLod(sampler2D(imageLevels[5], imageSampler), uv, 0.0);
    case 6u: return textureLod(sampler2D(imageLevels[6], imageSampler), uv, 0.0);
    case 7u: return textureLod(sampler2D(imageLevels[7], imageSampler), uv, 0.0);
    case 8u: return textureLod(sampler2D(imageLevels[8], imageSampler), uv, 0.0);
    case 9u: return textureLod(sampler2D(imageLevels[9], imageSampler), uv, 0.0);
    case 10u: return textureLod(sampler2D(imageLevels[10], imageSampler), uv, 0.0);
    case 11u: return textureLod(sampler2D(imageLevels[11], imageSampler), uv, 0.0);
    case 12u: return textureLod(sampler2D(imageLevels[12], imageSampler), uv, 0.0);
    default: return textureLod(sampler2D(imageLevels[image_levels - 1u], imageSampler), uv, 0.0);
    }
}

// Android's BitmapDrawable uses bilinear filtering with ordered dithering.
// Hardware filter weights can be quantized before the RGB8 rounding step.
// Interpolate in float and use the framebuffer's 8x8 Bayer threshold once.
vec4 centerBitmapColor(vec2 uv, vec2 size) {
    vec2 texel = clamp(uv * size - 0.5, vec2(0.0), size - 1.0);
    ivec2 a = ivec2(floor(texel)), b = min(a + 1, ivec2(size) - 1);
    vec4 c00 = texelFetch(imageLevels[0], a, 0);
    vec4 c10 = texelFetch(imageLevels[0], ivec2(b.x, a.y), 0);
    vec4 c01 = texelFetch(imageLevels[0], ivec2(a.x, b.y), 0);
    vec4 c11 = texelFetch(imageLevels[0], b, 0);
    // Leave translucent samples on the premultiplied hardware blend path.
    if (min(min(c00.a, c10.a), min(c01.a, c11.a)) < 1.0) return levelTexel(0u, uv);
    vec2 f = fract(texel);
    vec3 rgb = mix(mix(c00.rgb, c10.rgb, f.x), mix(c01.rgb, c11.rgb, f.x), f.y);
    ivec2 p = ivec2(floor(gl_FragCoord.xy + push.target_origin));
    int rank = 0;
    for (int bit = 0; bit < 3; ++bit) {
        rank = (rank << 2) | ((((p.x ^ p.y) >> bit) & 1) << 1) | ((p.x >> bit) & 1);
    }
    return vec4(floor(rgb * 255.0 + (float(rank) + 0.5) / 64.0) / 255.0, 1.0);
}

// Only for exact center ties on a sloping edge shortened by an integer clip.
// Android software Canvas starts the clipped edge in 26.6 and steps x in
// 16.16 per scanline. Keep x relative to the sample to preserve the low bits.
bool clippedBitmapTie(vec2 p, vec2 a, vec2 b, vec2 span, bool right, bool inside) {
    if (a.x == b.x || a.y == b.y) return inside;
    vec2 xs = clamp(vec2(a.x, b.x), span.x, span.y);
    if (xs.x == xs.y || all(equal(xs, vec2(a.x, b.x)))) return inside;
    vec2 ys = vec2(a.y, b.y) + (xs - vec2(a.x, b.x)) * ((b.y - a.y) / (b.x - a.x));
    vec2 start = trunc(64.0 * (a.y < b.y ? vec2(xs.x, ys.x) : vec2(xs.y, ys.y)));
    vec2 end = trunc(64.0 * (a.y < b.y ? vec2(xs.y, ys.y) : vec2(xs.x, ys.x)));
    if (end.y <= start.y) return inside;
    float first = floor((start.y + 32.0) / 64.0) + 0.5;
    float stepX = trunc((end.x - start.x) * 65536.0 / (end.y - start.y));
    float offset = start.x - 64.0 * p.x + floor(stepX * (64.0 * first - start.y) / 65536.0);
    float delta = offset * 1024.0 + stepX * (p.y - first);
    return right ? delta >= 0.0 : delta < 0.0;
}

// `cov` receives the picture's rounded-rectangle coverage: the colour is returned times it, as before, and the replace composite
// (render_replace.frag) needs the coverage alone.
vec4 shadeImage(Inst i, float own, out float cov) {
    vec4 uvr = insts[v_inst + 1u].rect;
    vec2 uv = v_tex;
    uint lod = min(uint(i.extra), image_levels - 1u);
    vec2 size = levelSize(lod);
    vec2 lo = min(uvr.xy, uvr.zw), hi = max(uvr.xy, uvr.zw);
    if ((i.border & image_pixelated) != 0u) {
        vec2 dtex = fwidth(uv);
        vec2 tc = uv * size - 0.5;
        vec2 f0 = floor(tc);
        vec2 f = sat((tc - f0 - 0.5) / clamp(dtex * size, 1e-5, 1.0) + 0.5);
        uv = (f0 + f + 0.5) / size;
    }
    uv = clamp(uv, lo + 0.5 / size, hi - 0.5 / size);
    vec4 c = i.border == image_center_edges && lod == 0u ? centerBitmapColor(uv, size) : levelTexel(lod, uv);
    bool projected = (i.clip & kWorld) != 0u;
    if ((i.border & image_r8) != 0u) c = vec4(0.0, 0.0, 0.0, c.r);
    if ((i.border & image_template) != 0u) {
        Inst e = insts[v_inst + 1u];
        if (e.extra > 0.5 && e.extra != 3.0) {
            bool atop = (e.border & 1u) != 0u;
            vec4 g = paint(v_p, e.extra, i.rect, atop ? insts[v_inst + 2u].rect : i.color, e.color, e.radii, v_inst + 3u, int(e.border >> 8), projected);
            vec4 ink = premul(i.color);
            c = (atop ? vec4(g.rgb * ink.a + ink.rgb * (1.0 - g.a), ink.a) : g) * c.a;
        } else {
            c = vec4(i.color.rgb * i.color.a * c.a, i.color.a * c.a);
        }
    } else {
        c *= i.color.a; // plain pictures ride white (tints only templates); the opacity multiplies in `main`
    }
    if ((i.border & image_center_edges) != 0u) {
        // The unexpanded quad already tests pixel centers. Affine quads have a
        // fringe so ties follow the bitmap's half-open bounds even after skew
        // or reflection. Test in device space to avoid interpolated UV drift.
        cov = 1.0;
        if (projected) {
            Inst m = insts[(i.clip & kRow) - 1u];
            if (all(equal(m.radii.zw, vec2(0.0))) && m.color.x == 1.0) {
                vec2 x = vec2(m.rect.x, m.rect.w);
                vec2 y = vec2(m.rect.y, m.radii.x);
                vec2 center = floor(gl_FragCoord.xy + push.target_origin) + 0.5;
                vec2 translation = vec2(m.rect.z, m.radii.y);
                vec2 p = center - translation;
                float det = x.x * y.y - x.y * y.x;
                vec2 q = sign(det) * vec2(p.x * y.y - p.y * y.x, x.x * p.y - x.y * p.x);
                vec2 low = i.rect.xy * abs(det), high = (i.rect.xy + i.rect.zw) * abs(det);
                bool inside = all(greaterThanEqual(q, low)) && all(lessThan(q, high));
                if (m.color.z < m.color.w) {
                    vec2 origin = translation + x * i.rect.x + y * i.rect.y;
                    if ((q.y == low.y || q.y == high.y) && q.x > low.x && q.x < high.x) {
                        vec2 a = origin + (q.y == low.y ? 0.0 : i.rect.w) * y;
                        inside = clippedBitmapTie(center, a, a + i.rect.z * x, m.color.zw, (x.y * det > 0.0) == inside, inside);
                    } else if ((q.x == low.x || q.x == high.x) && q.y > low.y && q.y < high.y) {
                        vec2 a = origin + (q.x == low.x ? 0.0 : i.rect.z) * x;
                        inside = clippedBitmapTie(center, a, a + i.rect.w * y, m.color.zw, (y.y * det < 0.0) == inside, inside);
                    }
                }
                cov = inside ? 1.0 : 0.0;
            }
        }
    } else {
        cov = own;
    }
    return c * cov;
}

vec2 shapeMap(vec2 p, vec3 i0, vec3 i1, vec3 i2, out bool ok) {
    vec3 h = vec3(p, 1.0);
    float hz = dot(i2, h);
    ok = hz > 0.0;
    float w = ok ? hz : 1.0;
    vec2 q = vec2(dot(i0, h), dot(i1, h)) / w;
    return ok ? q : vec2(0.0);
}

vec2 footprintOf(vec2 q, vec3 i0, vec3 i1, vec3 i2, float hz) {
    vec2 jx = vec2(i0.x - q.x * i2.x, i0.y - q.x * i2.y) / hz;
    vec2 jy = vec2(i1.x - q.y * i2.x, i1.y - q.y * i2.y) / hz;
    return max(vec2(abs(jx.x) + abs(jx.y), abs(jy.x) + abs(jy.y)), vec2(1e-6));
}

float deviceLength(vec2 n, vec2 q, vec3 i0, vec3 i1, vec3 i2, float hz) {
    vec2 g = vec2((i0.x - q.x * i2.x) * n.x + (i1.x - q.y * i2.x) * n.y, (i0.y - q.x * i2.y) * n.x + (i1.y - q.y * i2.y) * n.y) / hz;
    return length(g);
}

vec2 sdRoundRectNormal(vec2 p, vec4 rect, vec4 radii) {
    vec2 h = rect.zw * 0.5;
    vec2 q = p - rect.xy - h;
    float r = q.x < 0.0 ? (q.y < 0.0 ? radii.x : radii.w) : (q.y < 0.0 ? radii.y : radii.z);
    vec2 a = abs(q) - h + r;
    vec2 sg = vec2(q.x < 0.0 ? -1.0 : 1.0, q.y < 0.0 ? -1.0 : 1.0);
    if (a.x > 0.0 || a.y > 0.0) return normalize(max(a, vec2(0.0))) * sg;
    return a.x > a.y ? vec2(sg.x, 0.0) : vec2(0.0, sg.y);
}

float footprintArea(vec2 q, vec4 rect, vec2 fp) {
    vec2 c = sat((min(rect.xy + rect.zw, q + fp * 0.5) - max(rect.xy, q - fp * 0.5)) / fp);
    return c.x * c.y;
}

float cross2(vec2 a, vec2 b) { return a.x * b.y - a.y * b.x; }

bool halfLine(float alpha, float beta, inout float t0, inout float t1) {
    float r = -alpha / (beta == 0.0 ? 1.0 : beta);
    t0 = mix(t0, max(t0, r), beta > 0.0);
    t1 = mix(t1, min(t1, r), beta < 0.0);
    return beta != 0.0 || alpha >= 0.0;
}

float boxSpan(vec2 a, vec2 d, float x0, float y0, float x1, float y1) {
    float t0 = 0.0, t1 = 1.0;
    bool k0 = halfLine(a.x - x0, d.x, t0, t1);
    bool k1 = halfLine(x1 - a.x, -d.x, t0, t1);
    bool k2 = halfLine(a.y - y0, d.y, t0, t1);
    bool k3 = halfLine(y1 - a.y, -d.y, t0, t1);
    return k0 && k1 && k2 && k3 && t1 > t0 ? t1 - t0 : 0.0;
}

float quadSpan(vec2 p, vec2 e, vec2 q0, vec2 q1, vec2 q2, vec2 q3, float s) {
    float t0 = 0.0, t1 = 1.0;
    bool k0 = halfLine(s * cross2(q1 - q0, p - q0), s * cross2(q1 - q0, e), t0, t1);
    bool k1 = halfLine(s * cross2(q2 - q1, p - q1), s * cross2(q2 - q1, e), t0, t1);
    bool k2 = halfLine(s * cross2(q3 - q2, p - q2), s * cross2(q3 - q2, e), t0, t1);
    bool k3 = halfLine(s * cross2(q0 - q3, p - q3), s * cross2(q0 - q3, e), t0, t1);
    return k0 && k1 && k2 && k3 && t1 > t0 ? t1 - t0 : 0.0;
}

float quadBoxShare(vec2 p0, vec2 p1, vec2 p2, vec2 p3, vec4 rect) {
    vec2 o = 0.25 * (p0 + p1 + p2 + p3);
    vec2 q0 = p0 - o, q1 = p1 - o, q2 = p2 - o, q3 = p3 - o;
    float det = cross2(q1 - q0, q3 - q0);
    float s = det < 0.0 ? -1.0 : 1.0;
    float x0 = rect.x - o.x, y0 = rect.y - o.y, x1 = rect.x + rect.z - o.x, y1 = rect.y + rect.w - o.y;
    float sum = 0.5 * s * boxSpan(q0, q1 - q0, x0, y0, x1, y1) * cross2(q0, q1 - q0);
    sum += 0.5 * s * boxSpan(q1, q2 - q1, x0, y0, x1, y1) * cross2(q1, q2 - q1);
    sum += 0.5 * s * boxSpan(q2, q3 - q2, x0, y0, x1, y1) * cross2(q2, q3 - q2);
    sum += 0.5 * s * boxSpan(q3, q0 - q3, x0, y0, x1, y1) * cross2(q3, q0 - q3);
    vec2 b0 = vec2(x0, y0), b1 = vec2(x1, y0), b2 = vec2(x1, y1), b3 = vec2(x0, y1);
    sum += 0.5 * quadSpan(b0, b1 - b0, q0, q1, q2, q3, s) * cross2(b0, b1 - b0);
    sum += 0.5 * quadSpan(b1, b2 - b1, q0, q1, q2, q3, s) * cross2(b1, b2 - b1);
    sum += 0.5 * quadSpan(b2, b3 - b2, q0, q1, q2, q3, s) * cross2(b2, b3 - b2);
    sum += 0.5 * quadSpan(b3, b0 - b3, q0, q1, q2, q3, s) * cross2(b3, b0 - b3);
    return sat(abs(sum) / abs(det));
}

float boxCoverage(vec2 dp, vec2 q, vec4 rect, vec2 fp, bool axis, vec3 i0, vec3 i1, vec3 i2, float hz) {
    if (axis) return footprintArea(q, rect, fp);
    bool ok0, ok1, ok2, ok3;
    vec2 q0 = shapeMap(dp + vec2(-0.5, -0.5), i0, i1, i2, ok0);
    vec2 q1 = shapeMap(dp + vec2(0.5, -0.5), i0, i1, i2, ok1);
    vec2 q2 = shapeMap(dp + vec2(0.5, 0.5), i0, i1, i2, ok2);
    vec2 q3 = shapeMap(dp + vec2(-0.5, 0.5), i0, i1, i2, ok3);
    bool affine = i2.x == 0.0 && i2.y == 0.0;
    if (affine && ok0 && ok1 && ok2 && ok3 && abs(cross2(q1 - q0, q3 - q0)) > 1e-12) return quadBoxShare(q0, q1, q2, q3, rect);
    vec4 sharp = vec4(0.0);
    float sd = sdRoundRect(q, rect, sharp);
    float g = deviceLength(sdRoundRectNormal(q, rect, sharp), q, i0, i1, i2, hz);
    return sat(0.5 - sd / max(g, 1e-6));
}

float shapeCoverage(vec2 dp, Inst a, Inst b) {
    vec3 i0 = a.color.xyz;
    vec3 i1 = vec3(a.color.w, a.extra, b.rect.x);
    vec3 i2 = b.rect.yzw;
    vec4 rect = a.rect;
    bool ok;
    vec2 q = shapeMap(dp, i0, i1, i2, ok);
    float hz = dot(i2, vec3(dp, 1.0));
    if (!ok || !(dot(b.radii.xyz, vec3(q, 1.0)) > 0.0)) return 0.0;
    vec2 fp = footprintOf(q, i0, i1, i2, hz);
    bool axis = i0.y == 0.0 && i1.x == 0.0 && i2.x == 0.0 && i2.y == 0.0;
    // Adjacent picture masks share a half-open edge. Independent AA there
    // would blend the background twice (50% + 50% source-over = 75%).
    // Test the same device-space plane in both clips, retaining AA outside.
    if (b.color.w != 0.0) {
        bool high = dot(b.color.xyz, vec3(dp, 1.0)) >= 0.0;
        if (high != (b.color.w > 0.0)) return 0.0;
        int d = abs(b.color.w) == 1.0 ? 0 : 1;
        float pad = 2.0 * fp[d];
        if (b.color.w > 0.0) rect[d] -= pad;
        rect[d + 2] += pad;
    }
    vec4 r4 = -a.radii;
    vec4 d4 = vec4(q - rect.xy, rect.xy + rect.zw - q);
    if (any(lessThan(a.radii, vec4(0.0)))) {
        // Beside its corners a continuous shape is the box below.
        if (any4(lessThan(d4.xzzx, contExtent * r4), lessThan(d4.yyww, contExtent * r4), greaterThan(r4, vec4(0.0)))) {
            ContCorner c[4] = ContCorner[4](
                contCorner(r4.x, r4.y, r4.w, rect.z, rect.w),
                contCorner(r4.y, r4.x, r4.z, rect.z, rect.w),
                contCorner(r4.z, r4.w, r4.y, rect.z, rect.w),
                contCorner(r4.w, r4.z, r4.x, rect.z, rect.w));
            bool curved, ignored;
            float d = contValue(q, rect, c, curved);
            if (curved) {
                if (abs(d) > 2.0 * max(fp.x, fp.y)) return d < 0.0 ? 1.0 : 0.0;
                const float step_ = 1.0 / 16.0;
                bool okx, okxb, oky, okyb;
                vec2 qx = shapeMap(dp + vec2(step_, 0.0), i0, i1, i2, okx);
                vec2 qxb = shapeMap(dp - vec2(step_, 0.0), i0, i1, i2, okxb);
                vec2 qy = shapeMap(dp + vec2(0.0, step_), i0, i1, i2, oky);
                vec2 qyb = shapeMap(dp - vec2(0.0, step_), i0, i1, i2, okyb);
                float dx = okx || okxb ? contValue(okx ? qx : qxb, rect, c, ignored) : d;
                float dy = oky || okyb ? contValue(oky ? qy : qyb, rect, c, ignored) : d;
                return sat(0.5 - d * step_ / max(abs(dx - d) + abs(dy - d), 1e-6));
            }
        }
    } else {
        vec2 c = q - rect.xy - rect.zw * 0.5;
        float r = c.x < 0.0 ? (c.y < 0.0 ? a.radii.x : a.radii.w) : (c.y < 0.0 ? a.radii.y : a.radii.z);
        if (r > 0.0) {
            bool affine = i2.x == 0.0 && i2.y == 0.0;
            vec2 offset = abs(c) - rect.zw * 0.5;
            if (affine && !(offset.x + r > 0.0 && offset.y + r > 0.0)) {
                float sd = max(offset.x, offset.y);
                float g = offset.x > offset.y ? length(i0.xy) : length(i1.xy);
                return sat(0.5 - sd * hz / max(g, 1e-6));
            }
            float sd = sdRoundRect(q, rect, a.radii);
            float g = deviceLength(sdRoundRectNormal(q, rect, a.radii), q, i0, i1, i2, hz);
            return sat(0.5 - sd / max(g, 1e-6));
        }
    }
    return boxCoverage(dp, q, rect, fp, axis, i0, i1, i2, hz);
}

float shapeFast(vec2 dp, Inst f) {
    if (f.clip == 0u) return -1.0;
    float reach = uintBitsToFloat(f.clip);
    vec2 p = vec2(f.color.x * dp.x + f.color.y * dp.y + f.color.z, f.color.w * dp.x + f.extra * dp.y + uintBitsToFloat(f.border));
    vec4 held = f.radii;
    if (p.x > held.x && p.x < held.z && p.y > held.y && p.y < held.w) return 1.0;
    vec4 rect = f.rect;
    if (p.x + reach < rect.x || p.x - reach > rect.x + rect.z || p.y + reach < rect.y || p.y - reach > rect.y + rect.w) return 0.0;
    return -1.0;
}

float analyticChain(vec2 dp, Inst m) {
    vec4 held = m.radii;
    if (held.z > held.x && held.w > held.y && dp.x > held.x && dp.x < held.z && dp.y > held.y && dp.y < held.w) return 1.0;
    uint first = m.border - 1u;
    uint count = uint(m.rect.x);
    float c = 1.0;
    for (uint k = count; k > 0u; k--) {
        uint s = k - 1u;
        uint f = first + 3u * s;
        float fast = shapeFast(dp, insts[f]);
        if (fast == 0.0) return 0.0;
        if (fast < 0.0) {
            c *= shapeCoverage(dp, insts[f + 1u], insts[f + 2u]);
            if (c <= 0.0) break;
        }
    }
    return c;
}

// The clip mask's payload byte `i` of the rows from `first`: 48 per row, the row's first 48 bytes (rect, radii, color), read as the
// little-endian words they are (`InstWords`; the MSL reads the bytes through a `uchar` pointer).
uint maskByte(uint first, uint i) {
    uint row = first + i / 48u;
    uint at = i % 48u;
    return (inst_words[row * 16u + at / 4u] >> (8u * (at % 4u))) & 0xffu;
}

float maskCoverage(vec2 pixel, Inst m) {
    uint x = uint(pixel.x);
    uint y = uint(pixel.y);
    uint first = m.border - 1u;
    uint width = uint(m.rect.z);
    if (m.extra < 0.5) return float(maskByte(first, y * width + x)) / 255.0;
    uint blocks_wide = (width + 31u) / 32u;
    uint blocks = blocks_wide * ((uint(m.rect.w) + 31u) / 32u);
    uint block = (y / 32u) * blocks_wide + x / 32u;
    uint code = maskByte(first, 4u * block) | (maskByte(first, 4u * block + 1u) << 8u) |
                (maskByte(first, 4u * block + 2u) << 16u) | (maskByte(first, 4u * block + 3u) << 24u);
    if (code == 0u) return 0.0;
    if (code == 1u) return 1.0;
    return float(maskByte(first, 4u * blocks + (code - 2u) * 1024u + (y % 32u) * 32u + x % 32u)) / 255.0;
}

struct GlyphTap { uvec2 t00; uvec2 t11; vec2 f; };
GlyphTap glyphTap(vec4 r, vec4 a, vec2 p) {
    vec2 s = (p - r.xy) * (a.zw / r.zw) - 0.5;
    vec2 fl = floor(s);
    vec2 hi = a.zw - 1.0;
    GlyphTap g;
    g.f = s - fl;
    g.t00 = uvec2(a.xy) + uvec2(clamp(fl, vec2(0.0), hi));
    g.t11 = uvec2(a.xy) + uvec2(clamp(fl + 1.0, vec2(0.0), hi));
    return g;
}
float scaledMask(vec4 r, vec4 a, vec2 p) {
    GlyphTap g = glyphTap(r, a, p);
    float c00 = texelFetch(maskAtlas, ivec2(g.t00.x, g.t00.y), 0).r, c10 = texelFetch(maskAtlas, ivec2(g.t11.x, g.t00.y), 0).r;
    float c01 = texelFetch(maskAtlas, ivec2(g.t00.x, g.t11.y), 0).r, c11 = texelFetch(maskAtlas, ivec2(g.t11.x, g.t11.y), 0).r;
    return mix(mix(c00, c10, g.f.x), mix(c01, c11, g.f.x), g.f.y);
}
vec4 scaledColor(vec4 r, vec4 a, vec2 p) {
    GlyphTap g = glyphTap(r, a, p);
    vec4 c00 = texelFetch(colorAtlas, ivec2(g.t00.x, g.t00.y), 0), c10 = texelFetch(colorAtlas, ivec2(g.t11.x, g.t00.y), 0);
    vec4 c01 = texelFetch(colorAtlas, ivec2(g.t00.x, g.t11.y), 0), c11 = texelFetch(colorAtlas, ivec2(g.t11.x, g.t11.y), 0);
    return mix(mix(c00, c10, g.f.x), mix(c01, c11, g.f.x), g.f.y);
}

// Whether the row's own shape is asked for its coverage. A blurred shadow without a second row has a falloff in its place.
bool ownShape(Inst i) {
    if (i.kind > 5.5) return kImage && (i.border & image_center_edges) == 0u;
    return i.kind < 0.5 || (kShadow && i.kind < 1.5 && (i.extra <= 0.0 || (i.clip & kExt) != 0u));
}

// Fills and shadows. A driver inlines `rectCoverage` and `boxShadow`, which are long, at every call. So the paths choose the shape and share
// one call: with a call in each path the NVIDIA driver took 2.5 s to compile this shader, and it takes 0.8 s with one (RTX 3070 Ti, 595.104).
vec4 shadeShape(Inst i, float own, bool projected, bool extended) {
    bool shadow = kShadow && i.kind > 0.5;
    // Most rows are a plain fill, and a software driver runs all that follows for them too.
    if (!shadow && !extended && !(kBorder && i.extra > 0.0)) return premul(i.color) * own;
    uint row = v_inst + 1u;
    Inst e = i;
    if (extended) e = insts[row];
    bool paints = kFillExt && extended && !shadow;
    // The second shape: the inner edge of a border, or the box a shadow is cut by or cast into.
    vec4 bw = vec4(0.0), rect = e.rect, radii = e.radii;
    bool has = shadow && extended && e.rect.z > 0.0 && e.rect.w > 0.0;
    if (!shadow) {
        if (paints) bw = e.rect;
        else if (kBorder && i.extra > 0.0) bw = vec4(i.extra);
        if (any(greaterThan(bw, vec4(0.0)))) {
            rect = paints ? vec4(i.rect.xy + bw.wx, i.rect.zw - bw.yz - bw.wx) : vec4(i.rect.xy + i.extra, i.rect.zw - 2.0 * i.extra);
            radii = innerRadii(rect, i.radii, bw);
            has = rect.z > 0.0 && rect.w > 0.0;
        }
    }
    bool blurred = shadow && i.extra > 0.0, inwards = shadow && extended && e.extra > 0.5;
    float second = has && !(blurred && inwards) ? rectCoverage(v_p, rect, radii, projected) : 0.0;
    if (shadow) {
        float cut = 1.0 - second;
        if (blurred && (inwards ? own <= 0.0 : cut <= 0.0)) return vec4(0.0);
        float fall = 0.0;
        if (blurred && (has || !inwards)) fall = boxShadow(v_p, inwards ? rect : i.rect, i.extra, inwards ? radii : i.radii);
        if (inwards) return premul(i.color) * (own * (1.0 - (blurred ? fall : second)));
        return premul(i.color) * ((blurred ? fall : own) * cut);
    }
    if (!paints) {
        if (!kBorder || i.extra <= 0.0) return premul(i.color) * own;
        vec4 b = premul(unpackUnorm4x8(i.border)) * sat(own - second);
        return b + premul(i.color) * own * (1.0 - b.a);
    }
    bool dashed = (e.border & 1u) != 0u;
    bool borderPaint = (e.border & 2u) != 0u;
    int stops = int(e.border >> 8);
    vec4 pc = paint(v_p, e.extra, i.rect, i.color, e.color, e.radii, row + 1u, stops, projected);
    vec4 res = (borderPaint ? premul(i.color) : pc) * own;
    if (any(greaterThan(bw, vec4(0.0)))) {
        float bc = sat(own - second);
        if (dashed) bc *= dash(v_p, i.rect, bw, projected);
        if ((e.border & 8u) != 0u) bc *= dots(v_p, i.rect, bw, projected); // style v42: a dotted outline (batch.zig `rowsOf` flag bit 3)
        vec4 bcol = unpackUnorm4x8(i.border);
        // Per-side colours (style v41): flag bit 2 says the colours follow the stops (batch.zig `rowsOf`), in side order.
        if ((e.border & 4u) != 0u) bcol = insts[row + 1u + uint(stops) + uint(borderSide(v_p, i.rect, bw))].color;
        vec4 b = (borderPaint ? pc * vec4(bcol.rgb * bcol.a, bcol.a) : premul(bcol)) * bc;
        res = b + res * (1.0 - b.a);
    }
    return res;
}

vec4 shade(Inst i, float own) {
    bool projected = (i.clip & kWorld) != 0u;
    bool extended = (i.clip & kExt) != 0u;
    if (i.kind < 0.5 || (kShadow && i.kind < 1.5)) return shadeShape(i, own, projected, extended);
    if (!kGlyph) return vec4(0.0);
    uvec2 t = uvec2(i.radii.xy) + uvec2(floor(v_p - i.rect.xy));
    // A rotated vector needs filtering even at 1:1. Projection alone
    // (e.g. an ancestor clip or a zoomed Canvas) does not imply rotation.
    bool scaled = (i.border & 1u) != 0u || i.rect.z != i.radii.z || i.rect.w != i.radii.w;
    if (i.kind < 2.5) {
        float cov = scaled ? scaledMask(i.rect, i.radii, v_p) : texelFetch(maskAtlas, ivec2(t), 0).r;
        if (extended) {
            Inst e = insts[v_inst + 1u];
            if (e.extra > 0.5 && e.extra != 3.0) {
                bool atop = (e.border & 1u) != 0u;
                vec4 g = paint(v_p, e.extra, i.rect, atop ? e.rect : i.color, e.color, e.radii, v_inst + 2u, int(e.border >> 8), projected);
                vec4 ink = premul(i.color);
                return (atop ? vec4(g.rgb * ink.a + ink.rgb * (1.0 - g.a), ink.a) : g) * cov;
            }
        }
        return premul(i.color) * cov;
    }
    return (scaled ? scaledColor(i.rect, i.radii, v_p) : texelFetch(colorAtlas, ivec2(t), 0)) * i.color.a; // premultiplied RGBA
}

// The draw's shape factors, Metal's `shapeFactors`: the clip chain, the mask and the composed opacity multiply the colour `c` and, with the
// same factor, the coverage `k` (the shape's coverage alone, for render_replace.frag). `c` takes exactly the multiplications render.frag's
// `main` always made, in the same order.
vec4 shapeFactors(Inst i, vec4 c, inout float k) {
    uint row = i.clip & kRow;
    if ((i.clip & kWorld) != 0u) {
        Inst m = insts[row];
        if (m.extra > 1.5) {
            float f = analyticChain(floor(gl_FragCoord.xy + push.target_origin) + 0.5, m);
            c *= f;
            k *= f;
        } else if (m.border != 0u) {
            vec2 pixel = floor(gl_FragCoord.xy + push.target_origin) - m.rect.xy;
            if (any(lessThan(pixel, vec2(0.0))) || any(greaterThanEqual(pixel, m.rect.zw))) {
                k = 0.0;
                return vec4(0.0);
            }
            float f = maskCoverage(pixel, m);
            c *= f;
            k *= f;
        }
    } else if (kClip && row != 0u) {
        uint r = row;
        for (uint q = 0u; r != 0u && q < max_clip_depth; q++) {
            Inst s = insts[r - 1u];
            float f = rectCoverage(v_p, s.rect, s.radii, false);
            c *= f;
            k *= f;
            r = s.clip & kRow;
        }
    }
    float opacity = (i.clip & kExt) != 0u ? uintBitsToFloat(insts[v_inst + 1u].clip) : 1.0;
    k *= opacity;
    return c * opacity;
}

#endif
