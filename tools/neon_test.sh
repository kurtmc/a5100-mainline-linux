#!/usr/bin/env bash
# Compare mainline/neon/neon.h with emulated real NEON on random instructions, many parts at once: neon_test.sh [COUNT for each part] [PARTS]
# neon_test.sh kernel: the same tests in an emulated machine whose processor has no NEON. There they check the kernel's emulation.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); r=$p/vendor/alpine/sysroot; o=$p/build/neon; mkdir -p "$o"; rm -f "$o"/[0-9]*.txt
for t in test test_upper; do
	clang --target=armv7-alpine-linux-musleabihf --sysroot="$r" -resource-dir="$r/usr/lib/llvm23/lib/clang/23" -isystem "$(clang -print-resource-dir)/include" -fuse-ld=lld -static -O1 -marm -mcpu=cortex-a5 -mfpu=vfpv4-d16 -Wall -Wno-psabi -Wno-format \
	  -rtlib=compiler-rt -unwindlib=none -ffp-contract=off -o "$o/$t" "$p/mainline/neon/$t.c" &
done; wait
if [ "${1:-}" = kernel ]; then
	cp "$o/test" "$o/test_upper" "$p/vendor/android/host/usr/bin/"
	printf '#!/bin/busybox sh\nmount -t proc proc /proc; mount -t sysfs sysfs /sys; mount -t debugfs debugfs /sys/kernel/debug\ngrep -i "features\\|part" /proc/cpuinfo | head -2\nfor i in 1 2 3 4; do test_upper $i 40000 & NO_QC=1 /usr/bin/test $i 20000 & done; wait\ncat /sys/kernel/debug/neon/stats\necho TESTS DONE\npoweroff -f\n' > "$p/vendor/android/host/neon_test.sh"
	chmod 755 "$p/vendor/android/host/neon_test.sh"
	"$p/tools/android_try.sh" neontest 90 512 camera init=/neon_test.sh; "$p/tools/android_shell.py" neontest wait "TESTS DONE|panic" 90; grep -a "BAD\|traps\|Features\|neon:\|  [dr][0-9]" "$p/build/android/neontest.log" | grep -v "unknown instr" | tail -40; exit
fi
seq "${2:-16}" | xargs -P 16 -I{} sh -c "(timeout 100 qemu-arm-static -cpu cortex-a15 '$o/test' {} ${1:-20000}; timeout 100 qemu-arm-static -cpu cortex-a15 '$o/test_upper' {} ${1:-20000}) > '$o/{}.txt' 2>&1 || echo 'part {} failed' >> '$o/{}.txt'"
cat "$o"/[0-9]*.txt | grep -h "BAD [A-Za-z0-9]\|^  \|failed\|rror" | head -40 || true
cat "$o"/[0-9]*.txt | awk '/defined,/{n+=$1; d+=$3; k+=$5; b+=$7} /upper/{u+=$1; v+=$5} END{print n, "instructions,", d, "defined,", k, "known,", b, "BAD;", u, "with upper registers,", v, "BAD"}'
