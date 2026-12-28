#!/usr/bin/env bash
# Start LineageOS in an emulated 4-core ARMv7 machine: android_emulator.sh NAME SECONDS [MB] [CPU] [extra words for the kernel command line]
# CPU "camera" takes away what the camera's processor lacks (NEON and the upper 16 floating point registers). Output: build/android/NAME.log; monitor: socket build/android/NAME.mon; a root shell: tools/android_shell.py NAME COMMAND.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); t=$p/vendor/hosttools/root; a=$p/vendor/android; o=$p/build/android; name=$1 secs=$2 mb=${3:-1024} cpu=${4:-cortex-a15}; shift; shift; shift || true; shift || true
[ "$cpu" = camera ] && cpu=cortex-a15,neon=off,vfp-d32=off
mkdir -p "$o"; [ -f "$o/$name.img" ] || cp --sparse=always "$a/run/host.img" "$o/$name.img"
# The images that neon_patch_image.py made, if they are there. ORIGINAL=1 takes the ones from Waydroid.
image() { if [ -z "${ORIGINAL:-}" ] && [ -f "$o/img/$1.img" ]; then echo "$o/img/$1.img"; else echo "$a/img/$1.img"; fi; }
drive() { echo "-drive if=none,id=$1,file=$2,format=raw,readonly=$3 -device virtio-blk-device,drive=$1"; }
export LD_LIBRARY_PATH=$t/usr/lib
# The last drive named is the first disk (vda).
exec timeout $((secs + 60)) "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -M virt,highmem=off -cpu "$cpu" -smp 4 -m "$mb" -accel tcg,thread=multi -global virtio-mmio.force-legacy=false -device virtio-rng-device \
  -display none -serial "file:$o/$name.log" -monitor "unix:$o/$name.mon,server,nowait" -no-reboot -kernel "$p/build/k-virt/arch/arm/boot/zImage" \
  $(drive v "$(image vendor)" on) $(drive s "$(image system)" on) $(drive h "$o/$name.img" off) \
  -device virtio-serial-device -chardev "socket,id=sh,path=$o/$name.sh,server=on,wait=off" -device virtconsole,chardev=sh \
  -device virtio-gpu-device,xres=640,yres=480 -device virtio-tablet-device -device virtio-keyboard-device -netdev user,id=n -device virtio-net-device,netdev=n \
  -append "console=ttyAMA0 root=/dev/vda rw rootwait init=/boot.sh a.system=/dev/vdb a.vendor=/dev/vdc a.display=drm a.watch=$secs $*"
