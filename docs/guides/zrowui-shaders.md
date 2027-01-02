A shader is a small program that the graphics card runs for every pixel. zrowui ships 23 built-in shaders. This guide adds a custom one, a drop of water that lies over a page and bends what is under it.

You write the shader once in GLSL. The command `zrowui shaders` generates typed Blood parameters, detects backdrop and image usage, and generates bytecode or target shader source for macOS, iOS, Linux, Android and Windows. The browser compiles the GLSL body directly.

## Write the shader

Put a `.glsl` file inside the `shaders` folder of your package. Declare optional `// @param` inputs at the top, then write `vec4 effect(vec2 p)`.

```glsl
// shaders/tint.glsl
// @param ink color = 0.2, 0.4, 1.0, 0.3
vec4 effect(vec2 p) {
    return vec4(mix(zr_backdrop(p).rgb, ink.rgb, ink.a), 1.0);
}
```

Supported parameter types are `float` (or `f32`), `vec2`, `vec3`, `vec4` and `color` (four RGBA floats from 0 to 1). Each parameter becomes a `#define` mapped to its packed uniform slot, so you reference `ink` directly in the shader body. `zr_backdrop(p)` reads what is drawn under point `p`. The full water-drop shader lives in `app/guide_examples/shaders/lens.glsl`.

## Compile it

When a pinned SHA-256 is bundled for your platform, `zrowui shaders` downloads `glslang` and `spirv-cross` automatically into `~/.cache/zrowui/shader-tools/<tag>/bin` and verifies the archive digest before extracting. Set `ZROWUI_NO_DOWNLOAD=1` or pass `--tools DIR` to opt out or override; manual installation in `PATH` or `~/.cache/zrowui/shader-tools/bin` still works as a fallback. If `spirv-opt` is also present in `--tools DIR`, `PATH` or `~/.cache/zrowui/shader-tools/bin`, `zrowui shaders` runs `spirv-opt -O --strip-debug` before packing SPIR-V. If `spirv-opt` is missing, that step is skipped.

```sh
zrowui shaders app/my_app
```

Syntax and parameter errors report your `.glsl` file name and exact line number. On success, `shaders.gen.blood` is written beside your package. Commit both the `.glsl` file and `shaders.gen.blood`. Nobody who builds the app later needs the shader compilers.

Add `zrowui_render` to the dependencies in `package.blood`, from the same source as `zrowui_ui`. If your package has a `Grant` for `zrowui_render`, remove it because a direct dependency cannot have both.

## Draw with it

Pass the generated shader and packed parameter words (`LiveEffect.of_shader(lens_shader(), LensParams { ... }.to_words())`) directly. The effect registers the shader automatically before its first draw and enables backdrop capture only when the body references `zr_backdrop` or `zr_tex_backdrop`.

```blood app/guide_examples/shader.blood#view
```

Your `App` implementation needs no registration flag or manual prewarm step. `settle` can simply read `shader_error()` to observe any compile or budget error.

```blood app/guide_examples/shader.blood#register
```

The buttons update `s.x` and `eased(LENS_CENTER_WORD, 400.0f32)` glides the drop without recompiling the shader or using magic word indices. If you want eager registration before a view mounts, `sess.register_built_shader(lens_shader())` still works.

## Test it

A headless test needs no window. It renders the page and inspects pixels.

```blood app/guide_examples/guide_tests.blood#shader-test
```

In CI, run `zrowui shaders app/my_app --check`. It needs no compilers and fails when a `.glsl` file changed or `shaders.gen.blood` was edited out of sync.

## How each platform compiles and caches shaders

Every shader compiles in two stages. First, `zrowui shaders` produces portable bytecode or target text. Second, the user's GPU driver compiles that output to machine code for the installed card and driver version. Nobody can ship driver machine code ahead of time.

- Linux and Android receive packed SPIR-V (optimized with `spirv-opt -O --strip-debug` when `spirv-opt` was available). In a window, a background thread compiles it. The first frame waits up to 0.25 s, and later frames leave the node plain until compilation finishes. Drivers cache the machine code on disk, and zrowui keeps its own Vulkan pipeline cache in `zrowui-pipelines`.
- macOS and iOS receive prebuilt `.metallib` archives when `zrowui shaders` runs on a Mac with Xcode's `xcrun metal` for each SDK (`macosx` and `iphoneos`). Because macOS and iOS apps are built on a Mac anyway, running `zrowui shaders` there prebuilds `.metallib` ahead of time. If `xcrun metal` is absent or `shaders.gen.blood` came from Linux or Windows without re-running `zrowui shaders` on a Mac, Metal falls back to compiling MSL via `newLibraryWithSource`. Compiled custom effect pipelines are cached on disk in the shared `MTLBinaryArchive` alongside core pipelines, so subsequent launches hit the archive instead of recompiling.
- iOS Simulator loads no prebuilt `.metallib` and compiles MSL at runtime via `newLibraryWithSource` (disk `MTLBinaryArchive` caching is skipped on Simulator). Web compiles the GLSL body on demand.
- Windows receives HLSL SM 5.1 (without `#line` source directives), compiled once on the user's machine via `d3dcompiler_47.dll` and cached on disk as `.dxbc` under `%LOCALAPPDATA%\zrowui\pipeline-cache` (or `ZROWUI_PIPELINE_CACHE_DIR`), while compiled graphics and compute PSOs persist on disk in a per-adapter `ID3D12PipelineLibrary` (`zrowui-pso-v1-*.bin`).

On macOS, iOS and Windows, first-draw compilation waits on that frame. Headless runs (`shot`, tests, film) wait on every platform. On Linux with an RTX 3070 Ti, the lens window opened in 1.15 s with empty caches and 0.33 to 0.39 s with warm caches (two starts each), with most of the cold time spent on built-in shaders (a window without the lens took 1.04 s).

To measure a cold start on Linux, run with empty cache folders.

```sh
XDG_CACHE_HOME=$(mktemp -d) ./my_app
```

## Edit shaders at runtime

`register_shader_body` accepts raw GLSL text while the app is running. It works on macOS, iOS and Web, for tools such as the shader lab in the showcase app. Linux, Android and Windows skip it, leave the node plain and report `zrowui shaders` in `shader_error()`.

## If something goes wrong

- **Nothing is drawn.** Check `shader_error()` after the frame. If you used `LiveEffect.new`, verify the name matches the `.glsl` filename. Prefer `LiveEffect.of_shader` so registration and resource flags stay in sync.
- **A shader disappears in a large window.** Read `shader_error()` for the layer size and reason. Shaders and glass share eight passes and 64 MiB of temporary textures per frame. A 5120×2880 backdrop takes six tiles and 56.25 MiB, and a blurred backdrop uses a half-resolution copy to avoid seams.
- **It works on Mac but not on Linux.** The shader was registered with `register_shader_body`. Compile it with `zrowui shaders` and pass it to `LiveEffect.of_shader` or `register_built_shader`.
- **Buttons under the effect ignore clicks.** The shader node receives pointer events by default. Add `.pointer_events(.None)` to its style.
- **There is a hole in the window.** Output alpha below 1 replaces what was underneath. Mix `zr_backdrop(p)` into translucent results, or return alpha 1.0 for opaque shaders.
