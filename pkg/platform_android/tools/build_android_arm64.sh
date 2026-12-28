#!/bin/sh
# Builds the Android arm64 shared library (libzrowui.so) via Blood.
# Target policy: android-arm64 ONLY (no android-x86_64).
# Usage: pkg/platform_android/tools/build_android_arm64.sh [OUT_DIR]
set -eu

PKG_DIR=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
ROOT=$(CDPATH= cd -- "$PKG_DIR/../.." && pwd)
OUT_DIR="${1:-$ROOT/.scriptc/tmp/android-arm64}"

mkdir -p "$OUT_DIR"
OUT_DIR=$(CDPATH= cd -- "$OUT_DIR" && pwd)
command -v blood >/dev/null || { echo "blood is not in PATH: open a new shell after its installer, or see https://ui.zrow.dev/docs/quickstart/" >&2; exit 1; }

cd "$ROOT"
blood build zrowui_platform_android \
    --target android-arm64 \
    --emit cdylib \
    --release \
    --rt-prefix zrowui_brt \
    -o "$OUT_DIR/libzrowui.so"

echo "built $OUT_DIR/libzrowui.so (android-arm64)"
