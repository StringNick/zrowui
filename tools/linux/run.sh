#!/bin/sh
# Runs a command on Linux, in a copy of this checkout: tools/linux/run.sh blood test pkg/measure
# The copy and Blood's caches stay between runs. `target/linux` of this checkout is /out there, for what should come back. Needs Docker.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
# An app that has the engine in its `vendor` gives its own folder.
ROOT=${ROOT:-$(CDPATH= cd -- "$HERE/../.." && pwd)}
VERSION=$(sed -n 's/^ *toolchain: "\(.*\)".*/\1/p' "$ROOT/workspace.blood")
ARCH=${ZROWUI_LINUX_ARCH:-$(uname -m)}
case "$ARCH" in
  arm64|aarch64) ARCH=arm64 ;;
  amd64|x86_64) ARCH=amd64 ;;
  *) echo "Unsupported Linux architecture: $ARCH" >&2; exit 1 ;;
esac
export DOCKER_DEFAULT_PLATFORM=linux/$ARCH
IMAGE=zrowui-linux:$VERSION-$ARCH
docker image inspect "$IMAGE" >/dev/null 2>&1 || docker build -t "$IMAGE" --build-arg "BLOOD=$VERSION" "$HERE" >&2
mkdir -p "$ROOT/target/linux"
NAME=zrowui-linux-$ARCH-$(printf %s "$ROOT" | cksum | cut -d' ' -f1)
# Software Vulkan is slow, so a test gets three minutes.
exec docker run --rm -e BLOOD_TEST_TIMEOUT_MS=180000 -v "$ROOT:/src:ro" -v "$ROOT/target/linux:/out" -v "$NAME-work:/work" -v "$NAME-cache:/root/.cache" "$IMAGE" sh -c '
set -e
rsync -a --delete --exclude /target --exclude /.git --exclude /node_modules /src/ /work/
blood pkg fetch >/dev/null
exec "$@"' sh "$@"
