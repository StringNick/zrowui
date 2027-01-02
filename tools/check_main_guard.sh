#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p target
c=pkg/platform_macos/c
clang -fobjc-arc -O2 -Wall -Wextra -Werror -fno-omit-frame-pointer -DZR_TEST_HOOKS -I"$c" \
    tools/main_guard_test.m "$c/main_guard.c" "$c/stall.m" \
    -framework CoreFoundation -o target/main_guard_test
perl -e 'alarm 30; exec @ARGV' -- target/main_guard_test
