#!/usr/bin/env bash
# Runs style_test.c on this PC and, emulated, on the camera's processor. Both have to find nothing bad and to make the same picture of every look. The second one takes about a minute.
set -euo pipefail
cd "$(dirname "$0")/.."; r=$PWD/vendor/alpine/sysroot; ulimit -c 0
gcc -O2 -Wall -Wno-unused -o build/style_test tools/style_test.c -lm
clang --target=armv7-alpine-linux-musleabihf --sysroot="$r" -resource-dir "$r/usr/lib/llvm23/lib/clang/23" -isystem "$(clang -print-resource-dir)/include" -fuse-ld=lld -static -O2 -mcpu=cortex-a5 -mfpu=vfpv3-d16 -w -rtlib=compiler-rt -unwindlib=none -o build/style_test_arm tools/style_test.c
here=$(build/style_test) && echo "$here"
there=$(qemu-arm-static -cpu cortex-a15 build/style_test_arm) && echo "$there"
[ "$here" = "$there" ] && echo "the same on both"
