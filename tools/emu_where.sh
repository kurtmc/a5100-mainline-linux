#!/usr/bin/env bash
# Show where each emulated core is after N seconds. Usage: emu_where.sh SECONDS INITRD
p=$(cd "$(dirname "$0")/.." && pwd); t=$1; i=$2; shift 2
{ sleep "$t"; echo 'info registers -a'; echo quit; } | timeout $((t + 5)) "$p/vendor/qemu/build/qemu-system-arm" -M cxd90014 -display none -serial file:"$p/build/emu.log" -monitor stdio -no-reboot \
  -kernel "$p/vendor/sony-fw/out/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked_unpacked/vmlinux.bin" -initrd "$i" \
  -append "console=ttyAM0,115200n8 amba2.console=1 mem=512M@0x80000000 rdinit=/init loglevel=8" "$@" 2>&1 | grep -E 'CPU#|R00|R04|R08|R12|PSR' 
