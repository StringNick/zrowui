This guide takes a finished macOS app to other people's computers and keeps it up to date there. One command builds the package, signs it and uploads it. Your app checks for updates using the independent Zrow Ship SDK.

`zroship release` packs for macOS only. For Windows there is `zroship pack --platform windows`.

Build `zroship` in the Zrow Ship checkout with `blood build app/ship --dev -o target/zroship`. Put that executable on your path. Keep `zrowui pack ios` and `zrowui pack android` for mobile builds. See [shipping media](/docs/guide/zrowui-shipping-media/) for screenshots and installer artwork.

## Try it first

```sh
zroship release --config zroship.json --channel canary --ad-hoc --out ./try
```

`--ad-hoc` needs no certificate and uploads nothing. You get a folder with everything a real release has.

The command shows each step and how long it took. While it waits for Apple, it prints a reminder every 30 seconds. It also shows archive sizes, why a delta was skipped and which file is uploading. Use `--verbose` for more detail or `--quiet` for errors only. Progress goes to standard error, so you can still save the JSON result with `> result.json`.

## A real release

```sh
zroship release --config zroship.json --channel stable --notes notes.md --dmg --notarize --upload
```

For this you need a Developer ID certificate from Apple and a place for the files. The command first checks that it has all it needs, and says what is missing before it builds anything.

| Set this | For |
| --- | --- |
| `SIGN_IDENTITY` | your certificate |
| `NOTARY_KEYCHAIN_PROFILE` | the check by Apple, without which macOS warns people |
| `R2_ACCESS_KEY_ID`, `R2_SECRET_ACCESS_KEY` | the upload |

## What lands on the server

- The **disk image**, for people who install the app for the first time. Its address stays the same, so you can link to it.
- `latest.json`, which tells an installed app what the newest version is.
- **Deltas**. A delta has only what changed since the release before, so an update is small.
- `changelog.json` with your notes for each version.

The tool keeps the last release beside the config to work out the next delta. So make all releases of a channel on the same machine.

On Apple Silicon the release tool compares HDiffPatch + Zstd with the usual Zstd patches for changed app files from 64 KiB to 64 MiB.
It keeps the smaller result after checking that the patch reproduces the signed file. There is nothing extra to install.
`parse_channel_app` reads `chain_v2` when available. Older versions read `chain`, which stops before a patch they cannot apply,
and download the whole archive if necessary.

## An app that updates itself

Use `ship_release` from the Zrow Ship checkout, not a ZrowUI CLI package. Your app fetches `latest.json` from its trusted channel. Reject an older or equal build and validate download destinations. `parse_channel_app` and `way_from` select the deltas. Use `AppFiles.of_archive` if the installed build has no path to the new one.

Run the download and verification [beside the interface](/docs/guide/zrowui-lane/). Use `check_staged_upgrade` before exchanging the bundles. Keep the previous version until the new process passes its health check. The UI can map byte progress from the worker without knowing how files are patched:

```blood app/guide_examples/update.blood#progress
```

## If something is off

- **A new release is not offered.** Its build number is not higher than the installed one.
- **The update cannot be installed.** The app runs from the disk image. Ask the person to move it to Applications.
