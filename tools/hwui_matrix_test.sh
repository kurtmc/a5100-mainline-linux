#!/bin/bash
# Are the functions of mainline/android/hwui_matrix.cc the same as those of libhwui.so? hwui_matrix_test.sh ORIGINAL.so OTHER.so [ROUNDS]
set -e; p=$(cd "$(dirname "$0")/.." && pwd); s=$p/vendor/alpine/sysroot; o=$p/build/android/hwui_matrix_test
clang --target=armv7-alpine-linux-musleabihf --sysroot="$s" -resource-dir="$s/usr/lib/llvm23/lib/clang/23" -isystem "$(clang -print-resource-dir)/include" -fuse-ld=lld -static -O1 -mthumb -mcpu=cortex-a5 -mfpu=vfpv4-d16 -rtlib=compiler-rt -unwindlib=none \
	-Wno-incompatible-pointer-types -o "$o" "$p/mainline/android/hwui_matrix_test.c" "$s/usr/lib/libm.a"
ulimit -c 0; [ $# = 0 ] || timeout 100 qemu-arm-static -cpu cortex-a15 "$o" "$@"
