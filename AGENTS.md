# zrowui

zrowui is a native UI library in Blood, for macOS, Windows, Linux, iOS, Android and the web.

## One path: Blood is first party

- The Blood modules (`pkg/*`, with `pkg/zrowui_ui` as the UI API) are the product. A feature is designed, written, tested and documented in Blood first.
- Everything for TypeScript is derived from them: `zrowui codegen` / `ext-codegen` generate the TS code from `pkg/abi`, and `libzrowui.dylib` (`pkg/root_abi`) exports the same engine over C FFI for Bun.
- TSX/Solid is a layer on the TypeScript side, on top of the generated bindings and the dylib. It has no engine behaviour of its own: no second layout, state, motion or input logic.
- Do not maintain two paths. Never write by hand in TS what can be generated, never edit generated files (change the Blood source and generate again), and never add a feature for TSX/Solid only.
- When a capability is already in the core but only the TS side can reach it, open it in the Blood API; do not build a second one.

## Working rules

- Before writing code read the section `Blood Syntax, Ownership & FFI Traps` of `llms-full.txt`.
- Inner loop: `blood test pkg/<pkg>/...` (the full `blood check` and `blood lint` once, before you merge).
- One `blood` command at a time in one checkout. For parallel work give each worker its own `git worktree`.
- Nothing that waits or computes for long runs on the main thread: it is a request of a `zrowui_lane.Lane` (`serve`, `Lane.wide`).
- NEVER name production files `*_spec.blood` (Blood treats them as test-only and drops them on `blood build`).

## Code rules

- The C ABI keeps its hash (`0x9dd9a725`). Where Web or React Native say how something behaves, do that; no second path for an old behaviour.
- Use Blood `std` and the packages there are before writing your own.
- Hot paths do not allocate: `@derive(std.SoA)`, `std.Arena`, `std.simd`, `v[i]` or `get_view` (never `.get(i)`, which clones), loops reuse a `Vec` with `.clear()`. Do not copy a large struct into a local: index its field in place.
- `@budget` goes only on private wrappers in `*_tests.blood`: elsewhere it stops inlining and costs on every call. Never `@inline` and `@cold` on one function.
- A large context is not stored directly in `std.hot.try_box_new`: every C call would copy it. Wrap it in a one-element `Vec`, keep `std.hot.box_key` in a `const` and use `try_box_ticket`, `box_open`, `box_restore`.
- `allow_ffi: true` is transitive: a package between has `ffi: Ffi {}`. An `@export` function cannot be called from Blood: keep `pub fn foo_impl` and a thin `@export` over it.
- Run a binary you have just built with a time limit: `perl -e 'alarm 10; exec @ARGV' -- ./prog`.

## Skills

| Task | Skill |
| --- | --- |
| Write an interface in Blood: start here | `skills/zrowui` |
| How it looks: layout, colors, themes / long lists, kept views / sounds, haptics | `skills/zrowui-style` / `zrowui-lists` / `zrowui-feel` |
| Shaders of your own, compiled ahead for every system | `skills/zrowui-shaders` |
| Slow work beside the main thread: files, network, long computation | `skills/zrowui-lane` |
| Passwords, tokens and keys in the store of the system | `skills/zrowui-secrets` |
| Tray icon, its window, badges on the icons | `skills/zrowui-tray` |
| Camera, microphone, location, photos, notices of a phone, and permissions | `skills/zrowui-abilities` |
| Tilt, turns, compass and steps of a phone | `skills/zrowui-sensors` |
| People of the address book | `skills/zrowui-contacts` |
| Events of the calendar | `skills/zrowui-calendar` |
| Bluetooth devices near the phone | `skills/zrowui-bluetooth` |
| NFC tags | `skills/zrowui-nfc` |
| Live activities, the Dynamic Island, widgets, and their buttons | `skills/zrowui-glance` |
| Shipping screenshots and installer backgrounds | `skills/zrowui-shipping-media` |
| Releases, deltas, a changelog, an app that updates itself | `skills/zrowui-release` |
| Cut a new tagged release of zrowui (version bump, UPGRADE.txt, tags) | `skills/zrowui-lib-release` |
| An app on iOS or Android: pages, sheets, keyboard, `PhoneStage` | `skills/zrowui-phone` |
| Scrolling, pointer, keys, drags, layers | `skills/zrowui-input` |
| Transitions, enters and exits, keyframes | `skills/zrowui-motion` |
| Test or look at one: PNG, contact sheet, GIF, audit | `skills/zrowui-ui-testing` |
| Benchmark or profile a component | `skills/zrowui-measure` |
| It jerks, freezes, shows something old, is built too often | `skills/zrowui-diagnose` |
| Make a promo video: start here | `skills/zrowui-film` |
| Its filmed app, pointer, camera / graphics, shaders / sound, music | `skills/zrowui-film-app` / `-graphics` / `-sound` |
| Codegen, plugin SDK, CLI flags | `skills/zrowui-ai-devtools` |
| Drive the dylib from TypeScript | `skills/zrowui-ts` |

