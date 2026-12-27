#!/usr/bin/env bash
# Boot the camera's update-mode kernel in the emulator with the camera's own memory settings. Usage: emulate.sh SECONDS INITRD [extra qemu options]
p=$(cd "$(dirname "$0")/.." && pwd); t=$1; i=$2; shift 2
exec timeout "$t" "$p/vendor/qemu/build/qemu-system-arm" -M cxd90014 -display none -monitor none -serial stdio -no-reboot \
  -kernel "${KERNEL:-$p/build/part/p1/BOOT/vmlinux.bin}" -initrd "$i" \
  -append "root=/dev/ram0 rdinit=/init stack_usage=y heap_profile.records=0 cxd90014.bam=N console=ttyAM0,115200n8 rw noatime noalign amba2.console=1 cfg.uart=5 cfg.poff=1,1 pm.ddr_ctrl=dpd warm.boot_drop=0 warm.ignore_drop=1 mem=1024M@0x80000000@0 memrsv=0x28000@0x80000000 memrsv=0x3D270000@0x82D90000 loglevel=8" "$@" < /dev/null
