#!/usr/bin/env bash
# Build the small programs that are copied to the camera when needed: show (picture on the screen), play (hardware scripts), sample (register timing), keys (button log), livesnap (records live view on Sony's system), regsnap (samples registers), develop (lets Sony's live view make colour pictures from raw ones), grab (copies memory), frames (Sony's work for every picture frame), still (full-size photos), cputest (what the processor can do), ramtest (is memory free), speed (caches and memory), loopdirect (loop devices without a second copy in memory), touch (the touch panel), gputest (the graphics chip), gpurun (jobs for the graphics chip from the laptop), gpureplay (recorded jobs of the Mesa driver), take (receives a file over the second serial port), serve (the camera for Android).
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); k=$p/vendor/mainline/linux-7.4
for n in show play sample keys livesnap regsnap grab frames develop colour view photo still cputest ramtest speed loopdirect touch cached gputest gpurun gpureplay take serve; do
  o=-Os; case $n in photo|still|serve) o=-O2;; esac
  clang --target=arm-linux-gnueabi -march=armv7-a -marm -mfloat-abi=soft -static -nostdlib -fuse-ld=lld $o -Wall -Wno-unused-function -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -isystem "$p/build/uapi/include" -isystem "$p/build/uapi/include/drm" -include "$k/tools/include/nolibc/nolibc.h" "$p/mainline/initramfs/$n.c" -o "$p/build/$n"
done
