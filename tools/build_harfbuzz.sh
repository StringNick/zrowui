#!/bin/sh
# Builds the vendored HarfBuzz 15.1.0 amalgamation into pkg/text_engine/lib/
# TARGET=ios-arm64 | ios-sim-arm64 | android-arm64 | android-x64 builds the archive of a phone into pkg/text_engine/lib/<target>/ (needs Xcode or the
# Android NDK in ANDROID_NDK_HOME).
# Compiled as C++11 with -fno-exceptions -fno-rtti -fvisibility=hidden (rejected by Blood's c_flags allowlist).
#
# Usage:
#   tools/build_harfbuzz.sh
#   tools/build_harfbuzz.sh --target <macos-arm64|linux-x64|linux-arm64|windows-x64|windows-arm64|ios-arm64|ios-sim-arm64|android-arm64|android-x64> [--out <path>]
#
# Zero-arg invocation preserves the original macOS host build to pkg/text_engine/lib/libzrowui_harfbuzz.a.
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
HB_SRC="${HARFBUZZ_SRC:-$REPO_ROOT/pkg/text_engine/c/harfbuzz}"
OUT_DIR="$REPO_ROOT/pkg/text_engine/lib"

TARGET="${TARGET:-}"
OUT_LIB=""

while [ $# -gt 0 ]; do
    case "$1" in
        --target)
            if [ $# -lt 2 ]; then
                echo "error: --target requires a value" >&2
                exit 1
            fi
            TARGET="$2"
            shift 2
            ;;
        --target=*)
            TARGET="${1#--target=}"
            shift
            ;;
        --out)
            if [ $# -lt 2 ]; then
                echo "error: --out requires a value" >&2
                exit 1
            fi
            OUT_LIB="$2"
            shift 2
            ;;
        --out=*)
            OUT_LIB="${1#--out=}"
            shift
            ;;
        -h|--help)
            sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *)
            echo "error: unknown argument: $1" >&2
            exit 1
            ;;
    esac
done

if [ ! -f "$HB_SRC/harfbuzz.cc" ]; then
    echo "error: HarfBuzz amalgamation not found at $HB_SRC/harfbuzz.cc" >&2
    echo "set HARFBUZZ_SRC=/path/to/vendor/harfbuzz/src" >&2
    exit 1
fi

OPT="${HB_OPT:--O2}"

TMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/zrowui_hb.XXXXXX")
cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

if [ -z "$TARGET" ]; then
    # Backward-compatible zero-arg host build.
    CXX="${CXX:-clang++}"
    AR="${AR:-ar}"
    OUT_LIB="${OUT_LIB:-$OUT_DIR/libzrowui_harfbuzz.a}"
    mkdir -p "$(dirname "$OUT_LIB")"

    EXTRA_FLAGS=""
    if [ -n "${HB_TARGET:-}" ]; then
        EXTRA_FLAGS="-target $HB_TARGET"
    fi
    if [ -n "${HB_SYSROOT:-}" ]; then
        EXTRA_FLAGS="$EXTRA_FLAGS -isysroot $HB_SYSROOT"
    fi
    case "$(uname -s)" in
        Darwin)
            if [ -z "${HB_TARGET:-}" ]; then
                EXTRA_FLAGS="$EXTRA_FLAGS -mmacosx-version-min=15.0"
            fi
            ;;
        Linux) EXTRA_FLAGS="$EXTRA_FLAGS -fPIC" ;;
    esac

    echo "Building $(basename "$OUT_LIB") from $HB_SRC/harfbuzz.cc ($CXX $OPT)..."
    # shellcheck disable=SC2086
    "$CXX" \
        -std=c++11 \
        "$OPT" \
        -fno-exceptions \
        -fno-rtti \
        -fvisibility=hidden \
        -fvisibility-inlines-hidden \
        -DHAVE_PTHREAD=1 \
        -Wno-everything \
        $EXTRA_FLAGS \
        -I"$HB_SRC" \
        -c "$HB_SRC/harfbuzz.cc" \
        -o "$TMP_DIR/harfbuzz.o"

    rm -f "$TMP_DIR/out.a"
    "$AR" rcs "$TMP_DIR/out.a" "$TMP_DIR/harfbuzz.o"
    mv "$TMP_DIR/out.a" "$OUT_LIB"
    echo "Built $OUT_LIB ($(wc -c < "$OUT_LIB" | tr -d ' ') bytes)"
    exit 0
fi

