#!/usr/bin/env bash
# Build the in-place restart module for a kernel and keep it under that kernel's name and build number: build_reload.sh [k|k-camera]
# Also builds the file with the new kernel that tools/reload.sh sends for k-camera: build/reload/android.bin
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); export PATH=$p/vendor/hosttools/root/usr/bin:$PATH; k=$p/build/${1:-k}; r=$(cat "$k/include/config/kernel.release"); n=$(cat "$k/.version"); [ "$r" = 7.4.0 ] && o=$p/build/reload/$n || o=$p/build/reload/$r-$n; mkdir -p "$o"
make -s -C "$p/vendor/mainline/linux-7.4" LLVM=1 ARCH=arm O="$k" M="$p/mainline/reload" MO="$o" modules; ls "$o/a5100_reload.ko"
[ "${1:-k}" = k ] || python3 -I -c '
import sys
d = b"".join(open(f, "rb").read() for f in sys.argv[2:]); open(sys.argv[1], "wb").write(d + bytes(-len(d) % 32))' "$p/build/reload/android.bin" "$k/arch/arm/boot/zImage" "$k/arch/arm/boot/dts/sony/cxd90014-ilce-5100.dtb"
