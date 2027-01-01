Prepare shipping screenshots, repeatable media matrices, validated platform icons and splash assets, and installer backgrounds without opening a window or recording the screen.

Use [UI testing](/docs/guide/zrowui-ui-testing/) for component assertions and bug replay, [Films](/docs/guide/zrowui-film/) for video captures and promo clips, and [Release](/docs/guide/zrowui-release/) for macOS app packaging, notarization, and self-updates.

## Capture headless screenshots

`zrowui` renders built-in scenes (`counter`, `button_grid`, `text_input`, `scroll_list`, `virtual_list`, `flex_grid`, `modal`, `terminal`, `audit_bad_demo`) directly to PNG, DOM JSON, audit reports, filmstrips, and pixel diffs:

```sh
OUT="$(mktemp -d "${TMPDIR:-/tmp}/zrowui-media.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

zrowui shot   --scene counter --width 1280 --height 720 --gpu auto --out "$OUT/counter.png" --json "$OUT/counter.json"
zrowui audit  --scene counter --width 1280 --height 720 --json "$OUT/audit.json"
zrowui record --scene counter --frames 12 --fps 60 --width 1280 --height 720 --filmstrip "$OUT/strip.png" --gif "$OUT/counter.gif"
zrowui diff   --a "$BASE/counter.png" --b "$OUT/counter.png" --heatmap "$OUT/diff.png" --tolerance 0
zrowui replay --repro bug.zrepro --frame 8 --out "$OUT/frame8.png"
```

Pass `--fonts <dir>` to keep text layout stable across machines. Inspect color and typography from PNG outputs, never from 256-color GIFs. For your own app screens, save PNGs from headless `AppSession` (`save_png`) or `PhoneStage` (`save`) runs with a fixed clock.

## Build a repeatable matrix

Name outputs `<scene>-<w>x<h>-<theme>-<locale>.png` so regressions show up immediately in `zrowui diff`.

| Axis | Control |
| --- | --- |
| Scene | `zrowui shot --scene <name>`, or custom `AppSession` / `PhoneStage` test scenes |
| Size and scale | `zrowui shot --width <w> --height <h>`, or `AppConfig` / `Screen` (`width`, `height`, `scale`) |
| Theme and accessibility | `Screen.scheme` (`ColorScheme.Light` or `ColorScheme.Dark`), `text_scale`, `more_contrast`, `bold_text`, `reduced_motion` |
| Direction and locale | `Screen.right_to_left` toggles RTL layout. `Screen` has no locale field, so supply localized strings through app fixture data |

`zrowui shot` accepts `--scene`, `--out`, `--json`, `--width`, `--height`, `--fonts`, and `--gpu`. It has no `--theme`, `--scheme`, `--locale`, or `--scale` flags, so theme, scale, and locale matrices for your app run through `AppSession` or `PhoneStage`.

```sh
OUT="$(mktemp -d "${TMPDIR:-/tmp}/zrowui-matrix.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

for scene in counter flex_grid modal scroll_list; do
  for size in 390x844 1280x720 1440x900; do
    w="${size%x*}"
    h="${size#*x}"
    zrowui shot  --scene "$scene" --width "$w" --height "$h" --out "$OUT/${scene}-${size}.png" --json "$OUT/${scene}-${size}.json"
    zrowui audit --scene "$scene" --width "$w" --height "$h" --json "$OUT/${scene}-${size}.audit.json"
  done
done
```

Keep scratch runs under `${TMPDIR:-/tmp}` with `trap` cleanup and store approved baselines separately.

## Keep private data out

Use made-up names, emails, paths, and sample records. Never capture live user data, clipboard text, secrets, host paths, or real notifications. Pin fonts and clocks so reruns match byte for byte.

## Generate and validate platform assets

Run `zroship assets` from `zroship.json`:

```sh
zroship assets --config zroship.json --platform all --out "$OUT/assets"
zroship assets --config zroship.json --platform macos --out "$OUT/assets-macos" --profile stable
```