build_posix() {
    cxx_cmd="$1"
    ar_cmd="$2"
    target_flags="$3"
    thread_flag="$4"
    default_out="$5"
    out_path="${OUT_LIB:-$default_out}"
    mkdir -p "$(dirname "$out_path")"

    echo "Building $(basename "$out_path") for $TARGET ($cxx_cmd $OPT)..."
    # shellcheck disable=SC2086
    $cxx_cmd \
        -std=c++11 \
        "$OPT" \
        -fno-exceptions \
        -fno-rtti \
        -fvisibility=hidden \
        -fvisibility-inlines-hidden \
        $thread_flag \
        -Wno-everything \
        $target_flags \
        -I"$HB_SRC" \
        "-ffile-prefix-map=$HB_SRC=harfbuzz" \
        -c "$HB_SRC/harfbuzz.cc" \
        -o "$TMP_DIR/harfbuzz.o"

    rm -f "$TMP_DIR/out.a"
    # shellcheck disable=SC2086
    $ar_cmd rcs "$TMP_DIR/out.a" "$TMP_DIR/harfbuzz.o"
    mv "$TMP_DIR/out.a" "$out_path"
    echo "Built $out_path ($(wc -c < "$out_path" | tr -d ' ') bytes)"
}

build_windows() {
    win_arch="$1"
    zig_triple="$2"
    msvc_triple="$3"

    HOST_OS="$(uname -s)"
    case "$HOST_OS" in
        MINGW*|MSYS*|CYGWIN*|Windows_NT)
            if command -v clang++ >/dev/null 2>&1; then
                if command -v llvm-lib >/dev/null 2>&1; then
                    LIB_TOOL="llvm-lib"
                elif command -v lib >/dev/null 2>&1; then
                    LIB_TOOL="lib"
                else
                    echo "error: native Windows build requires llvm-lib or lib" >&2
                    exit 1
                fi
                out_path="${OUT_LIB:-$OUT_DIR/${win_arch}/zrowui_harfbuzz.lib}"
                mkdir -p "$(dirname "$out_path")"
                echo "Building $(basename "$out_path") for $TARGET (clang++ --target=$msvc_triple $OPT -g0)..."
                clang++ \
                    "--target=$msvc_triple" \
                    -fms-runtime-lib=dll \
                    -std=c++14 \
                    "$OPT" \
                    -g0 \
                    -fno-exceptions \
                    -fno-rtti \
                    -D_CRT_SECURE_NO_WARNINGS \
                    -Wno-everything \
                    -I"$HB_SRC" \
                    "-ffile-prefix-map=$HB_SRC=harfbuzz" \
                    -c "$HB_SRC/harfbuzz.cc" \
                    -o "$TMP_DIR/harfbuzz.obj"
                if command -v llvm-objcopy >/dev/null 2>&1; then
                    llvm-objcopy "--remove-section=.debug\$S" "$TMP_DIR/harfbuzz.obj"
                fi
                rm -f "$TMP_DIR/out.lib"
                (cd "$TMP_DIR" && "$LIB_TOOL" /out:out.lib harfbuzz.obj)
                mv "$TMP_DIR/out.lib" "$out_path"
                echo "Built $out_path ($(wc -c < "$out_path" | tr -d ' ') bytes)"
                return
            fi
            ;;
    esac

    if ! command -v zig >/dev/null 2>&1; then
        echo "error: cross-compiling $TARGET requires zig (or native Windows clang++ + llvm-lib/lib)" >&2
        exit 1
    fi

    out_path="${OUT_LIB:-$OUT_DIR/${win_arch}-gnu/libzrowui_harfbuzz.a}"
    mkdir -p "$(dirname "$out_path")"
    echo "Building $(basename "$out_path") for $TARGET (zig c++ -target $zig_triple $OPT -g0)..."
    # No -DHAVE_PTHREAD=1 so HarfBuzz uses Win32 CRITICAL_SECTION natively.
    zig c++ \
        -target "$zig_triple" \
        -std=c++11 \
        "$OPT" \
        -g0 \
        -fno-exceptions \
        -fno-rtti \
        -fvisibility=hidden \
        -fvisibility-inlines-hidden \
        -D__USE_MINGW_ANSI_STDIO=0 \
        -mno-stack-arg-probe \
        -Wno-everything \
        -I"$HB_SRC" \
        "-ffile-prefix-map=$HB_SRC=harfbuzz" \
        -c "$HB_SRC/harfbuzz.cc" \
        -o "$TMP_DIR/harfbuzz.o"

    if command -v llvm-objcopy >/dev/null 2>&1; then
        llvm-objcopy "--remove-section=.debug\$S" "$TMP_DIR/harfbuzz.o"
    fi
    case "$out_path" in
        *.lib)
            rm -f "$TMP_DIR/out.lib"
            (cd "$TMP_DIR" && zig lib /out:out.lib harfbuzz.o)
            mv "$TMP_DIR/out.lib" "$out_path"
            ;;
        *)
            rm -f "$TMP_DIR/out.a"
            (cd "$TMP_DIR" && zig ar rcs out.a harfbuzz.o)
            mv "$TMP_DIR/out.a" "$out_path"
            ;;
    esac
    echo "Built $out_path ($(wc -c < "$out_path" | tr -d ' ') bytes)"
}

