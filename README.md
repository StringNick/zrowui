<p align="center">
  <img src="assets/readme/banner.webp" width="100%" alt="zrowui. Native apps that feel instant. Two small pixel robots walk under an evening sky.">
</p>

<p align="center">
  A UI engine for native apps, written in <a href="https://github.com/anomalyco/blood">Blood</a> and drawn on the GPU.<br>
  One tree of views for macOS, Linux, Windows, iOS, Android and the web.
</p>

<p align="center">
  <a href="https://ui.zrow.dev"><b>Live demos</b></a> &nbsp;·&nbsp;
  <a href="https://ui.zrow.dev/docs/quickstart/"><b>Quickstart</b></a> &nbsp;·&nbsp;
  <a href="https://ui.zrow.dev/docs/"><b>Docs</b></a> &nbsp;·&nbsp;
  <a href="https://ui.zrow.dev/compare/"><b>Comparison</b></a> &nbsp;·&nbsp;
  <a href="https://ui.zrow.dev/changelog/"><b>Changelog</b></a>
</p>

<img src="assets/readme/studio.webp" width="100%" alt="One app changes its corners, colours, look and layout while it runs.">

## Get started

On Linux, install Git, Clang 16 or later and the HarfBuzz development headers. A window needs a Wayland session and a Vulkan driver. On Debian 13 with Mesa:

```sh
sudo apt install curl ca-certificates git clang lld llvm libharfbuzz-dev libwayland-client0 libxkbcommon0 libvulkan1 mesa-vulkan-drivers fonts-dejavu-core
```

Install on Linux with glibc 2.38 or newer (x86-64-v3 or arm64) or a Mac with Apple silicon:

```sh
curl -fsSL https://ui.zrow.dev/install.sh | sh
```

