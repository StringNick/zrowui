---
name: zrowui-shaders
description: Custom GLSL fragment shaders in a zrowui Blood app. Covers `@param` headers, ahead-of-time compilation with `zrowui shaders` (plus optional `spirv-opt`), `LiveEffect.of_shader` auto-registration and backdrop detection, driving uniforms/images/pointer, runtime editing, and platform caching caveats. Use when an app draws with its own shader, or a shader is missing or slow on one platform. For video shaders see zrowui-film-graphics, for built-in glass see zrowui-style.
---

# Custom shaders

One `.glsl` file per shader, compiled ahead of time with typed Blood parameters and zero-boilerplate registration.

## Steps

1. Create `shaders/<name>.glsl` in your package with optional `// @param` headers at the top and `vec4 effect(vec2 p)`. No `#version`, no uniforms, no `main`.
2. Run `zrowui shaders <package>` to generate `<package>/shaders.gen.blood`. Commit both files. Re-run after changing any `.glsl` file.
3. Add `Dep { name: "zrowui_render", allow_ffi: true, caps: [.Fs] }` to `package.blood` from the same location as `zrowui_ui`. Remove any `Grant` for `zrowui_render`.
4. Build words with `<PascalName>Params { ... }.to_words()` and attach `LiveEffect.of_shader(<name>_shader(), move words)` on a node (`-` in the filename becomes `_`). It auto-registers before first draw and sets backdrop capture from static `uses_backdrop` analysis.
5. Read `sess.shader_error()` after the frame. It is empty on success.
6. Run `zrowui shaders <package> --check` in CI. It needs no compilers.

```glsl
// shaders/tint.glsl
// @param ink color = 0.2, 0.4, 1.0, 0.3
vec4 effect(vec2 p) {
    return vec4(mix(zr_backdrop(p).rgb, ink.rgb, ink.a), 1.0);
}
```

```blood
let words = TintParams { ink: [0.2f32, 0.4f32, 1.0f32, 0.3f32] }.to_words()
let tinted = zrowui_ui.box_view<Msg>(style, []).with_live_effect(
    zrowui_ui.LiveEffect.of_shader(tint_shader(), move words).eased(TINT_INK_WORD, 200.0f32),
)
```

Complete example and test: `app/guide_examples/shader.blood`, `app/guide_examples/shaders/lens.glsl`, `app/guide_examples/guide_tests.blood`.

## Typed `@param` headers

Syntax at the top of a `.glsl` file (blank lines and `//` comments may precede or sit between them; parsing stops at the first code line):

```glsl
// @param center vec2 = 100.0, 90.0
// @param radius float = 60.0
// @param tint vec4 = 0.35, 0.65, 1.0, 0.15
```

| GLSL type | Blood field type | Width |
| --- | --- | --- |
| `float`, `f32` | `f32` | 1 |
| `vec2` | `[f32; 2]` | 2 |
| `vec3` | `[f32; 3]` | 3 |
| `vec4`, `color` | `[f32; 4]` | 4 |

- Params pack deterministically into `zr_word(0)..zr_word(15)` (64 floats max) without splitting across a `vec4` boundary.
- `#define <name> (zr_word(slot).swizzle)` is injected right before `#line 1` (and `#undef` after the body on Metal), so user line numbers stay exact on GLSL ES 3.00, Vulkan GLSL 310 es, and MSL (HLSL is generated from debug-stripped SPIR-V without `#line` directives).
- For each shader with `@param` lines, `shaders.gen.blood` emits `<PascalName>Params`, `<PascalName>Params.to_words(p)`, and scalar word index constants `<UPPER>_<PARAM>_WORD: u32` for `.eased(...)`, `.following(...)`, `.revealed(...)`, `.running(...)`, and `.with_pointer(...)`.
- `.glsl` files without `@param` keep working unchanged; `shaders.gen.blood` still emits `uses_backdrop` and `uses_images`.

## What a body reads

| Name | Meaning |
| --- | --- |
| `p` | Point inside the node, in points from top-left |
| `zr_size`, `zr_scale`, `zr_time` | Node size in points, pixels per point, clock seconds (`.clocked(reduced_s)`) |
| `zr_word(i)` | `vec4` uniform slot `i` (`0..15`), zero if omitted |
| `zr_backdrop(p)` | Pixels drawn under point `p` (sets `uses_backdrop: true` automatically) |
| `zr_image0(uv)`, `zr_image1(uv)` | Uploaded textures from `.with_images(a, b)`, `uv` in `0..1` (sets `uses_images: true`) |

Output is premultiplied RGBA replacing what was under the node. For translucent output mix yourself: `c + zr_backdrop(p) * (1.0 - c.a)`.

Comment stripping (`//` and `/* ... */`) runs before matching standalone built-in sampler identifiers (`zr_backdrop`/`zr_tex_backdrop`, `zr_image0`/`zr_tex_image0`, `zr_image1`/`zr_tex_image1`), so macro aliases such as `#define samplePage zr_backdrop` still enable capture conservatively. Opaque shaders automatically omit backdrop capture (`FX_INPUT_NONE`). Calling `.with_images(a, b)` on `LiveEffect.of_shader` preserves `FX_INPUT_BACKDROP` whenever `shader.uses_backdrop` is true.

## Platform compilation and caching

