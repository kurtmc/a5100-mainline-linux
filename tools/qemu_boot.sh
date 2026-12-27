#!/usr/bin/env bash
# Boot the mainline kernel in an emulated 4-core ARMv7 board. Output goes to build/qemu.log.
p=$(cd "$(dirname "$0")/.." && pwd); t=$p/vendor/hosttools/root
LD_LIBRARY_PATH=$t/usr/lib timeout "${1:-30}" "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -M virt -cpu cortex-a7 -smp 4 -m 512 \
  -nographic -no-reboot -kernel "$p/build/k/arch/arm/boot/zImage" -initrd "$p/build/initramfs.cpio" -append 'console=ttyAMA0' < <(sleep 3; echo hello) > "$p/build/qemu.log" 2>&1
grep -q 'A5100-INIT: done' "$p/build/qemu.log" && echo "BOOT OK" || { echo "BOOT FAILED"; exit 1; }
