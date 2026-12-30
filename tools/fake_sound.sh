#!/usr/bin/env bash
# A sound card for the emulated machine: fake_sound.sh OUT.cpio, to go behind another initrd. /sound/start.sh loads the driver, snd-aloop: what Android plays on its first device can be recorded on the second one, and Android's
# microphones hear what is played there. tools/ear.c does both. The modules come from tools/build_android_kernel.sh virt. K=FOLDER: from there.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); k=${K:-$p/build/k-virt}; s=$p/vendor/alpine/sysroot
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT; mkdir "$d/sound"
# not with Android's C library: its memcpy uses NEON, and one block of sound took 400 ms in the kernel's emulation
clang --target=armv7-alpine-linux-musleabihf --sysroot="$s" -resource-dir="$s/usr/lib/llvm23/lib/clang/23" -isystem "$(clang -print-resource-dir)/include" -fuse-ld=lld -static -O2 -marm -mcpu=cortex-a5 -mfpu=vfpv4-d16 -Wall \
	-rtlib=compiler-rt -unwindlib=none -o "$d/sound/ear" "$p/tools/ear.c"
cp "$k"/sound/{soundcore,core/snd,core/snd-timer,core/snd-pcm,drivers/snd-aloop}.ko "$d/sound/"
cat > "$d/sound/start.sh" <<'I'
#!/bin/busybox sh
for m in soundcore snd snd-timer snd-pcm snd-aloop; do insmod /sound/$m.ko; done
cp /sound/ear /dev/ear  # this folder is still there beside Android
I
(cd "$d" && find . | cpio -o -H newc -R 0:0 2> /dev/null) > "$1"
