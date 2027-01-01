# Cross-Platform Build Verification

Verified on macOS arm64 host (`Darwin arm64`) with **Blood `0.0.19` (`#54f5e63e`)**, Xcode **iOS SDK `27.0`**, **Android NDK `28.0.12433566`**, **Android SDK `35`**, and **OpenJDK `23.0.2`**.

All native unit tests across `pkg/platform_wasm`, `pkg/gpu_webgl2`, `pkg/platform_ios`, `pkg/platform_android`, `pkg/platform_linux`, and `pkg/gpu_vulkan` pass (`46/46`, `0` failed, `0` refused).

## Summary Matrix

| Target | Packages | Blood Compiler | C / ObjC / Java Shims | Status |
| --- | --- | --- | --- | --- |
| **Windows x86_64 & arm64 (Win32 + D3D12 + Vulkan)** | `pkg/platform_windows`, `pkg/gpu_d3d12`, `pkg/gpu_vulkan`, `pkg/text_engine`, `pkg/ffi_shims`, `pkg/ext`, `pkg/measure`, `pkg/zrowui_ui`, `pkg/root_abi`, `app/*` | `blood check` (53/53 packages) -> **OK**; `blood build --target windows-x64 --emit ir` & `--target windows-arm64 --emit ir` (`counter_demo`, `jobs_demo`, `gallery_demo`, `notes_demo`, `zrowui_cli`) -> **OK** (0 `.m` files, 0 `zmb_*`/`zr_mtl_*`/`zl_*` leaks) | `zig cc -target {x86_64,aarch64}-windows-gnu`: all C shims across 10 FFI packages + HarfBuzz 15.1.0 -> **0 errors**, linked into combined PE32+ DLLs (`2.58 MB` x64, `2.40 MB` arm64) | **Window run on x86_64** (Windows 11, D3D12, RTX 3070 Ti) with programs built on a Mac: typing, clipboard, wheel, menu, live resize, maximize, minimize, Alt+F4. `app/notes_demo` with up to four windows, and `pkg/secrets` with the Credential Manager. The tests of `text_engine`, `render`, `gpu_d3d12`, `gpu_vulkan`, `engine` and `zrowui_ui` pass there. arm64 is cross-compiled only |
| **iOS arm64 (device)** | `pkg/platform_ios`, `pkg/gpu_metal` | `blood build pkg/platform_ios --target aarch64-apple-ios --emit staticlib` -> **OK** | `xcrun --sdk iphoneos clang -arch arm64 -fobjc-arc -c`: `platform_ios/c/*.c`, `uikit/*.m`, `gpu_metal/c/*.{c,m}` -> **0 errors** (11 deprecation warnings in `window_ios.m`) | **Verified** |
| **iOS arm64 (simulator)** | `pkg/platform_ios`, `pkg/gpu_metal` | Target `ios-sim-arm64` (Blood `0.0.25`): `zrowui pack ios app/phone_demo_mobile --simulator` builds, links and starts on an iPad with iOS 26.0 | `xcrun --sdk iphonesimulator clang -arch arm64 -fobjc-arc -c`: all shims -> **0 errors** (11 deprecation warnings in `window_ios.m`) | **Shims Verified** |
| **Android arm64 (API 28)** | `pkg/platform_android`, `pkg/gpu_vulkan` | `blood build pkg/root_abi --target aarch64-linux-android --emit cdylib` compiles. The link needs `pkg/text_engine/lib/android-arm64/libzrowui_harfbuzz.a`, which `zrowui run android` and `zrowui pack android` add | NDK 28 `aarch64-linux-android28-clang`: `android_bridge.c`, `vk_dl_bridge.c`, `vk_spv_embed.c` -> **0 errors, 0 warnings**; `javac -cp android-35/android.jar`: all 4 Java files -> **0 errors, 0 warnings** | **Run on a phone** (Xiaomi, Android 17, Adreno, 120 Hz), see [what ran there](#what-ran-on-an-android-phone). A shader of an application, the drop of water of `app/guide_examples`, was drawn there too |
| **WASM32** | `app/web_demo` with `pkg/platform_wasm`, `pkg/gpu_webgl2` | `blood build app/web_demo --target wasm32-unknown-unknown --emit cdylib --opt z` -> **OK** | Pure Blood (no C shims) | **Runs in the browser**: the demos of https://ui.zrow.dev are this file |
| **Linux x86_64 / arm64 (Wayland + Vulkan)** | `pkg/zrowui_ui` (`c/host_linux.c`), `pkg/platform_linux`, `pkg/gpu_vulkan` | `blood build` and `blood test` in Debian 13 arm64 and on Pop!_OS 26.04 x86_64 | Clang 19 on Debian, HarfBuzz from its source in `pkg/text_engine/c/harfbuzz` | **Window run on arm64** under sway and Weston with Vulkan in software: typing in two layouts, input method, key repeat, clipboard, touchpad, move, resize, maximize, close, pictures, glass, a moving built-in shader. The tests of `text_engine`, `render`, `gpu_vulkan`, `engine` and `zrowui_ui` pass there. **Window run on x86_64** with an NVIDIA card, see [below](#a-window-on-x86_64-with-an-nvidia-card). **`zrowui_secrets` on x86_64** with GNOME Keyring on a bus of its own |

### What ran on an Android phone

A Xiaomi phone with Android 17 (API 37), HyperOS, an Adreno GPU and a display of 120 Hz, in December 2026, with release builds of `zrowui pack android`. No other phone and no older Android was tried. The app [`app/phone_check`](../app/phone_check/main.blood) asked for each ability, and its answer was read from the log.

| What | Seen |
| --- | --- |
| Window | Safe edges. Dark and light, a text size of 1.6 and landscape follow while the app runs. The accessible tree is read and its buttons can be pressed. After the system ended the app in the background it starts again |
| Start | From the process to the first picture 61 to 71 ms, and 415 to 441 ms with the caches of the app emptied, which is meant to stand for the first start after an install (a small app, 6 starts each) |
| Drawing | Lists, text and five built-in shaders with glass: next to a picture from Metal the median difference is below 1 of 255 |
| Touch and keys | Scrolling at 120 Hz, the back gesture with its preview, the back key, typing in Latin and Cyrillic with the keyboard of the phone. While it rises, it covers a part of what stands above it for about 0.15 s. Put away with the back key it closes once (23 of 23) |
| Clipboard, `OpenUrl`, `OpenSettings`, `Share` | Work. A share that is left answers `Cancelled` |
| Notices | Permission, now, after 5 s, taken back. `PushRegister` and `Badge` answer `Unavailable`, as documented |
| `Live`, widgets | The notice comes, changes and goes. A widget was filled, but not placed on the home screen |
| Secrets | Set, read, deleted, up to 32 KiB, through `HostAsk` and through `zrowui_secrets`, and each finds what the other kept. They are there after the app was ended and after an update. A guarded one is read with a finger, and `zrowui_secrets` answers `Denied` for it |
| Permissions | All 11 are read. Refused twice, an ask answers `Blocked` and the system asks no more |
| Camera in a view | Back and front with changing frames, a photo, the torch |
| Sound | A recording of 3 s. Speech to text with `device_only: true` |
| Location, motion | About where it is, exact, and followed. Gravity and the compass. `CountSteps` answers `Unavailable`, as documented |
| Contacts, calendar | A search, a new event, its change and its end. `AddContact`, `AddEvent` and `PickContact` open and answer `Cancelled` when left |
| Bluetooth | A scan. A device that is not there answers `Missing` |
| Haptics | Success, warning and error were told apart by hand; `Select`, `Light`, `Medium` and `Heavy` were not. Nothing is played in the background or with touch feedback off in the system |

Not tried: choosing something in the pickers, `TakePhoto` and `TakeVideo`, a finger for `Authenticate`, an NFC tag, a connection to a Bluetooth device, and steps that are counted. They need a person at the phone.

### What ran in the simulator of an iPhone

Simulators of iOS 26.0 (iPhone 17 Pro) and iOS 18.0 (iPhone 16), and one of an iPhone SE with iOS 18.0 for the safe edges, on a Mac in December 2026, with release builds of `zrowui pack ios --simulator`. Not a real iPhone. The same app [`app/phone_check`](../app/phone_check/main.blood) asked for each ability, mostly once, and its answer was read from the log. What is not told apart was the same on both systems.

| What | Seen |
| --- | --- |
| Links | On iOS 26.0, 6 starts by a link and 15 links that came 0 to 2 s after the start: all arrived |
| Window | Safe edges upright and in landscape, also of an iPhone without a notch. Dark and light, a text size of 1.82, more contrast and landscape follow while the app runs. The accessible tree is read and its buttons can be pressed. After its process was ended in the background the app starts again |
| Drawing | Lists, text, five built-in shaders with glass, and a shader of an application that is compiled from its text (`app/guide_examples/lens_app`) |
| Touch and keys | A tap, a slider, a sheet pulled down, a list pulled to load again, the back swipe, typing in Latin. The field stands above the keyboard, in landscape too. On an iPad with iOS 26.0 and Reduce Motion on, the key that puts the keyboard away does not call it again |
| Clipboard, `OpenUrl`, `OpenSettings`, `Share` | Work. A share that is left answers `Cancelled` on iOS 26.0; on iOS 18.0 the sheet opened, and leaving it was not tried |
| Notices | Now, after 5 s, taken back, tapped, the badge. A push from `simctl push` arrives in front. `PushRegister` answers `Unavailable` |
| `Live`, widgets | On the lock screen while busy and while asking, and its button reaches the app. A widget was filled, but not placed on the home screen |
| Secrets | Set, read after a new start, deleted. A guarded one opened without a question, so the guard is not proven on iOS |
| `Authenticate` | iOS 26.0: a face that matches answers `Done`; after one that does not, `Cancel` answers `Cancelled`. iOS 18.0: the question of the simulator itself fails before a face is shown |
| Permissions | The 9 that the simulator can ask for are allowed and refused. Refused, an ask answers `Blocked`. Motion and Bluetooth answer `Unavailable` |
| Pickers | A photo is chosen, and left. The picker of files is left. `SavePhoto` saves |
| Camera | `TakePhoto` opens the screen of the system and can be left. `TakeVideo` answers `Unavailable`, since that camera takes no video. The camera in a view, tried on iOS 26.0, ends with `Unavailable` |
| Contacts, calendar | A search, a contact added and chosen, an event made and moved, one of a whole day made and deleted. `AddEvent` was left on both, and added on iOS 18.0 |
| Location | About where it is, exact, and followed along a made-up way |

Not run on an iPhone, and not to be learned from a simulator: speed, frames at 120 Hz, late frames, haptics in the hand, a picture of the camera, NFC, Bluetooth, motion and steps. Recording and speech to text were not run either, because the simulator would use the microphone of the Mac.

The first keyboard of a simulator of iOS 18.0 that was just made drops short words while one types. A plain `UITextView` of UIKit does the same there, so it is the correction of that system.

## Reproducible Verification Commands

### Windows x86_64 & arm64 (Cross-Verification on macOS/Linux Host + Native Windows CI)

```sh
# Cross-verify all Windows C shims + HarfBuzz (combined PE32+ DLL link) + Blood MSVC LLVM IR for x64 & arm64:
tools/verify_windows.sh
```

```powershell
# Windows 10/11 x64 host (VS Developer PowerShell + Clang 16+ + lld-link + Blood 0.0.29):
.\tools\build_windows_ci.ps1 -Arch x64
.\tools\build_windows_ci.ps1 -Arch arm64 -SkipTests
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

# What the file dialogs ask of the desktop portal, with a portal that is played on a bus of its own. No dialog opens.
/usr/bin/python3 tools/linux/chooser_check.py
```

### A window on x86_64 with an NVIDIA card

Run in December 2026 on Pop!_OS 26.04 with a GeForce RTX 3070 Ti and driver 595.104.02:

- **sway 1.11**, without a screen, drawing with Vulkan and with GLES: typing in two layouts, input method, key repeat, clipboard, wheel and
  touchpad, resize, fullscreen, close. The scale changed between 1, 1.25, 1.5 and 2 while the window was open, and a second output was added
  and removed. During 30 seconds of resizing the memory grew by 6 MB and the number of open files stayed the same.
- **Weston 14.0.2**, inside sway: the title bar that the app draws itself, with move, resize, maximize, restore, minimize and close.
- **COSMIC**: windows open, rest without using the processor and close. Input and frame rate were not checked there.
- **Windows of `desktop_*`** on sway: `python3 tools/linux/desktop_check.py` calls the C half without Blood (58 checks, 30 of them without a
  compositor).
- Glass over a moving built-in shader, on the card and with Vulkan in software (llvmpipe, Mesa 26.2.3).
- A shader of an application, `app/guide_examples/lens_app`, in a window under sway on the card and on llvmpipe. A test picture with its words, the
  time, the ground and two pictures differs from the one on a Mac by 1 of 255 at most, on both.
- The tests of `gpu_vulkan`, `ffi_shims`, `platform_linux`, `render` and `zrowui_ui` pass on the card and on llvmpipe.
- **The frame that the app draws itself**: `python3 tools/linux/frame_check.py` lays it and the picture of the app over each other, pixel by pixel, at
  seven scales and in each state of a window. It needs no compositor.

In January 2027 `counter_demo` ran on GNOME Shell 46 without a screen, with an Intel Iris Xe and Mesa 25.2.8, at 1 and 1.25: its corners are round
while it floats, and square when it is maximized, fullscreen or as high as the screen.

Not run: AMD cards, the rest of the list above on Intel and GNOME, KDE, an X11 session, a window on a real screen with fractional scale, arm64 with a real card.

The processor draws the first pictures of a window, until the graphics device has what the frame needs. Release builds with Blood 0.0.25, 3 starts each,
from the start of the process to the first picture that the app hands to sway:

| | NVIDIA RTX 3070 Ti | llvmpipe |
| --- | --- | --- |
| A small app (`app/window_probe`), first start with empty caches | 10 ms, Vulkan draws after 280 ms | 10 ms, Vulkan draws after 2.9 s |
| The same later | 11 ms, Vulkan after 259 ms | 11 ms, Vulkan after 280 ms |
| Without the start by the processor (`ZROWUI_CPU_BOOT=0`), first start | 0.28 s | 0.29 s |
| The same later | 0.23 s | 0.07 s |
| Memory (PSS) after 6 to 8 s, first start and later | 135 and 89 MB | 198 and 103 MB |

A press in the first second is answered in 1 to 17 ms (20 starts). A first frame with glass, a shadow, a gradient or a picture waits for Vulkan. Caches are
empty after an install, a new driver, or a zrowui with changed shaders. Then the first glass stops the pictures once, for about 0.56 s on this card and 1.2 s
on llvmpipe. Words, borders, shadows and gradients cost no more than 23 ms on the card, and no more than 80 ms on llvmpipe.

Not measured: AMD and Intel cards, and what a real display shows. The times are those of a compositor without a screen.

A program needs the glibc of the system it was built on, or a newer one. Build a release on the oldest distribution you support.

### The window on Windows

```sh
# On the Mac: a program for Windows, and the hand that plays a person at its windows. `zig` is all this needs.
cc -O1 tools/windows/cc.c -o target/wincc
BLOOD_CC=$PWD/target/wincc blood build app/notes_demo --release --target windows-x64 -o target/notes.exe
zig cc -target x86_64-windows-gnu -O1 tools/windows/hand.c -lgdi32 -luser32 -o target/hand.exe
```

That builds a member of this workspace. An app in a repository of its own, which fetches zrowui as a dependency, is built with

```sh
ZIG=~/zig/zig tools/windows/build_app.py ~/hello/app -o hello.exe
```

from a checkout of the version the app names. Blood takes no C++ from a fetched package, so the app is copied in as a member for it.

```powershell
# There, over ssh: a window has to start in the session of who sits at the screen.
powershell -ExecutionPolicy Bypass -File ondesk.ps1 -log out.txt -cmd "hand.exe probe.exe events.log wait 500 click 100 40 type Hi size 700 500 shot a.bmp close"
```

The first start of a new program compiles the shaders in the driver. The window comes after 0.33 to 0.39 s then and after 0.25 to 0.31 s later (counter, notes and gallery demo, 3 to 5 starts each under names the driver
had not seen, Windows 11, GeForce RTX 3070 Ti). Before 0.3.0 the first start took 3.1 to 3.5 s. A frame of plain boxes and text has a small shader of its own, the others are compiled beside it. A first frame that
already needs one of them, for a shadow or a picture, waits for it: 0.7 s for the largest when it was timed alone.

Since 0.3.1 the processor draws the first picture and Direct3D 12 gets ready beside it. The counter of `app/compare_bench` then shows its first picture after 33 ms when it has run before (7 starts, 27 to 35 ms; 0.3.0: 264 ms),
and after 0.29 s at the first start of a new program (3 starts; 0.3.0: 0.59 s in this test, which also empties the caches of the driver). `ZROWUI_CPU_BOOT=0` turns it off.

The tests of the packages run there too, without Visual Studio and without installing anything: `tools/windows/t.cmd` says what lies in its folder, then
`t.cmd blood pkg fetch` and `t.cmd blood test pkg/host`.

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
