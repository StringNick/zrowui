#!/bin/sh
set -eu
out=$1
case "$(uname -sm)" in
  "Darwin arm64") platform=macos-arm64 ;;
  "Linux x86_64") platform=linux-x86_64 ;;
  "Linux aarch64"|"Linux arm64") platform=linux-arm64 ;;
  *) echo "No CLI release for $(uname -sm)" >&2; exit 1 ;;
esac
mkdir -p "$out"
BLOOD_CPU=generic blood build app/zrowui_cli --release -o "$out/zrowui"
"$out/zrowui" llms >/dev/null
archive=zrowui-$platform.tar.gz
tar -czf "$out/$archive" -C "$out" zrowui -C "$PWD/app/zrowui_cli" THIRD_PARTY.md
cd "$out"
if command -v sha256sum >/dev/null; then
  sha256sum "$archive" >"$archive.sha256"
else
  shasum -a 256 "$archive" >"$archive.sha256"
fi
