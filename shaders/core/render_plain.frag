// Minimal fragment shader for plain 2D UI frames: solid/rounded fills, uniform borders,
// unscaled and scaled mask/color glyphs, and non-projected circular rounded clip chains.
// Excludes continuous corners, extended fill/glyph paints/opacity, shadows, images, and
// projected transforms (WORLD_FLAG); frames using any of those use render.frag.spv.
//
// Compile (from repo root):
//   glslc --target-env=vulkan1.1 -O -fshader-stage=frag shaders/core/render_plain.frag -o pkg/gpu_vulkan/c/shaders/render_plain.frag.spv
//   spirv-opt --strip-debug pkg/gpu_vulkan/c/shaders/render_plain.frag.spv -o pkg/gpu_vulkan/c/shaders/render_plain.frag.spv
//   spirv-val pkg/gpu_vulkan/c/shaders/render_plain.frag.spv
#version 450
#extension GL_EXT_samplerless_texture_functions : require

struct Inst {
    vec4 rect;
    vec4 radii;
    vec4 color;
    float kind;
    float extra;
    uint border;
    uint clip;
};

layout(set = 0, binding = 0, std430) readonly buffer Instances { Inst insts[]; };
layout(set = 0, binding = 1) uniform texture2D maskAtlas;
layout(set = 0, binding = 2) uniform texture2D colorAtlas;

layout(location = 0) in vec2 v_p;
layout(location = 2) flat in uint v_inst;
layout(location = 0) out vec4 outColor;

// Same as premul() in zrowui packages/native/shaders/render_frag.glsl (mirrored in pkg/gpu_metal/c/shaders/zrowui.metal).
vec4 premul(vec4 c) { return vec4(c.rgb * c.a, c.a); }

// Same as non-projected circular rectCoverage(), sdRoundRect(), and areaCoverage() in zrowui packages/native/shaders/render_frag.glsl (pkg/gpu_metal/c/shaders/zrowui.metal).
float rectCoverage(vec2 p, vec4 rect, vec4 radii) {
    vec2 h = rect.zw * 0.5;
    vec2 q = (p - rect.xy) - h;
    float r = (q.x < 0.0) ? ((q.y < 0.0) ? radii.x : radii.w) : ((q.y < 0.0) ? radii.y : radii.z);
    if (r > 0.0) {
        vec2 a = abs(q) - h + vec2(r);
        float d = length(max(a, vec2(0.0))) + min(max(a.x, a.y), 0.0) - r;
        return clamp(0.5 - d, 0.0, 1.0);
    }
    vec2 c = clamp(min(rect.xy + rect.zw, p + 0.5) - max(rect.xy, p - 0.5), 0.0, 1.0);
    return c.x * c.y;
}

// Same as uniform-border innerRadii() in zrowui packages/native/shaders/render_frag.glsl (pkg/gpu_metal/c/shaders/zrowui.metal).
vec4 innerRadii(vec4 inner, vec4 radii, float bw) {
    vec4 r = max(radii - vec4(bw), vec4(0.0));
    float f = 1.0;
    float s = r.x + r.y; if (s > inner.z && s > 0.0) f = min(f, inner.z / s);
    s = r.w + r.z;       if (s > inner.z && s > 0.0) f = min(f, inner.z / s);
    s = r.x + r.w;       if (s > inner.w && s > 0.0) f = min(f, inner.w / s);
    s = r.y + r.z;       if (s > inner.w && s > 0.0) f = min(f, inner.w / s);
    return max(r * f, vec4(0.0));
}

void main() {
    Inst i = insts[v_inst];
    vec4 c;
    if (i.kind < 0.5) {
        // Same as the non-extended fill/border path of shade() in zrowui packages/native/shaders/render_frag.glsl (pkg/gpu_metal/c/shaders/zrowui.metal).
        float cov = rectCoverage(v_p, i.rect, i.radii);
        float bw = i.extra;
        if (bw <= 0.0) {
            c = premul(i.color) * cov;
        } else {
            vec4 inner = vec4(i.rect.xy + vec2(bw), i.rect.zw - vec2(2.0 * bw));
            float inner_cov = (inner.z > 0.0 && inner.w > 0.0) ? rectCoverage(v_p, inner, innerRadii(inner, i.radii, bw)) : 0.0;
            vec4 b = premul(unpackUnorm4x8(i.border)) * clamp(cov - inner_cov, 0.0, 1.0);
            c = b + premul(i.color) * cov * (1.0 - b.a);
        }
    } else {
        // Same as glyphTap(), scaledMask(), scaledColor(), and the non-extended glyph path of shade() in zrowui packages/native/shaders/render_frag.glsl (pkg/gpu_metal/c/shaders/zrowui.metal).
        bool scaled = ((i.border & 1u) != 0u) || (i.rect.z != i.radii.z) || (i.rect.w != i.radii.w);
        ivec2 t00, t11;
        vec2 f = vec2(0.0);
        if (scaled) {
            vec2 s = (v_p - i.rect.xy) * (i.radii.zw / i.rect.zw) - 0.5;
            vec2 fl = floor(s);
            f = s - fl;
            vec2 hi = i.radii.zw - 1.0;
            t00 = ivec2(uvec2(i.radii.xy) + uvec2(clamp(fl, vec2(0.0), hi)));
            t11 = ivec2(uvec2(i.radii.xy) + uvec2(clamp(fl + 1.0, vec2(0.0), hi)));
        } else {
            t00 = ivec2(uvec2(i.radii.xy) + uvec2(floor(v_p - i.rect.xy)));
            t11 = t00;
        }
        if (i.kind < 2.5) {
            float cov = texelFetch(maskAtlas, t00, 0).r;
            if (scaled) {
                float c10 = texelFetch(maskAtlas, ivec2(t11.x, t00.y), 0).r;
                float c01 = texelFetch(maskAtlas, ivec2(t00.x, t11.y), 0).r;
                float c11 = texelFetch(maskAtlas, t11, 0).r;
                cov = mix(mix(cov, c10, f.x), mix(c01, c11, f.x), f.y);
            }
            c = premul(i.color) * cov;
        } else {
            vec4 gcol = texelFetch(colorAtlas, t00, 0);
            if (scaled) {
                vec4 c10 = texelFetch(colorAtlas, ivec2(t11.x, t00.y), 0);
                vec4 c01 = texelFetch(colorAtlas, ivec2(t00.x, t11.y), 0);
                vec4 c11 = texelFetch(colorAtlas, t11, 0);
                gcol = mix(mix(gcol, c10, f.x), mix(c01, c11, f.x), f.y);
            }
            c = gcol * i.color.a;
        }
    }
    // Same as the non-projected clip chain loop of shapeFactors() in zrowui packages/native/shaders/render_frag.glsl (pkg/gpu_metal/c/shaders/zrowui.metal).
    uint r = i.clip & 0x3fffffffu;
    for (uint q = 0u; r != 0u && q < 256u; q++) {
        Inst s = insts[r - 1u];
        c *= rectCoverage(v_p, s.rect, s.radii);
        r = s.clip & 0x3fffffffu;
    }
    outColor = c;
}
