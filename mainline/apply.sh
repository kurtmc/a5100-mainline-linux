#!/usr/bin/env bash
# Add CXD90014 support to a mainline kernel tree. Safe to run again.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); tree=$1; dts=$tree/arch/arm/boot/dts
grep -q 'config ARCH_CXD90014' "$tree/arch/arm/Kconfig.platforms" || cat >> "$tree/arch/arm/Kconfig.platforms" <<'K'

config ARCH_CXD90014
	bool "Sony CXD90014 (BIONZ X) cameras"
	depends on ARCH_MULTI_V7
	select ARM_AMBA
	select ARM_GIC
	select ARM_GLOBAL_TIMER
	select HAVE_ARM_SCU if SMP
	select HAVE_ARM_TWD if SMP
	select MFD_SYSCON
	help
	  Support for Sony cameras built on the CXD90014, such as the ILCE-5100.
K
# The memory card's controller stays off unless its power register also names a voltage, even when a regulator supplies the card.
sdh30=$tree/drivers/mmc/host/sdhci_f_sdh30.c
grep -q sdhci_set_power_and_bus_voltage "$sdh30" || sed -i 's/^\t\.set_clock = sdhci_set_clock,$/&\n\t.set_power = sdhci_set_power_and_bus_voltage,/' "$sdh30"
grep -q sdhci_set_power_and_bus_voltage "$sdh30"
mkdir -p "$dts/sony"; cp "$here"/dts/*.dts* "$dts/sony/"
printf '# SPDX-License-Identifier: GPL-2.0\ndtb-$(CONFIG_ARCH_CXD90014) += cxd90014-ilce-5100.dtb\n' > "$dts/sony/Makefile"
grep -q '^subdir-y += sony$' "$dts/Makefile" || echo 'subdir-y += sony' >> "$dts/Makefile"
udc=$tree/drivers/usb/gadget/udc
cp "$here/drivers/f_usb20hdc_udc.c" "$udc/"
grep -q USB_F_USB20HDC "$udc/Makefile" || echo 'obj-$(CONFIG_USB_F_USB20HDC) += f_usb20hdc_udc.o' >> "$udc/Makefile"
grep -q USB_F_USB20HDC "$udc/Kconfig" || sed -i '0,/^config USB_GR_UDC/s//config USB_F_USB20HDC\n\ttristate "Fujitsu F_USB20HDC USB device controller"\n\tdepends on HAS_IOMEM \&\& OF\n\thelp\n\t  USB device controller of the Sony CXD90014.\n\n&/' "$udc/Kconfig"
cp "$here/drivers/android_usb.c" "$tree/drivers/usb/gadget/"
grep -q ANDROID_USB "$tree/drivers/usb/gadget/Makefile" || echo 'obj-$(CONFIG_ANDROID_USB) += android_usb.o' >> "$tree/drivers/usb/gadget/Makefile"
grep -q ANDROID_USB "$tree/drivers/usb/gadget/Kconfig" || sed -i '0,/^config USB_LIBCOMPOSITE/s//config ANDROID_USB\n\ttristate "USB state for Android"\n\tdepends on SYSFS\n\n&/' "$tree/drivers/usb/gadget/Kconfig"
cp "$here/include/recorder.h" "$tree/include/linux/"
mkdir -p "$tree/arch/arm/mach-cxd90014"; cp "$here"/mach/* "$tree/arch/arm/mach-cxd90014/"
grep -q CONFIG_ARCH_CXD90014 "$tree/arch/arm/Makefile" || sed -i '/^machine-$(CONFIG_ARCH_BCM)/a machine-$(CONFIG_ARCH_CXD90014)	+= cxd90014' "$tree/arch/arm/Makefile"
cp "$here/drivers/gpio-cxd90014.c" "$tree/drivers/gpio/"; cp "$here/drivers/cxd90014_adc.c" "$tree/drivers/iio/adc/"
grep -q GPIO_CXD90014 "$tree/drivers/gpio/Makefile" || echo 'obj-$(CONFIG_GPIO_CXD90014) += gpio-cxd90014.o' >> "$tree/drivers/gpio/Makefile"
grep -q GPIO_CXD90014 "$tree/drivers/gpio/Kconfig" || sed -i '0,/^config GPIO_DWAPB/s//config GPIO_CXD90014\n\tbool "Sony CXD90014 GPIO"\n\tdepends on ARCH_CXD90014\n\tselect GPIO_GENERIC\n\n&/' "$tree/drivers/gpio/Kconfig"
grep -q CXD90014_ADC "$tree/drivers/iio/adc/Makefile" || echo 'obj-$(CONFIG_CXD90014_ADC) += cxd90014_adc.o' >> "$tree/drivers/iio/adc/Makefile"
grep -q CXD90014_ADC "$tree/drivers/iio/adc/Kconfig" || sed -i '0,/^config EP93XX_ADC/s//config CXD90014_ADC\n\tbool "Sony CXD90014 ADC"\n\tdepends on ARCH_CXD90014\n\n&/' "$tree/drivers/iio/adc/Kconfig"
cp "$here/drivers/clk-cxd90014.c" "$tree/drivers/clk/"
grep -q clk-cxd90014 "$tree/drivers/clk/Makefile" || echo 'obj-$(CONFIG_ARCH_CXD90014) += clk-cxd90014.o' >> "$tree/drivers/clk/Makefile"
cp "$here/drivers/i2c-cxd90014.c" "$tree/drivers/i2c/busses/"; cp "$here/drivers/ilce5100_touch.c" "$tree/drivers/input/touchscreen/"
grep -q I2C_CXD90014 "$tree/drivers/i2c/busses/Makefile" || echo 'obj-$(CONFIG_I2C_CXD90014) += i2c-cxd90014.o' >> "$tree/drivers/i2c/busses/Makefile"
grep -q I2C_CXD90014 "$tree/drivers/i2c/busses/Kconfig" || sed -i '0,/^config I2C_DAVINCI/s//config I2C_CXD90014\n\ttristate "Sony CXD90014 I2C controller"\n\tdepends on ARCH_CXD90014\n\n&/' "$tree/drivers/i2c/busses/Kconfig"
grep -q ILCE5100 "$tree/drivers/input/touchscreen/Makefile" || echo 'obj-$(CONFIG_TOUCHSCREEN_ILCE5100) += ilce5100_touch.o' >> "$tree/drivers/input/touchscreen/Makefile"
grep -q ILCE5100 "$tree/drivers/input/touchscreen/Kconfig" || sed -i '0,/^config TOUCHSCREEN_IMX6UL_TSC/s//config TOUCHSCREEN_ILCE5100\n\ttristate "Sony ILCE-5100 touch panel"\n\tdepends on I2C \&\& ARCH_CXD90014\n\n&/' "$tree/drivers/input/touchscreen/Kconfig"
keyboard=$tree/drivers/input/keyboard; cp "$here/drivers/ilce5100-keys.c" "$keyboard/"
grep -q ILCE5100 "$keyboard/Makefile" || echo 'obj-$(CONFIG_KEYBOARD_ILCE5100) += ilce5100-keys.o' >> "$keyboard/Makefile"
grep -q ILCE5100 "$keyboard/Kconfig" || sed -i '0,/^config KEYBOARD_GPIO_POLLED/s//config KEYBOARD_ILCE5100\n\ttristate "Sony ILCE-5100 shutter and movie buttons"\n\tdepends on GPIOLIB \&\& ARCH_CXD90014\n\n&/' "$keyboard/Kconfig"
grep -q ILCE5100 "$keyboard/Kconfig"
misc=$tree/drivers/input/misc; cp "$here/drivers/front-cxd90014.c" "$here/initramfs/front.h" "$misc/"
grep -q CXD90014_FRONT "$misc/Makefile" || echo 'obj-$(CONFIG_INPUT_CXD90014_FRONT) += front-cxd90014.o' >> "$misc/Makefile"
grep -q CXD90014_FRONT "$misc/Kconfig" || sed -i '0,/^config INPUT_AD714X/s//config INPUT_CXD90014_FRONT\n\ttristate "Sony ILCE-5100 front and power controller"\n\tdepends on ARCH_CXD90014 \&\& POWER_SUPPLY\n\thelp\n\t  Playback and centre button, power lever, control wheel and battery\n\t  of the Sony ILCE-5100.\n\n&/' "$misc/Kconfig"
grep -q CXD90014_FRONT "$misc/Kconfig"
tiny=$tree/drivers/gpu/drm/tiny; cp "$here/drivers/cxd90014_drm.c" "$tiny/"
grep -q DRM_CXD90014 "$tiny/Makefile" || echo 'obj-$(CONFIG_DRM_CXD90014) += cxd90014_drm.o' >> "$tiny/Makefile"
grep -q DRM_CXD90014 "$tiny/Kconfig" || printf '\nconfig DRM_CXD90014\n\ttristate "Sony CXD90014 camera screen"\n\tdepends on DRM && MMU && ARCH_CXD90014\n\tselect DRM_CLIENT_SELECTION\n\tselect DRM_GEM_SHMEM_HELPER\n\tselect DRM_KMS_HELPER\n\thelp\n\t  The screen on the back of Sony cameras such as the ILCE-5100.\n' >> "$tiny/Kconfig"
gpu=$tree/drivers/gpu/drm; mkdir -p "$gpu/sugilite"; cp "$here"/drivers/sugilite/{Kconfig,Makefile,sugilite.c} "$gpu/sugilite/"; cp "$here/drivers/sugilite/sugilite_drm.h" "$tree/include/uapi/drm/"
grep -q sugilite "$gpu/Makefile" || echo 'obj-$(CONFIG_DRM_SUGILITE) += sugilite/' >> "$gpu/Makefile"
grep -q sugilite "$gpu/Kconfig" || sed -i '0,/^source "drivers\/gpu\/drm\/tiny\/Kconfig"/s//source "drivers\/gpu\/drm\/sugilite\/Kconfig"\n&/' "$gpu/Kconfig"
grep -q sugilite "$gpu/Kconfig"
# NEON for processors without it.
vfp=$tree/arch/arm/vfp; cp "$here"/neon/{neon,often,known,known_code}.h "$here/neon/neon_emulate.c" "$vfp/"
grep -q neon_emulate "$vfp/vfpmodule.c" || patch -s -p1 -d "$tree" < "$here/neon/kernel.patch"
# What Android on this camera waits for in the kernel. A new version of a patch needs a fresh tree.
for f in "$here"/patches/*.patch; do patch -s -f -R -p1 --dry-run -d "$tree" < "$f" > /dev/null 2>&1 || patch -s -N -p1 -d "$tree" < "$f"; done
