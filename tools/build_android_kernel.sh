#!/usr/bin/env bash
# Build the mainline kernel with what Android needs: build_android_kernel.sh virt (the emulated machine, into build/kv). Binder needs a Rust compiler, vendor/hosttools/rustbin has it.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); s=$p/vendor/mainline/linux-7.4; what=$1; o=$p/build/k-$what
export PATH=$p/vendor/hosttools/rustbin:$p/vendor/hosttools/root/usr/bin:$PATH KBUILD_BUILD_USER=a5100 KBUILD_BUILD_HOST=build
mk() { make -s -C "$s" LLVM=1 ARCH=arm O="$o" "$@"; }
mkdir -p "$o"; mk rustavailable; "$p/mainline/apply.sh" "$s"
grep -v INITRAMFS_SOURCE "$p/mainline/base.config" | cat - "$p/mainline/android.config" "$p/mainline/$what.config" | awk -F= '/^CONFIG/{v[$1]=$0} END{for(k in v) print v[k]}' | sed 's/^\(CONFIG_[A-Z0-9_]*\)=n$/# \1 is not set/' | sort > "$o/wanted"
[ -f "$o/.config" ] || mk tinyconfig
(cd "$s" && KCONFIG_CONFIG=$o/.config scripts/kconfig/merge_config.sh -m -O "$o" "$o/.config" "$o/wanted" > /dev/null 2>&1); mk olddefconfig
missing=$(grep -vxFf "$o/.config" "$o/wanted" || true); [ -z "$missing" ] || { echo "not applied:"; echo "$missing"; }
[ "${2:-}" = config ] && exit
mk -j"$(nproc)" zImage; ls -l "$o/arch/arm/boot/zImage"; echo "KERNEL OK"