The installer puts `zrowui` in `~/.zrowui/bin`. It keeps Blood if it finds it in `PATH` or `~/.blood/bin`. Otherwise it installs Blood 0.0.28. Open a new terminal or run the `export` command it prints. If the latest release is still `v0.3.1`, Linux needs the [source build](#build-the-tool-from-source) below for both the CLI and the app dependency.

Make an app and open its window. The first build takes a few minutes.

```sh
zrowui new my-app
cd my-app
blood pkg lock
blood run app
```

For a build without a window, replace `blood run app` with:

```sh
blood test
blood build app --release -o my-app
```

The test saves `.shots/app.png`. Run `./my-app` in a desktop session.

<details>
<summary><b>Start with a coding agent</b></summary>

<br>

Paste this into Claude Code, Codex, Cursor or another one, and say what you want at the end.

```text
Make a native app with zrowui, a UI framework for the Blood language.

1. Install the tools: curl -fsSL https://ui.zrow.dev/install.sh | sh
   Then put ~/.zrowui/bin and ~/.blood/bin in PATH.
2. Run: zrowui new my-app && cd my-app && blood pkg lock
   You get a small app that runs, a test, and the zrowui skills in .agents/skills.
   The first build takes a few minutes.
3. Read AGENTS.md and the skill zrowui before you write code.
   Without skills, read https://ui.zrow.dev/llms.txt
4. After every change run blood test and look at the picture in .shots/app.png.

The app I want:
```

</details>

<details>
<summary><b>Add it to a Blood project</b></summary>

<br>

You need Blood 0.0.28 in `PATH`. In the folder of your package:

```sh
blood pkg add github:StringNick/zrowui@latest --name zrowui_ui --path pkg/zrowui_ui --caps Clock,Env,Fs,Random,Scheduler,Stdio --allow-ffi
blood pkg lock
zrowui install-skills --dir . --llms
```

The first command stops once and prints `Grant` lines: what the packages under zrowui may use. Put them into `grants` of your `workspace.blood` and run it again. An app made with `zrowui new` has them already.

The last line gives your agent the guides.

</details>

<details id="build-the-tool-from-source">
<summary><b>Build the tool from source</b></summary>

<br>

```sh
curl -fsSL https://raw.githubusercontent.com/anomalyco/blood/HEAD/tools/install/install.sh | sh -s -- --version 0.0.28
export PATH="$HOME/.blood/bin:$HOME/.zrowui/bin:$PATH"
git clone --depth 1 https://github.com/StringNick/zrowui.git
cd zrowui
blood pkg fetch
blood build app/zrowui_cli --release -o target/zrowui
mkdir -p "$HOME/.zrowui/bin"
install -m 755 target/zrowui "$HOME/.zrowui/bin/zrowui"
cd ..
zrowui new my-app --rev "$(git -C zrowui rev-parse HEAD)"
cd my-app
blood pkg lock
blood run app
```

Save the `export` line in your shell profile for future terminals.

</details>

## A whole app in 29 lines

One function for the state, one for the view. No markup, no style sheet, no build script. A message the app does not handle is an error of the compiler.

<img src="assets/readme/code.webp" width="100%" alt="The size and the colour of the number change in the code, then in the window, and the count stays at three.">

<br>

<details>
<summary><b>Read the code</b> (<code>app/hello_demo/main.blood</code>)</summary>

<br>

```rust
namespace zrowui_hello_demo

pub struct Counter { pub value: i64 }

@derive(Copy, Eq, Show)
pub enum Msg { Add, Reset }

pub fn update(mut s: Counter, move msg: Msg) {
    match msg {
        .Add => s.value += 1i64
        .Reset => s.value = 0i64
    }
}

pub fn view(s: Counter) -> zrowui_ui.View<Msg> {
    let th = zrowui_ui.Theme.dark()
    let page = zrowui_ui.Style.new().flex_grow(1.0f32).gap(20.0f32)
        .align_items(.Center).justify_content(.Center).background_color(th.bg_canvas)
    let number = zrowui_ui.Style.new().font_size(48.0f32).bold().color(th.text_primary)
    zrowui_ui.col<Msg>(page, [
        zrowui_ui.text<Msg>("${s.value}", number),
        zrowui_ui.row<Msg>(zrowui_ui.Style.new().gap(12.0f32), [
            zrowui_ui.primary_button<Msg>(th, "Add", .Add).with_test_id("add"),
            zrowui_ui.secondary_button<Msg>(th, "Reset", .Reset).with_test_id("reset"),
        ]),
    ])
}

pub fn main() -> u8 {
    provide { zrowui_ui.Native, std.sys.Host } {
        let window = zrowui_ui.AppConfig.default_with("Counter", 480u32, 320u32)
        zrowui_ui.run<Counter, Msg>(window, Counter { value: 0i64 }, view, update).to_u8()
    }
}
```

A press sends a message, `update` changes the state, and `view` is asked for the interface again. The engine compares it with the one before and changes what differs. While nothing changes, it draws nothing.

</details>

## What it does

<table>
  <tr>
    <td width="50%" valign="top">
      <img src="assets/readme/motion.webp" width="100%" alt="Tiles with springs, a picture that travels between places, loops and a counting number.">
      <br><b>Everything can move</b><br>
      Springs, loops, panels that open, things that travel to another place. A motion turned round halfway keeps its speed.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-motion/">Motion</a>
    </td>
    <td width="50%" valign="top">
      <img src="assets/readme/shaders.webp" width="100%" alt="Threads of light bend towards the pointer. A slider changes a number in the code of the shader.">
      <br><b>Shaders that feel your hand</b><br>
      A shader is part of a view. It gets a size, a clock, the pointer and the live views under it.<br>
      <a href="https://ui.zrow.dev/#shaders">Try them in the browser</a>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src="assets/readme/rows.webp" width="100%" alt="A list of a million rows jumps to the middle and to the end.">
      <br><b>A million rows, no waiting</b><br>
      Only the rows in sight exist. A frame of the list costs the same with a thousand rows and with a million.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-lists/">Long lists</a>
    </td>
    <td width="50%" valign="top">
      <img src="assets/readme/kits.webp" width="100%" alt="The same settings page in the look of shadcn/ui, Material 3, beUI and Ant Design, with the code beside it.">
      <br><b>Bring your own design system</b><br>
      Corners, room, colour and motion are values of a style, not a theme to fight. Here are the same controls in the look of kits you know.<br>
      <a href="https://ui.zrow.dev/material/">Open a whole Material 3 gallery</a>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src="assets/readme/agent.webp" width="100%" alt="An agent writes a page, the test finds a pale button and a switch without a name, and the agent fixes both.">
      <br><b>Your agent checks its own work</b><br>
      It sees what it drew, presses it and reads what is wrong, with no window open and no screen recorded.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-ui-testing/">Test without a window</a>
    </td>
    <td width="50%" valign="top">
      <img src="assets/readme/fuzz.webp" width="100%" alt="A fuzzer presses buttons until one loses its label, then keeps the two presses that matter.">
      <br><b>It finds the bug by itself</b><br>
      The fuzzer finds the buttons and presses them in any order. When something breaks, it drops every step that was not needed.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-diagnose/">Diagnose</a>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src="assets/readme/measure.webp" width="100%" alt="A bench splits the frame of a list into view, mount, layout and draw.">
      <br><b>Know what a frame costs</b><br>
      Give the bench a component and data of several sizes. It splits the frame into its parts.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-measure/">Measure</a>
    </td>
    <td width="50%" valign="top">
      <img src="assets/readme/update.webp" width="100%" alt="One square out of an app flies to the next version.">
      <br><b>An update is only the difference</b><br>
      Standalone <a href="https://github.com/StringNick/zroship">Zroship</a> (v0.2.0) handles desktop installers and delta updates, or use your own packager.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-release/">Release an app</a>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src="assets/readme/pocket.webp" width="100%" alt="A music player on a phone.">
      <br><b>The same view in a pocket</b><br>
      Layout asks for the room there is, so the page of a wide window fits a phone. Touch and safe areas are there too.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-phone/">Phones</a>
    </td>
    <td width="50%" valign="top">
      <img src="assets/readme/film.webp" width="100%" alt="Pieces of the zrowui film, one after another.">
      <br><b>Films, made in code</b><br>
      <code>pkg/film</code> plays your app and cuts titles, camera, transitions and music around it. Every picture on this page is made with it.<br>
      <a href="https://ui.zrow.dev/docs/guide/zrowui-film/">Make a film</a>
    </td>
  </tr>
</table>

There is more: [sounds and haptics](https://ui.zrow.dev/docs/guide/zrowui-feel/), [a tray icon with a window of your own views](https://ui.zrow.dev/docs/guide/zrowui-tray/), [work beside the main thread](https://ui.zrow.dev/docs/guide/zrowui-lane/), [Bluetooth, NFC and sensors of a phone](https://ui.zrow.dev/docs/guide/zrowui-abilities/), a terminal, and [a C ABI for TypeScript](https://ui.zrow.dev/docs/guide/zrowui-ts/).

## Next to three other engines

The same scenes as native Mac apps on one machine. Less is better everywhere, and the best number of a row is bold.

| | zrowui | Rune | NSH | MyGo |
| :-- | --: | --: | --: | --: |
| Start | **237 ms** | 245 ms | 344 ms | 396 ms |
| Size of the program | **7.9 MB** | 32.1 MB | 11.0 MB | 9.2 MB |
| 600 cells change, processor time a frame | **1.27 ms** | 3.89 ms | 21.46 ms | 2.17 ms |
| A document is resized, processor time a frame | **1.16 ms** | 1.69 ms | 2.52 ms | 1.35 ms |
| 150 cards move, processor time a frame | **0.82 ms** | 4.74 ms | 1.49 ms | 1.64 ms |
| Text changes its size, processor time a frame | **0.60 ms** | 1.79 ms | 1.92 ms | 1.63 ms |
| A list scrolls, processor time a frame | 0.60 ms | 0.79 ms | **0.55 ms** | 0.98 ms |
| A list scrolls, instructions a frame | **1.00 M** | 1.66 M | 1.16 M | 2.59 M |
| An answer is being written, processor time a frame | 0.88 ms | 1.41 ms | **0.74 ms** | 1.12 ms |
| Cards change their order, processor time a frame | 0.83 ms | 1.22 ms | **0.52 ms** | 1.00 ms |
| Panels blur what is behind them, processor time a frame | 0.73 ms | 1.90 ms | **0.49 ms** | 1.60 ms |
| Memory at rest | 44 MB | 54 MB | **23 MB** | 46 MB |
| Processor time at rest, in a second | 0.07 ms | 0.29 ms | **0.05 ms** | 0.89 ms |

zrowui starts first, is the smallest program and needs the fewest instructions a frame in seven of the nine moving scenes. NSH, which shows views of macOS, takes less memory and processor time at rest, and less processor time a frame in four of the scenes: the list, the answer, the order and the blur. macOS does the blur for it.

<sub>MacBook Pro, Apple M1 Pro, 32 GB, macOS 27.0, 29 December 2026. Medians of 5 runs of 400 frames, of 21 for the start. The four engines took turns. zrowui 0.2.6, Rune 0.0.1, NSH 0.11.1, MyGo 1.0.0-beta.17. <a href="https://ui.zrow.dev/compare/">All numbers, and how they were measured</a>.</sub>

## Made for agents too

A coding agent is only as good as what it can check.

| It wants to | It runs |
| :-- | :-- |
| See the interface, with its tree as JSON beside the picture | `zrowui shot` |
| See a motion as a sheet of frames | `zrowui record` |
| Find poor contrast, missing labels and cut text | `zrowui audit` |
| Compare two pictures pixel by pixel | `zrowui diff` |
| Play a recorded session again, with the same bytes every time | `zrowui replay` |
| Learn zrowui | `zrowui install-skills` |

Every guide has a twin for agents, a [skill](skills) with all the details. A model without skills can read [`llms.txt`](llms.txt), or [`llms-full.txt`](llms-full.txt) with every signature.

## Where to go next

| You want to | Read |
| :-- | :-- |
| Make it look right | [Style and layout](https://ui.zrow.dev/docs/guide/zrowui-style/) |
| React to keys, the pointer and scrolling | [Input](https://ui.zrow.dev/docs/guide/zrowui-input/) |
| Make it move | [Motion](https://ui.zrow.dev/docs/guide/zrowui-motion/) |
| Draw with a shader of your own | [Shaders](https://ui.zrow.dev/docs/guide/zrowui-shaders/) |
| Read a file without a freeze | [Lanes](https://ui.zrow.dev/docs/guide/zrowui-lane/) |
| Look up a call | [Reference](https://ui.zrow.dev/docs/packages/) |
| Move to a newer version | [Upgrade guide](UPGRADE.txt) |

## Platform Matrix

macOS is the platform we run every day. The others are at different stages.

| Platform | Packages | State |
| --- | --- | --- |
| **macOS 15 arm64** (AppKit + Metal) | `pkg/platform_macos`, `pkg/gpu_metal` | Runs live: Retina windows, input methods, screen readers, 23 built-in effects compiled ahead of time |
| **Web** (WASM + WebGL2) | `pkg/platform_wasm`, `pkg/gpu_webgl2` | Runs live in the demos of [ui.zrow.dev](https://ui.zrow.dev), with a 2D canvas when there is no WebGL2 |
| **iOS arm64** (UIKit + Metal) | `pkg/platform_ios`, `pkg/gpu_metal` | Touch and safe areas, `zrowui run ios` and `zrowui pack ios` |
| **Android arm64** (JNI + Vulkan) | `pkg/platform_android`, `pkg/gpu_vulkan` | Run on a phone with Android 17: touch, the back gesture, the keyboard, notices, camera and sensors. `zrowui run android` and `zrowui pack android`. Built-in effects are drawn. So are [shaders of your own](https://ui.zrow.dev/docs/guide/zrowui-shaders/), of which one was seen on that phone |
| **Linux x86_64, arm64** (Wayland + Vulkan) | `pkg/platform_linux`, `pkg/gpu_vulkan` | Opens a window on Wayland: keyboard, input methods, touchpad, clipboard, own title bar where the desktop draws none. Run on x86_64 with an NVIDIA card and with Vulkan in software (llvmpipe), under sway, Weston and COSMIC. The first picture of a small app comes after about 10 ms, [measured](docs/CROSS_PLATFORM_VERIFICATION.md#a-window-on-x86_64-with-an-nvidia-card) without a screen; AMD and Intel cards were not run. Several windows, notifications and the trash through `desktop_*`. No X11 session, file dialogs, menu bar, tray or screen readers yet. Built-in effects and [shaders of your own](https://ui.zrow.dev/docs/guide/zrowui-shaders/) are drawn. Without a screen: `tools/linux/run.sh` in Docker |
| **Windows x86_64, arm64** (Win32 + D3D12) | `pkg/platform_windows`, `pkg/gpu_d3d12` | Opens one or several windows on Windows 11 x86_64: keyboard, clipboard, live resize, built-in effects. `zrowui shaders` writes the HLSL of your own shaders, which was not run there yet. Apps are cross-compiled on a Mac. arm64 is compiled and not run, and screen readers see only the window |

[How each of them was verified](docs/CROSS_PLATFORM_VERIFICATION.md)

## Work on zrowui itself

```sh
blood run app/counter_demo      # opens a window
blood test pkg/zrowui_ui        # tests of the UI package
```

| Folder | What is in it |
| :-- | :-- |
| [`pkg/zrowui_ui`](pkg/zrowui_ui) | What an app is written with: views, styles, events, the window |
| [`pkg`](pkg) | The engine under it: layout, text, motion, GPU backends, platforms |
| [`app`](app) | Demos, the `zrowui` tool, the bench and the films |
| [`skills`](skills) | One folder for each task, for coding agents |

Read [`AGENTS.md`](AGENTS.md) first. It has the rules of this repository, for people as well.

## Licence

[MIT](LICENSE), Copyright (c) 2026 Nikita Orlov. The parts that come from others are in [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md).