| Platform | Bundled in `BuiltShader` | Compiled on user machine |
| --- | --- | --- |
| Linux, Android | Packed SPIR-V (`spirv-opt -O --strip-debug` if installed) | Driver machine code (cached on disk + `zrowui-pipelines`) |
| macOS, iOS | Prebuilt `.metallib` archives when `zrowui shaders` runs on a Mac with Xcode `xcrun metal` | Render pipeline cached on disk in `MTLBinaryArchive`; if `.metallib` is absent or stale, Metal compiles MSL via `newLibraryWithSource` on startup before checking the archive |
| iOS simulator | MSL source generated from `body` (no `.metallib` loaded) | Runtime MSL compile via `newLibraryWithSource` (no `MTLBinaryArchive` disk cache on Simulator) |
| Web | GLSL body | Full WebGL 2 GLSL compile on demand |
| Windows | HLSL SM 5.1 (no `#line` directives) | `d3dcompiler_47.dll` compiles once to `.dxbc` and `ID3D12PipelineLibrary` caches compiled PSOs on disk in `%LOCALAPPDATA%\zrowui\pipeline-cache` |

- Required tools: `glslang` and `spirv-cross` in `--tools DIR`, `PATH`, `~/.cache/zrowui/shader-tools/<tag>/bin`, or legacy `~/.cache/zrowui/shader-tools/bin`. When not found and a pinned SHA-256 is bundled for the host platform, `zrowui shaders` downloads and SHA-256-verifies them into `~/.cache/zrowui/shader-tools/<tag>/bin` automatically (set `ZROWUI_NO_DOWNLOAD=1` or pass `--tools DIR` to disable auto-download; manual install still works as fallback). `--check` never looks for or downloads tools.
- Optional tool: `spirv-opt` in the same search path runs `spirv-opt -O --strip-debug` before packing SPIR-V and is skipped gracefully when absent.
- macOS and iOS: because macOS and iOS apps are built on a Mac anyway, running `zrowui shaders` on a Mac with Xcode's `xcrun metal` prebuilds `.metallib` for `macosx` and `iphoneos`. iOS Simulator compiles MSL at runtime. If `xcrun metal` is absent or `shaders.gen.blood` came from Linux/Windows without re-running on Mac, Metal falls back to compiling MSL via `newLibraryWithSource` and caches the resulting pipeline in the shared disk `MTLBinaryArchive`.
- Windows: `BuiltShader` ships HLSL SM 5.1 with no `#line` source directives. At runtime, `d3dcompiler_47.dll` compiles it once to DXBC and caches the `.dxbc` blob plus compiled `ID3D12PipelineLibrary` PSOs (`zrowui-pso-v1-*.bin`) on disk under `%LOCALAPPDATA%\zrowui\pipeline-cache` (or `ZROWUI_PIPELINE_CACHE_DIR`).
- `--release` folds out bytes for other OS targets (Apple keeps macOS and iOS); `--dev` carries all.
- On Linux/Android windows, SPIR-V compiles on a worker thread (first frame waits up to 0.25 s; later frames leave the node plain until ready). On macOS, iOS, Windows, and all headless runs, first draw waits. Measure cold Linux startup with `XDG_CACHE_HOME=$(mktemp -d)`.

## Registration options

| Situation | API |
| --- | --- |
| Shipped shader from `zrowui shaders` | `LiveEffect.of_shader(<name>_shader(), words)` (auto-registers, sets `inputs`) |
| Eager prewarm or legacy name-only call | `sess.register_built_shader(<name>_shader())` + `LiveEffect.new("<name>", words)` |
| Live-edited text at runtime | `sess.register_shader_body(name, body)` (Metal and Web only) |
| Hand-written per-backend sources | `sess.register_shader_sources(name, ShaderSources { msl, hlsl, glsl })` (not Vulkan) |

## Traps

- **Shadowing a `@param` name with a local variable.** Because `@param` injects a macro `#define`, `float radius = ...` fails when `radius` is a param. Name the local variable differently (e.g. `float r = radius * ...`).
- **Reserved param names.** Do not name params with Blood keywords (`fn`, `let`, `struct`, etc.), `zr_*`, `p`, `effect`, `main`, GLSL swizzles (1..4 chars from `xyzw`, `rgba`, or `stpq`), or Metal keywords (`thread`, `device`, `constant`, `new`, `delete`, etc.). Case-insensitive duplicates (`gain`/`Gain`) and colliding generated names (`fog2`/`fog-2`) are rejected.
- **New source text per value.** Recompiling text is slow; put animated values in `@param` / `words`.
- **Clicks blocked under the node.** Add `.pointer_events(.None)` to the shader node style.
- **Budget drops in large windows.** Live effects and glass share 8 passes and 64 MiB of temporary textures per frame. Read `shader_error()` for the layer size and reason; opaque shaders without `zr_backdrop` or `zr_tex_backdrop` automatically skip the backdrop copy.
- **Body works on Web but fails on Metal.** Metal compiles the body inside a struct: no `out`/`inout` params, no uniforms, no GLSL array constructors like `uint[9](..)`.
- **`LiveEffect.new` + `.with_images` drops backdrop.** Legacy `LiveEffect.new` still clears `FX_INPUT_BACKDROP` on `.with_images`; either use `LiveEffect.of_shader` or set `e.inputs |= zrowui_core_anim.FX_INPUT_BACKDROP`.
- **Swapping shader text under an existing name.** With `LiveEffect.new`, change a word alongside re-registering so the reconciler marks the slot dirty.
