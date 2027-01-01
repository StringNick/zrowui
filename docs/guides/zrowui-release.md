ZrowUI does not include a desktop packager or updater. Package, sign, and update desktop apps with an external tool of your choice.

One standalone option is [Zroship v0.3.1](https://github.com/StringNick/zroship). ZrowUI does not depend on Zroship, and you can swap in another release tool at any time.

For iOS and Android, keep using `zrowui run`, `zrowui pack ios`, `zrowui pack android`, `zrowui bench ios|android`, and `zrowui shaders` with `zrowui.pack.json`.

## Export a mobile build

Use a new directory for each export. From this checkout, run:

```sh
zrowui export android app/bench_demo_mobile --build-num 42 --out android-input
zrowui export ios app/bench_demo_mobile --build-num 42 --out ios-input
```

`android-input/android.json` points to the manifest, resources, DEX and native libraries. No debug key is used. `ios-input/ios.json` points to a device `.app` that still needs distribution signing. Use `--simulator` for a local iOS build instead. The JSON files use absolute paths. Keep the directories in place until packaging finishes.

Pass these inputs to an external packager such as Zroship v0.3.1:

```sh
zroship doctor ios --json
zroship pack ios --config distribution.json --format ipa --out Demo.ipa
zroship release ios --channel testflight --file Demo.ipa --dry-run

zroship doctor android --json
zroship pack android --config android-input/android.json --format aab --out Demo.aab
zroship release android --channel internal --package com.example.app --file Demo.aab --dry-run
```

Replace `--dry-run` with `--upload` only when you intend to submit the signed build to App Store Connect or Google Play. See Zroship's [TestFlight guide](https://github.com/StringNick/zroship/blob/v0.3.1/docs/testflight.md) and [Android release guide](https://github.com/StringNick/zroship/blob/v0.3.1/docs/android-release.md).

## Install Zroship

On macOS 15+ (Apple silicon) or Linux (ARM64 or x86-64, glibc 2.34+):

```sh
curl -fsSL https://raw.githubusercontent.com/StringNick/zroship/v0.3.1/install.sh | sh -s -- --release v0.3.1
export PATH="$HOME/.local/bin:$PATH"
zroship --version
```

To build from source, run `sh install.sh` inside a Zroship checkout with Blood 0.0.29 and native build tools.

## Build a macOS DMG and try a channel release

Save Zroship's `examples/dmg.json` as `zroship.json` beside `Demo.app`, then run:

```sh
zroship dmg --config zroship.json --app Demo.app --out Demo.dmg --ad-hoc
hdiutil verify Demo.dmg
```

To check a macOS update channel without building or uploading:

```sh
zroship release --config examples/release.json --channel canary --ad-hoc --dry-run
```

For a real release, sign your app with a Developer ID certificate before packaging, keep `.zroship/` between runs so deltas can be generated, and pass `--metadata-key` and `--metadata-pub` to produce `latest.signed.json`. Pin the public key in your client.

## Other desktop targets

| Target | Zroship command |
| --- | --- |
| macOS PKG | `zroship pack macos examples/installer.json -o Demo.pkg` |
| Windows portable folder | `zroship pack --config portable.json --platform windows --arch x64 --out dist` |
| Windows NSIS installer | `zroship pack windows examples/windows.json -o Setup.exe` |
| Windows MSI | `zroship pack msi examples/msi.json -o Demo.msi` |
| Windows MSIX | `zroship pack msix examples/msix.json -o Demo.msix` |
| Linux `.deb` | `zroship pack linux examples/linux.json -o Demo.deb` |
| Linux AppImage | `zroship pack appimage examples/appimage.json -o Demo.AppImage` |
| Linux RPM | `zroship pack rpm examples/rpm.json -o Demo.rpm` |
| Icons and assets | `zroship assets --config zroship.json --platform all --out icons` |

For standalone binary patches, use `zroship delta create|inspect|apply` (single files up to 64 MiB) or `zroship stream create|inspect|apply` (large archives with `--resume`). For embedding an updater client, see Zroship's `docs/updater.md` and `skills/zroship-update/SKILL.md`.

## If something is off

- **macOS warns about an unsigned app.** `--ad-hoc` is for local testing only. Sign the `.app` before running `zroship dmg` and notarize the release.
- **No delta is created.** Keep `.zroship/` beside the config between channel releases on the same host.
- **A patch command fails on the output path.** Use fresh output paths for `delta`, `stream`, and `pack --platform windows`.
- **Checksum check fails or unsigned feed is rejected.** Never fall back to unsigned `latest.json` when using signed channels. Serve `latest.signed.json` and pin the matching public key.
