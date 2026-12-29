#!/usr/bin/env bash
# Build the recorder and run a script with it: trace.sh SCRIPT. Writes build/gpu/trace.out. Needs qemu-arm-static, the Android NDK and the camera's libraries in build/gpu/lib. The namespace gives the program a small process number, which Android's C library wants.
set -euo pipefail
p=$(cd "$(dirname "$0")/../.." && pwd); ndk=${NDK:-$HOME/Android/Sdk/ndk/28.2.13676358}/toolchains/llvm/prebuilt/linux-x86_64/bin; ulimit -c 0
[ "$p/build/gpu/trace" -nt "$p/tools/gpu/trace.c" ] && [ "$p/build/gpu/trace" -nt "$p/tools/gpu/loader.h" ] || "$ndk/clang" --target=armv7a-linux-androideabi33 -static -O1 -g -Wall -Wno-unused-function "$p/tools/gpu/trace.c" -o "$p/build/gpu/trace" -lm
timeout -s KILL 15 unshare --user --pid --fork --kill-child qemu-arm-static "$p/build/gpu/trace" "$p/build/gpu/lib" "$p/build/gpu/trace.out" "$1"
