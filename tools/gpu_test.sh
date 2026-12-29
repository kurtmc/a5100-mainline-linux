#!/usr/bin/env bash
# Test the driver of the graphics chip in an emulated machine, where tools/fake_gpu.c and tools/fake_gpu_host.c play the chip: gpu_test.sh. Needs the kernel from tools/build_android_kernel.sh virt. Takes half a minute.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); t=$p/vendor/hosttools/root; o=$p/build/gpu/test; ndk=${NDK:-$HOME/Android/Sdk/ndk/28.2.13676358}/toolchains/llvm/prebuilt/linux-x86_64/bin
rm -rf "$o"; mkdir -p "$o/root/"{bin,dev,proc,sys}; "$p/tools/build_helpers.sh"
"$ndk/clang" --target=armv7a-linux-androideabi33 -static -O2 -Wall "$p/tools/fake_gpu.c" -o "$o/root/bin/fake_gpu"
cp "$p/vendor/alpine/bb/bin/busybox.static" "$o/root/bin/busybox"; cp "$p"/build/{gputest,gpurun} "$o/root/bin/"; mkdir "$o/root/job"; python3 "$p/tools/gpu.py" "$o/root/job"; cp "$p"/build/k-virt/drivers/gpu/drm/{scheduler/gpu-sched,drm_dma_helper,sugilite/sugilite}.ko "$o/root/"
cat > "$o/root/init" <<'I'
#!/bin/busybox sh
/bin/busybox --install -s /bin; export PATH=/bin
mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sys /sys
fake_gpu 0x7ff00000 0x08000000 132 &
sleep 1; insmod /gpu-sched.ko; insmod /drm_dma_helper.ko; insmod /sugilite.ko && gputest hang
cat /sys/bus/platform/devices/7ff00000.gpu/power/runtime_status; sleep 1; cat /sys/bus/platform/devices/7ff00000.gpu/power/runtime_status
grep -i cma /proc/meminfo; (gputest fill & gputest fill & gputest fill; wait) | grep good; grep -i cmafree /proc/meminfo
gpurun /job/in /out; echo "gpurun ended with $?"; [ "$(tail -c 8192 /out | md5sum | cut -c1-32)" = "$(cat /job/expect)" ] && echo "GOOD jobs from the laptop" || echo "BAD  jobs from the laptop"
rmmod sugilite && echo "driver removed"; insmod /sugilite.ko && gputest fill | tail -1
dmesg | grep -iE "sugilite|cma|bug|warn|oops" ; echo TEST END; poweroff -f
I
chmod +x "$o/root/init"; (cd "$o/root" && find . | cpio -o -H newc -R 0:0 2>/dev/null) > "$o/root.cpio"
cc -O2 -w "$p"/tools/fake_gpu_host.c "$p"/mainline/mesa/chip/chip.c -o "$p/build/gpu/fake_gpu_host" -lm
q() { LD_LIBRARY_PATH=$t/usr/lib "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -cpu cortex-a15,neon=off,vfp-d32=off -smp 4 -m 1024 -display none "$@"; }
q -M virt,highmem=off,dumpdtb="$o/virt.dtb" 2>/dev/null; dtc -q -I dtb -O dts "$o/virt.dtb" > "$o/virt.dts"
cat >> "$o/virt.dts" <<'D'
/ {
	reserved-memory {
		#address-cells = <2>; #size-cells = <2>; ranges;
		registers@7ff00000 { reg = <0 0x7ff00000 0 0x10000>; no-map; };
		linux,cma { compatible = "shared-dma-pool"; reusable; size = <0 0x4000000>; alloc-ranges = <0 0x40000000 0 0x20000000>; linux,cma-default; };
	};
	gpu@7ff00000 {
		compatible = "sony,cxd90014-sugilite";
		reg = <0 0x7ff00000 0 0x4000>, <0 0x7ff04000 0 4>, <0 0x7ff04010 0 4>, <0 0x7ff04020 0 4>, <0 0x7ff04030 0 4>, <0 0x7ff04040 0 8>, <0 0x7ff04050 0 8>, <0 0x50000000 0 0x1000000>;
		reg-names = "core", "port0", "port1", "port2", "port3", "clock", "reset", "companion";
		interrupts = <0 100 1>;
	};
};
D
dtc -q -I dts -O dtb "$o/virt.dts" -o "$o/test.dtb"
truncate -s 1G "$o/ram"; "$p/build/gpu/fake_gpu_host" "$o/ram" 0x40000000 0x7ff00000 > "$o/chip.log" 2>&1 & host=$!
q -M virt,highmem=off,memory-backend=ram -object "memory-backend-file,id=ram,size=1G,mem-path=$o/ram,share=on" -accel tcg,thread=multi -no-reboot -serial "file:$o/log" -dtb "$o/test.dtb" -kernel "$p/build/k-virt/arch/arm/boot/zImage" -initrd "$o/root.cpio" -append "console=ttyAMA0 loglevel=5" & pid=$!
for i in $(seq 100); do sleep 1; grep -q "TEST END" "$o/log" 2>/dev/null && break; kill -0 $pid 2>/dev/null || break; done
sleep 1; kill $pid $host 2>/dev/null || true; rm -f "$o/ram"; cat "$o/chip.log"; tr -d '\r' < "$o/log"
