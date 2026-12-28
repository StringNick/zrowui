#!/bin/sh
# Optional prebuilt Metal library builder (ZRMTLLB\0 container with SHA-256 of source MSL).
# Usage: tools/build_metallib.sh [OUT_DIR]
#        SDK=iphoneos | iphonesimulator tools/build_metallib.sh OUT_DIR   for iOS; the repo keeps only those of macOS
#        ONLY=shimmer tools/build_metallib.sh   packs one builtin effect and leaves the others as they are
set -eu

ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
SRC_DIR="$ROOT/pkg/gpu_metal/c/shaders"
DEFAULT_OUT="$ROOT/pkg/gpu_metal/c/metallib"
OUT_DIR="${1:-$DEFAULT_OUT}"

if ! /usr/bin/xcrun --find metal >/dev/null 2>&1 || ! /usr/bin/xcrun --find metallib >/dev/null 2>&1; then
    echo "error: xcrun metal / metallib not found; install Xcode and MetalToolchain." >&2
    exit 1
fi

SDK="${SDK:-macosx}"
case "$SDK" in
    macosx) FLAGS="-std=macos-metal2.3 -mmacosx-version-min=15.0" ;;
    iphoneos) FLAGS="-std=ios-metal2.4 -mios-version-min=17.0" ;;
    iphonesimulator) FLAGS="-std=ios-metal2.4 -mios-simulator-version-min=17.0" ;;
    *) echo "error: unknown SDK $SDK" >&2; exit 1 ;;
esac
if [ "$SDK" != macosx ] && [ "$OUT_DIR" = "$DEFAULT_OUT" ]; then
    echo "error: give a folder for the libraries of $SDK" >&2
    exit 1
fi

TMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/zrowui-metallib.XXXXXX")
trap 'rm -rf "$TMP_DIR"' EXIT
mkdir -p "$OUT_DIR"

# The .c that embeds the libraries carries their digest: without it the build cache keeps the old ones.
refresh_embed() {
    [ "$OUT_DIR" != "$DEFAULT_OUT" ] || python3 "$ROOT/tools/gen_metal_shaders_c.py" --embed-only
}

pack_one() {
    msl="$1"
    name="$2"
    air="$TMP_DIR/$name.air"
    lib="$TMP_DIR/$name.metallib"
    out="$OUT_DIR/$name.metallib.bin"
    # shellcheck disable=SC2086
    /usr/bin/xcrun --sdk "$SDK" metal $FLAGS -c "$msl" -o "$air"
    /usr/bin/xcrun --sdk "$SDK" metallib "$air" -o "$lib"
    python3 - "$msl" "$lib" "$out" <<'PY'
import hashlib, struct, sys
from pathlib import Path
msl = Path(sys.argv[1]).read_bytes()
lib = Path(sys.argv[2]).read_bytes()
assert lib[:4] == b"MTLB", f"unexpected metallib magic: {lib[:4]!r}"
hdr = b"ZRMTLLB\x00" + struct.pack("<II", 1, 0) + hashlib.sha256(msl).digest() + struct.pack("<Q", len(lib))
Path(sys.argv[3]).write_bytes(hdr + lib)
PY
}

if [ -n "${ONLY:-}" ]; then
    pack_one "$SRC_DIR/builtin_effects/$ONLY.metal" "effect-$ONLY"
    echo "built $OUT_DIR/effect-$ONLY.metallib.bin"
    refresh_embed
    exit 0
fi
pack_one "$SRC_DIR/zrowui.metal" "zrowui"
for f in "$SRC_DIR/builtin_effects"/*.metal; do
    base=$(basename "$f" .metal)
    pack_one "$f" "effect-$base"
done
echo "built prebuilt metallib containers in $OUT_DIR"
refresh_embed
