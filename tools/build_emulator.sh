#!/usr/bin/env bash
# Add the CXD90014 machine to the unpacked QEMU source and build it.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); s=$p/vendor/qemu/src
b=$p/build/emu-boot; clang --target=armv7a-none-eabi -c "$p/emulator/boot.S" -o "$b.o" && llvm-objcopy -O binary "$b.o" "$b.bin"
{ echo 'static uint8_t cxd90014_boot[] = {'; xxd -i < "$b.bin"; echo '};'; } > "$b.h"; cmp -s "$b.h" "$s/hw/arm/cxd90014-boot.h" || cp "$b.h" "$s/hw/arm/cxd90014-boot.h"
cmp -s "$p/emulator/cxd90014-usb.h" "$s/hw/arm/cxd90014-usb.h" || cp "$p/emulator/cxd90014-usb.h" "$s/hw/arm/cxd90014-usb.h"
cmp -s "$p/emulator/cxd90014.c" "$s/hw/arm/cxd90014.c" || cp "$p/emulator/cxd90014.c" "$s/hw/arm/cxd90014.c"
grep -q cxd90014 "$s/hw/arm/meson.build" || sed -i "/files('vexpress.c')/a arm_common_ss.add(when: 'CONFIG_VEXPRESS', if_true: files('cxd90014.c'))" "$s/hw/arm/meson.build"
ninja -C "$p/vendor/qemu/build" qemu-system-arm 2>&1 | grep -E 'error|warning: unused|FAILED|Linking' || true
"$p/vendor/qemu/build/qemu-system-arm" -M help | grep cxd90014