case "$TARGET" in
    ios-arm64)
        OPT="${HB_OPT:--Os}"
        HB_SYSROOT="${HB_SYSROOT:-$(xcrun --sdk iphoneos --show-sdk-path)}"
        build_posix "${CXX:-clang++}" "${AR:-ar}" "-target arm64-apple-ios17.0 -isysroot $HB_SYSROOT" "-DHAVE_PTHREAD=1" "$OUT_DIR/ios-arm64/libzrowui_harfbuzz.a"
        ;;
    ios-sim-arm64)
        OPT="${HB_OPT:--Os}"
        HB_SYSROOT="${HB_SYSROOT:-$(xcrun --sdk iphonesimulator --show-sdk-path)}"
        build_posix "${CXX:-clang++}" "${AR:-ar}" "-target arm64-apple-ios17.0-simulator -isysroot $HB_SYSROOT" "-DHAVE_PTHREAD=1" "$OUT_DIR/ios-sim-arm64/libzrowui_harfbuzz.a"
        ;;
    android-arm64 | android-x64)
        OPT="${HB_OPT:--Os}"
        NDK_BIN=$(ls -d "${ANDROID_NDK_HOME:?set it to the folder of the NDK}"/toolchains/llvm/prebuilt/*/bin)
        if [ "$TARGET" = android-x64 ]; then HB_TARGET=x86_64-linux-android29; else HB_TARGET=aarch64-linux-android29; fi
        build_posix "$NDK_BIN/clang++" "$NDK_BIN/llvm-ar" "-target $HB_TARGET -fPIC" "-DHAVE_PTHREAD=1" "$OUT_DIR/$TARGET/libzrowui_harfbuzz.a"
        ;;
    macos-arm64)
        SYSROOT_FLAG=""
        if [ -n "${HB_SYSROOT:-}" ]; then
            SYSROOT_FLAG="-isysroot $HB_SYSROOT"
        fi
        build_posix "${CXX:-clang++}" "${AR:-ar}" "-target arm64-apple-macos15.0 $SYSROOT_FLAG" "-DHAVE_PTHREAD=1" "$OUT_DIR/libzrowui_harfbuzz.a"
        ;;
    linux-x64)
        if command -v zig >/dev/null 2>&1 && [ -z "${CXX:-}" ]; then
            build_posix "zig c++" "zig ar" "-target x86_64-linux-gnu -fPIC" "-DHAVE_PTHREAD=1" "$OUT_DIR/libzrowui_harfbuzz.a"
        else
            build_posix "${CXX:-clang++}" "${AR:-ar}" "-fPIC" "-DHAVE_PTHREAD=1" "$OUT_DIR/libzrowui_harfbuzz.a"
        fi
        ;;
    linux-arm64)
        if command -v zig >/dev/null 2>&1 && [ -z "${CXX:-}" ]; then
            build_posix "zig c++" "zig ar" "-target aarch64-linux-gnu -fPIC" "-DHAVE_PTHREAD=1" "$OUT_DIR/libzrowui_harfbuzz.a"
        else
            build_posix "${CXX:-clang++}" "${AR:-ar}" "-fPIC" "-DHAVE_PTHREAD=1" "$OUT_DIR/libzrowui_harfbuzz.a"
        fi
        ;;
    windows-x64)
        build_windows "windows-x64" "x86_64-windows-gnu" "x86_64-pc-windows-msvc"
        ;;
    windows-arm64)
        build_windows "windows-arm64" "aarch64-windows-gnu" "aarch64-pc-windows-msvc"
        ;;
    *)
        echo "error: unsupported target '$TARGET' (expected macos-arm64|linux-x64|linux-arm64|windows-x64|windows-arm64|ios-arm64|ios-sim-arm64|android-arm64|android-x64)" >&2
        exit 1
        ;;
esac
