#!/usr/bin/env bash
# Build the ramdisks: "mainline" (boot test) or "shell" (command prompt) into build/initramfs.cpio, "sony" into build/sony-test.cpio (needs build_loader.sh first).
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); b=$p/build
f="--target=arm-linux-gnueabi -march=armv7-a -marm -mfloat-abi=soft -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -static -nostdlib -fuse-ld=lld -Os -Wall"
common='dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
dir /proc 0755 0 0'
if [ "${1:-mainline}" = mainline ]; then
  clang $f "$p/mainline/initramfs/init.c" -o "$b/init"
  printf '%s\nfile /init %s 0755 0 0\n' "$common" "$b/init" > "$b/initramfs.list"; python3 "$p/tools/make_cpio.py" "$b/initramfs.list" "$b/initramfs.cpio"
elif [ "$1" = shell ]; then
  k=$p/vendor/mainline/linux-7.4; u=$b/uapi; [ -d "$u/include/asm" ] || make -s -C "$k" LLVM=1 ARCH=arm O="$b/k" INSTALL_HDR_PATH="$u" headers_install
  clang --target=arm-linux-gnueabi -march=armv7-a -marm -mfloat-abi=soft -static -nostdlib -fuse-ld=lld -Os -Wall -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -isystem "$u/include" -include "$k/tools/include/nolibc/nolibc.h" "$p/mainline/initramfs/mem.c" -o "$b/mem"
  printf '%s\ndir /bin 0755 0 0\ndir /sbin 0755 0 0\ndir /usr 0755 0 0\ndir /usr/bin 0755 0 0\ndir /usr/sbin 0755 0 0\ndir /sys 0755 0 0\ndir /tmp 0777 0 0\nfile /bin/busybox %s 0755 0 0\nfile /bin/mem %s 0755 0 0\nfile /init %s 0755 0 0\nfile /usb.sh %s 0755 0 0\n' \
    "$common" "$p/vendor/alpine/bb/bin/busybox.static" "$b/mem" "$p/mainline/initramfs/init.sh" "$p/mainline/initramfs/usb.sh" > "$b/initramfs.list"; python3 "$p/tools/make_cpio.py" "$b/initramfs.list" "$b/initramfs.cpio"
else
  clang $f "$p/mainline/loader/insmod.c" -o "$b/insmod"
  printf '%s\nfile /init %s 0755 0 0\nfile /check.ko %s 0644 0 0\nfile /boot.ko %s 0644 0 0\nfile /payload.bin %s 0644 0 0\nnod /dev/mem 0600 0 0 c 1 1\n' "$common" "$b/insmod" "$b/loader/a5100_check.ko" "$b/loader/a5100_boot.ko" "$b/loader/payload.bin" > "$b/sony-test.list"
  python3 "$p/tools/make_cpio.py" "$b/sony-test.list" "$b/sony-test.cpio"
fi
