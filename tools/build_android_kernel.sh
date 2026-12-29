#!/usr/bin/env bash
# Build the mainline kernel with what Android needs: build_android_kernel.sh virt (the emulated machine) or camera, into build/k-virt or build/k-camera. Binder needs a Rust compiler, vendor/hosttools/rustbin has it.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); s=$p/vendor/mainline/linux-7.4; what=$1; o=$p/build/k-$what
export PATH=$p/vendor/hosttools/rustbin:$p/vendor/hosttools/root/usr/bin:$PATH KBUILD_BUILD_USER=a5100 KBUILD_BUILD_HOST=build
# clang 19 and 23.1.7 can overwrite a register in use when they move inline assembly in their last step (tools/neon_translate_test.py shows it), so that step is off.
mk() { make -s -C "$s" LLVM=1 ARCH=arm O="$o" KCFLAGS="-mllvm -post-RA-scheduler=0" "$@"; }
mkdir -p "$o"; mk rustavailable; "$p/mainline/apply.sh" "$s"
[ "$what" = camera ] && drop=nothing || drop=INITRAMFS_SOURCE
grep -v "$drop" "$p/mainline/base.config" | sed "s|@PROJECT@|$p|" | cat - "$p/mainline/android.config" "$p/mainline/$what.config" | awk -F= '/^CONFIG/{v[$1]=$0} END{for(k in v) print v[k]}' | sed 's/^\(CONFIG_[A-Z0-9_]*\)=n$/# \1 is not set/' | sort > "$o/wanted"
[ -f "$o/.config" ] || mk tinyconfig
(cd "$s" && KCONFIG_CONFIG=$o/.config scripts/kconfig/merge_config.sh -m -O "$o" "$o/.config" "$o/wanted" > /dev/null 2>&1); mk olddefconfig
missing=$(grep -vxFf "$o/.config" "$o/wanted" || true); [ -z "$missing" ] || { echo "not applied:"; echo "$missing"; }
[ "${2:-}" = config ] && exit
if [ "$what" = camera ]; then
	mk sony/cxd90014-ilce-5100.dtb; mk -j"$(nproc)" zImage modules; rm -rf "$p/build/modules-android"; mk INSTALL_MOD_PATH="$p/build/modules-android" INSTALL_MOD_STRIP=1 modules_install
fi
mk -j"$(nproc)" zImage modules; ls -l "$o/arch/arm/boot/zImage"; echo "KERNEL OK"