- Load the skill before the task. When a change makes a line of a skill untrue, fix the skill in the same commit. The same when a skill led you wrong or left out something you had to find yourself.
- Write skills in English for a model that knows nothing of this repo: when to use it (in `description`), the steps, one example that compiles, a table of choices, the traps. No history, no praise, nothing the code says better. Edit a line before adding one.
- One skill is one task, and its `description` says when it is that one and not its neighbour. Over about 150 lines, split it by task: a short one to start from that names the others.
- `docs/guides/<skill>.md` is the same topic for a person, shown on the site: what it is for, one example, what goes wrong. Plain words, short sentences, no lists of calls. Its code is a part of `app/guide_examples` (```` ```blood path#part ````), which is compiled and tested. Fix it in the same commit too.
- After editing `skills/`, `llms.txt`, `llms-full.txt` or a `pub fn` of `View`, `AppSession` or `UiDriver` run `python3 tools/gen_skills_docs.py`; `--check` says whether that was forgotten.

## Shader tools

- Core shaders live in `shaders/core/` (`python3 tools/gen_core_shaders.py --check`), builtin effects in `shaders/builtin_effects/` (`python3 tools/gen_builtin_effects.py --check`).
- Never overwrite an existing `shader-tools-*` release tag (rebuilds change archive timestamps and break pinned SHA-256 digests in shipped CLIs); bump the tag with a new suffix such as `-r2` instead.
- When upgrading the pinned Vulkan SDK / `glslang` / `SPIRV-Cross` version:
  1. Update `GLSLANG_TAG` and `SPIRV_CROSS_TAG` in `.github/workflows/shader-tools.yml`.
  2. Run `.github/workflows/shader-tools.yml` with `tag=shader-tools-<version>` and `dry_run=false` to build and publish the 4 platform archives (`--latest=false`, leaving the `v*` Latest release untouched).
  3. Update `SHADER_TOOLS_TAG` and the 4 `SHADER_TOOLS_SHA256_*` constants in `app/zrowui_cli/shaders_cmd.blood` with the snippet printed in the workflow summary.
  4. Regenerate affected shaders with `tools/gen_core_shaders.py` / `tools/gen_builtin_effects.py` (and `zrowui shaders` for `.glsl` packages) if outputs change, and verify `--check`.

## AGENTS.md files

- `AGENTS.md` is the only source. Next to every one, at any depth, `CLAUDE.md` is a symlink to it: `ln -s AGENTS.md CLAUDE.md`. Never a copy.
- Add a nested `AGENTS.md` only for rules that hold in that directory alone, and do not repeat this file there.
- Not inside a package: Blood refuses to load a package with a symlink in it, a relative one too. Put the file in the directory above (`pkg/`, `app/`, `docs/`), and what one package needs in its `README.md`.
