#!/usr/bin/env bash
# Configure and build the mainline kernel and the camera's device tree into build/k.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); s=$p/vendor/mainline/linux-7.4; export PATH=$p/vendor/hosttools/root/usr/bin:$PATH
export KBUILD_BUILD_USER=a5100 KBUILD_BUILD_HOST=build
mk() { make -s -C "$s" LLVM=1 ARCH=arm O="$p/build/k" "$@"; }
mkdir -p "$p/build/k"; [ -f "$p/build/k/.config" ] || mk tinyconfig
sed "s|@PROJECT@|$p|" "$p/mainline/base.config" > "$p/build/base.config"
"$p/mainline/apply.sh" "$s"; (cd "$s" && KCONFIG_CONFIG=$p/build/k/.config scripts/kconfig/merge_config.sh -m -O "$p/build/k" "$p/build/k/.config" "$p/build/base.config" > /dev/null 2>&1)
mk olddefconfig
missing=$(grep -vxFf "$p/build/k/.config" "$p/build/base.config" || true); [ -z "$missing" ] || { echo "not applied: $missing"; exit 1; }
mk sony/cxd90014-ilce-5100.dtb; echo "DTB OK"; mk -j"$(nproc)" zImage modules; rm -rf "$p/build/modules"; mk INSTALL_MOD_PATH="$p/build/modules" INSTALL_MOD_STRIP=1 modules_install 2>/dev/null || mk INSTALL_MOD_PATH="$p/build/modules" modules_install; ls -l "$p/build/k/arch/arm/boot/zImage"; echo "KERNEL OK"