| Platform | Outputs | Details |
| --- | --- | --- |
| `macos` | `AppIcon.icns`, optional `Assets.car`, optional `AppIcon.icon`, `splash_manifest.json` | `.icns` includes `icp4`..`ic10` (`16`..`1024` px). `splash_manifest.json` defaults to `#FFFFFF` light and `#14161B` dark |
| `windows` | Multi-res `.ico`, optional dark `.ico`, `splash_manifest.json` | PNG-in-ICO entries at `16, 24, 32, 48, 64, 128, 256` px |
| `linux` | `share/icons/hicolor/` PNGs, optional `icon_theme.json`, `share/applications/<app>.desktop`, `splash_manifest.json` | PNG sizes `16, 32, 48, 64, 128, 256, 512` px |
| `ios` | `AppIcon.appiconset/` (`1024x1024` universal, optional dark/tinted), `LaunchScreen.storyboard`, `SplashBackground.colorset/Contents.json`, optional `SplashLogo.imageset/` | Driven by `icons.source`, `icons.ios_dark`, `icons.ios_tinted` |
| `android` | `res/mipmap-*/ic_launcher.png`, adaptive foreground/monochrome, `res/mipmap-anydpi-v26/ic_launcher.xml`, night variants, `res/values/styles_splash.xml`, `res/values-night/styles_splash.xml`, optional `res/drawable/splash_icon.png` | Launcher `48`..`192` px, foreground `108`..`432` px |

### The icon on Linux

On Linux the taskbar finds the icon of a running app by name. The app says its id, and the desktop looks for an installed file with that name: `org.example.Notes.desktop`.

Give the app its id with `.with_app_id("org.example.Notes")` on `AppConfig`, and name the file the same. If the two differ, you see a generic icon.

If you set no id, zrowui uses the file name of the program. That is enough when your package installs `notes` and `notes.desktop`. It is not enough for `blood run`, which gives the program a new name each time. To see your icon while you work, set an id and put this file into `~/.local/share/applications`:

```ini
[Desktop Entry]
Type=Application
Name=Notes
Exec=/path/to/notes
Icon=/path/to/icon.png
```

For macOS disk images, set `dmg.background` in `zroship.json` (defaults `600x380` window, `120` icon size, `app_pos: [165, 190]`, `apps_pos: [435, 190]`). Provide a PNG at `window_width * 2` by `window_height * 2` and 144 DPI (`pHYs` = `5669` px/m). Keep the area behind icon labels light because Finder renders DMG icon names in black in Dark Mode too, and keep edges white to avoid seams.

Verify dimensions, DPI, and dry-run packing before shipping:

```sh
sips -g pixelWidth -g pixelHeight -g dpiWidth -g dpiHeight "$OUT/dmg-bg.png"
file "$OUT/assets/macos/AppIcon.icns" "$OUT/assets/windows/"*.ico "$OUT/assets/ios/AppIcon.appiconset/"*.png
zroship dmg --config zroship.json --app path/to/App.app --out "$OUT/App.dmg" --ad-hoc --dry-run
zroship pack --config zroship.json --platform macos --arch arm64 --ad-hoc --dry-run
```

## Hand off backgrounds to `zroship pack macos`

`zroship` builds macOS `.pkg` installers separately from `zroship dmg`. Pass a JSON config matching `MacInstaller`:

```json
{
  "app": "dist/MyApp.app",
  "title": "My App",
  "identifier": "com.example.myapp",
  "version": "1.0.0",
  "background": "media/installer-light.png",
  "dark_background": "media/installer-dark.png"
}
```

```sh
zroship pack macos installer.json -o dist/MyApp.pkg
```

- `app` must be an existing directory ending in `.app`.
- `title` must be non-empty valid XML text. `identifier` and `version` must be non-empty without whitespace, slashes, or control characters.
- `background` (optional) must be a regular file with a valid basename.
- `dark_background` (optional) requires `background`. A distinct file is copied as `dark-<basename>`. When omitted or identical, `<background-darkAqua>` reuses `background`.
- `distribution.xml` emits both `<background>` and `<background-darkAqua>` with `alignment="bottomleft"` and `scaling="proportional"`.
- Output must end in `.pkg`, must not already exist, and must be outside the `.app` bundle.

Do not reuse dark `.pkg` artwork as `dmg.background`.

## If something is off

- **`zroship` rejects `dark_background`.** Add `background` too; `dark_background` cannot be set alone.
- **DMG icon labels are unreadable in Dark Mode.** The background under the labels is too dark. Keep DMG art light and pass dark art only to `zroship`.
- **`zroship` refuses the output path.** Pick a new `.pkg` path outside the `.app` bundle.
- **Text wraps differently across machines.** Pin `--fonts <dir>` and pass synthetic locale data through app state.
