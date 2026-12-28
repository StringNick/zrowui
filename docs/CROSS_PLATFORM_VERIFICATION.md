# Cross-Platform Build Verification

Verified on macOS arm64 host (`Darwin arm64`) with **Blood `0.0.19` (`#54f5e63e`)**, Xcode **iOS SDK `27.0`**, **Android NDK `28.0.12433566`**, **Android SDK `35`**, and **OpenJDK `23.0.2`**.

All native unit tests across `pkg/platform_wasm`, `pkg/gpu_webgl2`, `pkg/platform_ios`, `pkg/platform_android`, `pkg/platform_linux`, and `pkg/gpu_vulkan` pass (`46/46`, `0` failed, `0` refused).

## Summary Matrix

| Target | Packages | Blood Compiler | C / ObjC / Java Shims | Status |
| --- | --- | --- | --- | --- |
| **Windows x86_64 & arm64 (Win32 + D3D12 + Vulkan)** | `pkg/platform_windows`, `pkg/gpu_d3d12`, `pkg/gpu_vulkan`, `pkg/text_engine`, `pkg/ffi_shims`, `pkg/ext`, `pkg/measure`, `pkg/zrowui_ui`, `pkg/root_abi`, `app/*` | `blood check` (53/53 packages) -> **OK**; `blood build --target windows-x64 --emit ir` & `--target windows-arm64 --emit ir` (`counter_demo`, `jobs_demo`, `gallery_demo`, `zrowui_cli`) -> **OK** (0 `.m` files, 0 `zmb_*`/`zr_mtl_*`/`zl_*` leaks) | `zig cc -target {x86_64,aarch64}-windows-gnu`: all C shims across 10 FFI packages + HarfBuzz 15.1.0 -> **0 errors**, linked into combined PE32+ DLLs (`2.58 MB` x64, `2.40 MB` arm64) | **Window run on x86_64** (Windows 11, D3D12, RTX 3070 Ti) with programs built on a Mac: typing, clipboard, wheel, menu, live resize, maximize, minimize, Alt+F4. The tests of `text_engine`, `render`, `gpu_d3d12`, `gpu_vulkan`, `engine` and `zrowui_ui` pass there. arm64 is cross-compiled only |
| **iOS arm64 (device)** | `pkg/platform_ios`, `pkg/gpu_metal` | `blood build pkg/platform_ios --target aarch64-apple-ios --emit staticlib` -> **OK** | `xcrun --sdk iphoneos clang -arch arm64 -fobjc-arc -c`: `platform_ios/c/*.c`, `uikit/*.m`, `gpu_metal/c/*.{c,m}` -> **0 errors** (11 deprecation warnings in `window_ios.m`) | **Verified** |
| **iOS arm64 (simulator)** | `pkg/platform_ios`, `pkg/gpu_metal` | `aarch64-apple-ios-sim` unsupported by Blood `0.0.19` | `xcrun --sdk iphonesimulator clang -arch arm64 -fobjc-arc -c`: all shims -> **0 errors** (11 deprecation warnings in `window_ios.m`) | **Shims Verified** (Blood target pending) |
| **Android arm64 (API 28)** | `pkg/platform_android`, `pkg/gpu_vulkan` | `blood build pkg/root_abi --target aarch64-linux-android --emit cdylib` compiles Blood IR; link blocked by macOS-coupled `root_abi` deps + macOS `libzrowui_harfbuzz.a` | NDK 28 `aarch64-linux-android28-clang`: `android_bridge.c`, `vk_dl_bridge.c`, `vk_spv_embed.c` -> **0 errors, 0 warnings**; `javac -cp android-35/android.jar`: all 4 Java files -> **0 errors, 0 warnings** | **Shims & Java Verified** (full `.so` needs Android HarfBuzz + target-gated `root_abi`) |
| **WASM32** | `pkg/platform_wasm`, `pkg/gpu_webgl2` | `--emit staticlib` unsupported for `wasm32-unknown-unknown` / `wasm32-wasip1` on Blood `0.0.19`; `platform_wasm` has no `@export` entry for `--cdylib` | Pure Blood (no C shims); native tests pass | **Tests Verified** (Blood WASM emit pending) |
| **Linux x86_64 / arm64 (Wayland + Vulkan)** | `pkg/zrowui_ui` (`c/host_linux.c`), `pkg/platform_linux`, `pkg/gpu_vulkan` | `blood build` and `blood test` in Debian 13 arm64 | Clang 19 on Debian, HarfBuzz from its source in `pkg/text_engine/c/harfbuzz` | **Window run on arm64** under sway and Weston with Vulkan in software: typing in two layouts, input method, key repeat, clipboard, touchpad, move, resize, maximize, close, pictures, glass, a moving built-in shader. The tests of `text_engine`, `render`, `gpu_vulkan`, `engine` and `zrowui_ui` pass there. x86_64 and real graphics cards were not run |

## Reproducible Verification Commands

