#!/usr/bin/env bash
# The parts for an emulated machine with the graphics chip: fake_gpu_machine.sh FOLDER MB. FOLDER gets machine.dtb, gpu.cpio (to go behind another initrd: /gpu/start.sh loads the driver) and the
# file REGISTERS with the address of the registers, for fake_gpu_host. The machine has to be started with the memory in a file, see tools/gpu_test.sh.
# HOLE=N with 1024 MB: N MB in the middle are missing, as in the camera. Its memory is spread over 1 GB, and what lies far behind costs a kernel with CONFIG_HIGHMEM more. 284 leaves the camera's 740 MB.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); t=$p/vendor/hosttools/root; o=$1; mb=$2; ndk=${NDK:-$HOME/Android/Sdk/ndk/28.2.13676358}/toolchains/llvm/prebuilt/linux-x86_64/bin
mkdir -p "$o/cpio/gpu"; at=$(printf '%x' $((0x40000000 + (mb - 2) * 0x100000))); echo "0x$at" > "$o/REGISTERS"
"$ndk/clang" --target=armv7a-linux-androideabi33 -static -O2 -Wall "$p/tools/fake_gpu.c" -o "$o/cpio/gpu/fake_gpu"
cp "$p"/build/k-virt/drivers/gpu/drm/{scheduler/gpu-sched,drm_dma_helper,sugilite/sugilite}.ko "$o/cpio/gpu/"
[ -z "${CHIP_DRIVER:-}" ] || cp "$CHIP_DRIVER" "$o/cpio/gpu/sugilite.ko"	# another one than that of the kernel's build
cc -O2 -w "$p"/tools/fake_gpu_host.c "$p"/mainline/mesa/chip/chip.c -o "$p/build/gpu/fake_gpu_host" -lm
cat > "$o/cpio/gpu/start.sh" <<I
#!/bin/busybox sh
# Linux takes this disk for one that turns, and the loop devices on it then read 2.5 MB ahead instead of the 128 KB of a memory card.
echo 0 > /sys/block/vda/queue/rotational; echo 128 > /sys/block/vda/queue/read_ahead_kb
/gpu/fake_gpu 0x$at 0x08000000 132 &
sleep 1; insmod /gpu/gpu-sched.ko; insmod /gpu/drm_dma_helper.ko; insmod /gpu/sugilite.ko ${CHIP_WORDS:-}
I
(cd "$o/cpio" && find . | cpio -o -H newc -R 0:0 2> /dev/null) > "$o/gpu.cpio"
LD_LIBRARY_PATH=$t/usr/lib "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -M virt,highmem=off,dumpdtb="$o/virt.dtb" -cpu cortex-a15,neon=off,vfp-d32=off -smp 4 -m "$mb" -display none 2> /dev/null; dtc -q -I dtb -O dts "$o/virt.dtb" > "$o/virt.dts"
hole=; if [ -n "${HOLE:-}" ]; then hole="hole@50000000 { reg = <0 0x50000000 0 $((HOLE * 0x100000))>; no-map; };"; fi
cat >> "$o/virt.dts" <<D
/ {
	reserved-memory {
		#address-cells = <2>; #size-cells = <2>; ranges;
		registers@$at { reg = <0 0x$at 0 0x200000>; no-map; };	// up to the end, a hole would stop the kernel
		$hole
		linux,cma { compatible = "shared-dma-pool"; reusable; size = <0 0x4000000>; alloc-ranges = <0 0x40000000 0 0x20000000>; linux,cma-default; };
	};
	gpu@$at {
		compatible = "sony,cxd90014-sugilite";
		reg = <0 0x$at 0 0x4000>, <0 $((0x$at + 0x4000)) 0 4>, <0 $((0x$at + 0x4010)) 0 4>, <0 $((0x$at + 0x4020)) 0 4>, <0 $((0x$at + 0x4030)) 0 4>, <0 $((0x$at + 0x4040)) 0 8>, <0 $((0x$at + 0x4050)) 0 8>, <0 0x50000000 0 0x1000000>;
		reg-names = "core", "port0", "port1", "port2", "port3", "clock", "reset", "companion";
		interrupts = <0 100 1>;
	};
};
D
dtc -q -I dts -O dtb "$o/virt.dts" -o "$o/machine.dtb"
