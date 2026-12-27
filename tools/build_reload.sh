#!/usr/bin/env bash
# Build the in-place restart module for the kernel in build/k and keep it under that kernel's build number.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); export PATH=$p/vendor/hosttools/root/usr/bin:$PATH; n=$(cat "$p/build/k/.version"); o=$p/build/reload/$n; mkdir -p "$o"
make -s -C "$p/vendor/mainline/linux-7.4" LLVM=1 ARCH=arm O="$p/build/k" M="$p/mainline/reload" MO="$o" modules; ls "$o/a5100_reload.ko"
