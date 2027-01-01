#!/bin/sh
# Builds a version of zrowui and publishes it: the tag that apps depend on, and the ready `zrowui` tool that install.sh fetches.
#
#   tools/release.sh check            check and package the native tool
#   tools/release.sh check-all        also build both Linux tools in Docker on an Apple silicon Mac
#
# Publishing runs in GitHub Actions (.github/workflows/release.yml) when you push a `vX.Y.Z` tag.
#
# The version is the one in app/zrowui_cli/new_cmd.blood. The result is in target/release-vX.Y.Z.
set -eu
cd "$(dirname "$0")/.."

stop() { echo "release: $1" >&2; exit 1; }
command -v blood >/dev/null || stop "blood is not in PATH"

what=${1:-check}
case $what in
  check|check-all) ;;
  publish) stop "local publishing is retired; push a vX.Y.Z tag on main to trigger .github/workflows/release.yml" ;;
  *) stop "check or check-all (publishing runs via GitHub Actions on vX.Y.Z tags)" ;;
esac

version=$(sed -n 's/^const VERSION: str = "\(.*\)"$/\1/p' app/zrowui_cli/new_cmd.blood)
[ -n "$version" ] || stop "no VERSION in app/zrowui_cli/new_cmd.blood"
tag=v$version
other=$(grep -L "version: \"$version\"" pkg/*/package.blood app/*/package.blood || true)
[ -z "$other" ] || stop "these packages have another version than $version:
$other"
toolchain=$(sed -n 's/^const TOOLCHAIN: str = "\(.*\)"$/\1/p' app/zrowui_cli/new_cmd.blood)
[ -n "$toolchain" ] && grep -Fq "toolchain: \"$toolchain\"" workspace.blood || stop "zrowui new and workspace.blood must pin the same Blood version"
[ -z "$(git status --porcelain)" ] || stop "commit your changes first"
[ -z "$(find pkg -type l)" ] || stop "Blood refuses a package with a symlink inside: $(find pkg -type l)"

python3 tools/as_dependency.py --check
python3 tools/gen_skills_docs.py --check
python3 tools/gen_kit_code.py --check
python3 tools/gen_metal_shaders_c.py --check
# No test compiles for an iPhone or its simulator.
if xcrun --sdk iphonesimulator --show-sdk-path >/dev/null 2>&1; then
  embed_tmp=$(mktemp -d "${TMPDIR:-/tmp}/zrowui-embed.XXXXXX")
  trap 'rm -rf "$embed_tmp"' EXIT
  for sdk in iphoneos:arm64-apple-ios17.4 iphonesimulator:arm64-apple-ios17.4-simulator; do
    xcrun --sdk "${sdk%%:*}" clang -target "${sdk##*:}" -fobjc-arc -fsyntax-only -DZH_BUILDER=1 -Ipkg/gpu_metal/c -Ipkg/host/c -Ipkg/secrets/c \
      pkg/gpu_metal/c/metal_offscreen.m pkg/gpu_metal/c/metal_bridge.c pkg/host/c/*.m pkg/host/c/zh_core.c pkg/host/ios/*.m pkg/secrets/c/secrets_apple.m || stop "it does not compile for ${sdk%%:*}"
    xcrun --sdk "${sdk%%:*}" clang -target "${sdk##*:}" -c -Wall -Wextra -Werror -Ipkg/gpu_metal/c \
      pkg/gpu_metal/c/metal_shaders_embed.c -o "$embed_tmp/embed-${sdk%%:*}.o" || stop "metal_shaders_embed.c does not compile for ${sdk%%:*}"
  done
  rm -rf "$embed_tmp"
  trap - EXIT
fi

out=target/release-$tag
sh tools/archive_cli.sh "$out"
if [ "$what" = check ]; then
  ls -l "$out"
  exit 0
fi
[ "$(uname -sm)" = "Darwin arm64" ] || stop "build the full local check on a Mac with Apple silicon"
for arch in x86_64 arm64; do
  ZROWUI_LINUX_ARCH=$arch tools/linux/run.sh sh tools/archive_cli.sh "/out/$tag/$arch"
  archive=zrowui-linux-$arch.tar.gz
  cp "target/linux/$tag/$arch/$archive" "target/linux/$tag/$arch/$archive.sha256" "$out/"
  (cd "$out" && shasum -a 256 -c "$archive.sha256")
done
ls -l "$out"
echo "$tag local check is ready. Push tag $tag on main to run .github/workflows/release.yml and publish."
