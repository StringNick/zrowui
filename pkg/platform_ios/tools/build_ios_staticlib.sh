#!/bin/sh
# Builds the iOS arm64 staticlib via Blood and links UIKit Obj-C shims into a dynamiclib.
# Usage: pkg/platform_ios/tools/build_ios_staticlib.sh [OUT_DIR] [--sim]
set -eu

PKG_DIR=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
ROOT=$(CDPATH= cd -- "$PKG_DIR/../.." && pwd)
OUT_DIR="$ROOT/.scriptc/tmp/ios-arm64"
SDK="iphoneos"
TARGET="ios-arm64"
MIN_VER="-miphoneos-version-min=16.0"

for arg in "$@"; do
    if [ "$arg" = "--sim" ]; then
        SDK="iphonesimulator"
        MIN_VER="-mios-simulator-version-min=16.0"
    else
        OUT_DIR="$arg"
    fi
done

mkdir -p "$OUT_DIR"
OUT_DIR=$(CDPATH= cd -- "$OUT_DIR" && pwd)
command -v blood >/dev/null || { echo "blood is not in PATH: open a new shell after its installer, or see https://ui.zrow.dev/docs/quickstart/" >&2; exit 1; }

SDK_PATH=$(xcrun --sdk "$SDK" --show-sdk-path)
CC=$(xcrun --sdk "$SDK" --find clang)

cd "$ROOT"
blood build zrowui_platform_ios \
    --target "$TARGET" \
    --emit staticlib \
    --release \
    --rt-prefix zrowui_brt \
    -o "$OUT_DIR/libzrowui_ios.a"

UIKIT_DIR="$PKG_DIR/c/uikit"
"$CC" -fobjc-arc -O2 -isysroot "$SDK_PATH" "$MIN_VER" \
    -I"$UIKIT_DIR" \
    -c "$UIKIT_DIR/window_ios.m" -o "$OUT_DIR/window_ios.o"
"$CC" -fobjc-arc -O2 -isysroot "$SDK_PATH" "$MIN_VER" \
    -I"$UIKIT_DIR" \
    -c "$UIKIT_DIR/loop_ios.m" -o "$OUT_DIR/loop_ios.o"
"$CC" -fobjc-arc -O2 -isysroot "$SDK_PATH" "$MIN_VER" \
    -I"$UIKIT_DIR" \
    -c "$UIKIT_DIR/clipboard_ios.m" -o "$OUT_DIR/clipboard_ios.o"

"$CC" -dynamiclib -isysroot "$SDK_PATH" "$MIN_VER" \
    -Wl,-force_load,"$OUT_DIR/libzrowui_ios.a" \
    "$OUT_DIR/window_ios.o" "$OUT_DIR/loop_ios.o" "$OUT_DIR/clipboard_ios.o" \
    -framework Foundation -framework UIKit -framework Metal -framework QuartzCore \
    -framework CoreGraphics -framework CoreText -framework ImageIO -framework UserNotifications \
    -o "$OUT_DIR/libzrowui_ios.dylib"

echo "built $OUT_DIR/libzrowui_ios.dylib ($SDK)"
