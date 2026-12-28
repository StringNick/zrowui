#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p target
c=pkg/platform_macos/c
clang -fobjc-arc -O1 -DZR_AUTOMATION_SYNTH -DZR_TEST_HOOKS -I"$c" \
    tools/notification_click.m "$c"/{app,app_host,notifications,panel_host,loop,tray_host,pasteboard}.m \
    -Wl,-dead_strip -framework Foundation -framework AppKit -framework CoreGraphics \
    -framework Security -framework UserNotifications -o target/probe
perl -e 'alarm 10; exec @ARGV' -- target/probe
