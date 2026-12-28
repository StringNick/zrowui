#!/bin/sh
# Tries the QR reader of the Android host (pkg/host/android/java/HostQr.java) on made photographs of codes that macOS draws. Fails when one is read wrong, or
# when more than a few are not read: the camera has the next picture for those. Needs macOS, a JDK and Python with Pillow.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
DIR=$(mktemp -d "${TMPDIR:-/tmp}/zrowui_qr.XXXXXX")
trap 'rm -rf "$DIR"' EXIT INT TERM
JAVA="${JAVA_HOME:+$JAVA_HOME/bin/}"
if [ -z "$JAVA" ] && [ -x /opt/homebrew/opt/openjdk/bin/javac ]; then JAVA=/opt/homebrew/opt/openjdk/bin/; fi

swiftc -o "$DIR/gen" "$ROOT/tools/qr/gen.swift"
mkdir "$DIR/img" "$DIR/classes"
"${PYTHON:-python3}" "$ROOT/tools/qr/make.py" "$DIR/gen" "$DIR/img"
"${JAVA}javac" -d "$DIR/classes" "$ROOT/pkg/host/android/java/HostQr.java" "$ROOT/tools/qr/QrTry.java"
"${JAVA}java" -cp "$DIR/classes" dev.zrowui.host.QrTry < "$DIR/img/list" > "$DIR/result"
grep -v '^ok' "$DIR/result" || true
awk '{ n[$1]++ } END { printf "%d read, %d not, %d wrong\n", n["ok"], n["none"], n["wrong"]; exit (n["wrong"] > 0 || n["none"] * 10 > NR) }' "$DIR/result"
