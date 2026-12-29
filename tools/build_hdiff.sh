#!/bin/bash
# Maintainers only: rebuild the CLI's static encoder on Apple silicon with Xcode.
# Neither installation nor `blood build` runs this script. For offline rebuilds
# set HDIFF_TARBALL and ZSTD_TARBALL to copies of the two pinned archives.
set -euo pipefail
export LC_ALL=C ZERO_AR_DATE=1
root=$(cd "$(dirname "$0")/.." && pwd)
cli="$root/app/zrowui_cli"
mkdir -p "$root/target"
work=$(mktemp -d "$root/target/hdiff.XXXXXX")
trap 'rm -rf "$work"' EXIT

unpack() {
    local name=$1 repo=$2 rev=$3 sha=$4 archive=$5
    if [[ -z "$archive" ]]; then
        archive="$work/$name.tar.gz"
        curl -fsSL --proto '=https' "https://codeload.github.com/$repo/tar.gz/$rev" -o "$archive"
    fi
    if [[ $(shasum -a 256 "$archive" | cut -d' ' -f1) != "$sha" ]]; then
        echo "Unexpected SHA-256 for $repo@$rev" >&2
        exit 1
    fi
    mkdir "$work/$name"
    tar -xzf "$archive" -C "$work/$name" --strip-components 1
}

unpack hdiff sisong/HDiffPatch 3b9dca715ca492873bf2c49e22e5d5b7d2a78620 \
    62378965f548feaf5d5c3e1e2e65e985fae33ff4c87432cb42e60250d7e0d670 "${HDIFF_TARBALL:-}" # v5.1.3
unpack zstd facebook/zstd f8745da6ff1ad1e7bab384bd1f9d742439278e99 \
    4b0bd1f0cfb25e61b9103c35f27395530ff5b4c0d2513a00fd745849e85ea52c "${ZSTD_TARBALL:-}" # v1.5.7

cd "$work"
target=(-target arm64-apple-macos15.0 -O3 -fvisibility=hidden "-ffile-prefix-map=$root=.")
hd=(-D_IS_USED_MULTITHREAD=1 -D_HPATCH_IS_USED_MULTITHREAD=0 -D_IS_OUT_DIFF_INFO=0)
warnings=(-Wall -Wextra -Werror)
includes=(-I"$cli/c" -Ihdiff -Izstd/lib)

# No hdiffz, filesystem, directory, or compression plugins. diff.cpp also
# references the patch routines used by HDiffPatch's own verification API.
lib=hdiff/libHDiffPatch
private="$lib/HDiff/private_diff"
clang "${target[@]}" "${hd[@]}" -DNDEBUG -c "$lib"/HPatch/patch.c \
    "$lib"/HPatchLite/hpatch_lite.c "$private"/limit_mem_diff/adler_roll.c \
    hdiff/libParallel/parallel_import_c.c
clang++ -std=c++17 "${target[@]}" "${hd[@]}" -DNDEBUG -Wno-nontrivial-memcall \
    -c "$lib"/HDiff/diff.cpp \
    "$private"/{match_block,bytes_rle,suffix_string,compress_detect}.cpp \
    "$private"/{limit_mem_diff,libdivsufsort,window_diff}/*.cpp \
    hdiff/libParallel/parallel_channel.cpp
clang "${target[@]}" -DNDEBUG -c zstd/lib/common/{debug,entropy_common,error_private,fse_decompress,xxhash,zstd_common}.c \
    zstd/lib/compress/{fse_compress,hist,huf_compress,zstd_*}.c
clang++ -std=c++17 "${target[@]}" "${hd[@]}" "${includes[@]}" "${warnings[@]}" \
    -c "$cli/c/hdiff.cpp" -o encoder.o
ar rcs libzrowui_hdiff.a ./*.o

# Link like the CLI, with the reference Zstd decoder for the smoke test only.
clang -std=c11 "${target[@]}" "${warnings[@]}" -c "$cli/c/hdiff.c" -o bridge.o
clang "${target[@]}" -DNDEBUG -c zstd/lib/decompress/*.c
clang++ -std=c++17 "${target[@]}" "${hd[@]}" "${includes[@]}" "${warnings[@]}" \
    "$root/tools/build_hdiff_smoke.cpp" bridge.o huf_decompress.o zstd_ddict.o \
    zstd_decompress*.o -L. -lzrowui_hdiff -o smoke
perl -e 'alarm 30; exec @ARGV' -- ./smoke

mkdir -p "$cli/lib"
mv libzrowui_hdiff.a "$cli/lib/"
shasum -a 256 "$cli/lib/libzrowui_hdiff.a"