### Windows x86_64 & arm64 (Cross-Verification on macOS/Linux Host + Native Windows CI)

```sh
# Cross-verify all Windows C shims + HarfBuzz (combined PE32+ DLL link) + Blood MSVC LLVM IR for x64 & arm64:
tools/verify_windows.sh
```

```powershell
# Native Windows 10/11 x64 or arm64 (VS Developer PowerShell + Clang 16+ + lld-link + Blood 0.0.25+):
.\tools\build_windows_ci.ps1 -Arch x64
.\tools\build_windows_ci.ps1 -Arch arm64
```

### iOS arm64 (Device & Simulator)

```sh
tmp=$(mktemp -d) && trap 'rm -rf "$tmp"' EXIT

# Blood staticlib for iOS device
blood build pkg/platform_ios --target aarch64-apple-ios --emit staticlib -o "$tmp/ios.a"

# Device C/ObjC shims (UIKit + Metal)
for f in pkg/platform_ios/c/*.c pkg/platform_ios/c/uikit/*.m; do
  xcrun --sdk iphoneos clang -arch arm64 -fobjc-arc -c "$f" \
    -Ipkg/platform_ios/c -Ipkg/platform_ios/c/uikit -o "$tmp/$(basename "$f").o"
done
for f in pkg/gpu_metal/c/*.c pkg/gpu_metal/c/*.m; do
  xcrun --sdk iphoneos clang -arch arm64 -fobjc-arc -c "$f" \
    -Ipkg/gpu_metal/c -o "$tmp/m_$(basename "$f").o"
done

# Simulator C/ObjC shims
for f in pkg/platform_ios/c/*.c pkg/platform_ios/c/uikit/*.m; do
  xcrun --sdk iphonesimulator clang -arch arm64 -fobjc-arc -c "$f" \
    -Ipkg/platform_ios/c -Ipkg/platform_ios/c/uikit -o "$tmp/sim_$(basename "$f").o"
done
```

Known warnings (non-fatal, kept for iOS < 17/26 compatibility):
- `pkg/platform_ios/c/uikit/window_ios.m`: `UIScreen.mainScreen` (deprecated in iOS 26.0) and `traitCollectionDidChange:` (deprecated in iOS 17.0).

### Android arm64 (NDK 28 + SDK 35)

```sh
tmp=$(mktemp -d) && trap 'rm -rf "$tmp"' EXIT
NDK="$ANDROID_HOME/ndk/28.0.12433566"
CC="$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android28-clang"

"$CC" -Wall -Wextra -c -fPIC -Ipkg/platform_android/c \
  pkg/platform_android/c/android_bridge.c -o "$tmp/android_bridge.o"
"$CC" -std=c11 -c -fPIC -Ipkg/gpu_vulkan/c \
  pkg/gpu_vulkan/c/vk_dl_bridge.c -o "$tmp/vk_dl_bridge.o"
"$CC" -std=c11 -c -fPIC -Ipkg/gpu_vulkan/c \
  pkg/gpu_vulkan/c/vk_spv_embed.c -o "$tmp/vk_spv_embed.o"

javac -cp "$ANDROID_HOME/platforms/android-35/android.jar" \
  -d "$tmp/classes" pkg/platform_android/java/*.java
```

### Linux (Wayland + Vulkan)

```sh
# On any computer with Docker, in a copy of this checkout:
tools/linux/run.sh blood test pkg/platform_linux pkg/gpu_vulkan pkg/text_engine

# A window by hand: under a compositor of wlroots `hand` moves the mouse, types and drags.
blood build app/window_probe --dev -o /tmp/probe && /tmp/probe
```

### The window on Windows

```sh
zig cc -target x86_64-windows-gnu tools/windows/hand.c -lgdi32 -luser32 -o hand.exe
# There: hand.exe probe.exe events.log wait 500 click 100 40 type "Hi" size 700 500 shot a.bmp close
```

### Built-in effects on every backend

```sh
# Metal is the source. The test compares four colours of every drawn effect with what Metal gives.
python3 tools/gen_builtin_effects.py --check && python3 tools/gen_hlsl_shaders_c.py --check
blood test pkg/zrowui_ui -k "the builtin effects give"   # on macOS, Linux and Windows
```

### WASM32

```sh
blood test pkg/platform_wasm pkg/gpu_webgl2 --engine native
```

## Remaining Gaps for Full Cross-Target Artifact Builds

1. **Platform-conditional `root_abi` dependencies**: split `pkg/platform_macos` / `pkg/gpu_metal` out of non-Apple builds (`--target aarch64-linux-android`, `--target x86_64-unknown-linux-gnu`, `--target aarch64-unknown-linux-gnu`).
2. **Per-target HarfBuzz static archives**: Linux and Windows compile HarfBuzz from its source; macOS, iOS and Android arm64 have archives in `pkg/text_engine/lib/`.
3. **Blood toolchain targets**: `aarch64-apple-ios-sim` and `wasm32-*` codegen/emit support in Blood beyond `0.0.19`.
