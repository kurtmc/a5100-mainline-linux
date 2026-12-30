#!/bin/bash
# Build tools/cost_loops.c for the camera: build/cost_loops
set -e; p=$(cd "$(dirname "$0")/.." && pwd); s=$p/vendor/alpine/sysroot
clang --target=armv7-alpine-linux-musleabihf --sysroot="$s" -resource-dir="$s/usr/lib/llvm23/lib/clang/23" -isystem "$(clang -print-resource-dir)/include" -fuse-ld=lld -static -O1 -mthumb -mcpu=cortex-a5 -mfpu=vfpv4-d16 -rtlib=compiler-rt -unwindlib=none -Wall -o "$p/build/cost_loops" "$p/tools/cost_loops.c"
