#!/usr/bin/env bash
# Build the in-place restart module for a kernel and keep it under that kernel's name and build number: build_reload.sh [k|k-camera]
# For k-camera it also builds the files with the new kernel that tools/reload.sh sends: build/reload/android.bin, and android768.bin, which gives Linux the memory of Sony's own Linux, too: 0xa0000000 to 0xbfffffff without the 46 MB at 0xa9800000, where the hardware puts a photo (PICTURE in mainline/initramfs/still.h). tools/android_camera.py memory tests this.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); export PATH=$p/vendor/hosttools/root/usr/bin:$PATH; k=$p/build/${1:-k}; r=$(cat "$k/include/config/kernel.release"); n=$(cat "$k/.version"); [ "$r" = 7.4.0 ] && o=$p/build/reload/$n || o=$p/build/reload/$r-$n; mkdir -p "$o"
make -s -C "$p/vendor/mainline/linux-7.4" LLVM=1 ARCH=arm O="$k" M="$p/mainline/reload" MO="$o" modules; ls "$o/a5100_reload.ko"
[ "${1:-k}" = k ] && exit
dtb=$k/arch/arm/boot/dts/sony/cxd90014-ilce-5100.dtb; cp "$dtb" "$o/768.dtb"; fdtput -t x "$o/768.dtb" /memory@80000000 reg 80000000 10000000 a0000000 9800000 ac600000 13a00000
fdtput -t s "$o/768.dtb" /chosen bootargs "loglevel=4 console=tty0 console=ttyGS0 cgroup_disable=memory,pressure"  # the serial port has 9600 baud, printing the kernel's log there takes 11 s. Nobody asks how much memory and how much waiting each app has of its own, but each page and each change of a process would be counted
for x in "android $dtb" "android768 $o/768.dtb"; do
	set -- $x; python3 -I -c '
import sys
d = b"".join(open(f, "rb").read() for f in sys.argv[2:]); open(sys.argv[1], "wb").write(d + bytes(-len(d) % 32))' "$p/build/reload/$1.bin" "$k/arch/arm/boot/zImage" "$2"
done
