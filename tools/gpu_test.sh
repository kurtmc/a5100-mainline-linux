#!/usr/bin/env bash
# Test the driver of the graphics chip in an emulated machine, where tools/fake_gpu.c and tools/fake_gpu_host.c play the chip: gpu_test.sh. gpu_test.sh count: who waits for whom when the processor is busy, on one processor with a clock that counts instructions, because times on a laptop with other work say nothing; without the
# priorities (hurry=0) the chip has to wait. Needs the kernel from tools/build_android_kernel.sh virt. Takes half a minute.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); t=$p/vendor/hosttools/root; o=$p/build/gpu/test
rm -rf "$o"; mkdir -p "$o/root/"{bin,dev,proc,sys}; "$p/tools/build_helpers.sh"
cp "$p/vendor/alpine/bb/bin/busybox.static" "$o/root/bin/busybox"; cp "$p"/build/{gputest,gpurun} "$o/root/bin/"; mkdir "$o/root/job"; python3 "$p/tools/gpu.py" "$o/root/job"; "$p/tools/fake_gpu_machine.sh" "$o" 1024
cat > "$o/root/init" <<'I'
#!/bin/busybox sh
/bin/busybox --install -s /bin; export PATH=/bin
mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sys /sys
sh /gpu/start.sh && gputest | tail -1; dmesg | grep -q "did not finish" && echo "BAD  a job hangs without the word for it" || echo "GOOD without a word nothing hangs"
gputest hang; gputest refuses; for i in 1 2 3; do gputest pictures | grep picture; done
cat /sys/bus/platform/devices/*.gpu/power/runtime_status; sleep 1; cat /sys/bus/platform/devices/*.gpu/power/runtime_status
grep -i cma /proc/meminfo; (gputest fill & gputest fill & gputest fill; wait) | grep good; grep -i cmafree /proc/meminfo
gpurun /job/in /out; echo "gpurun ended with $?"; [ "$(tail -c 8192 /out | md5sum | cut -c1-32)" = "$(cat /job/expect)" ] && echo "GOOD jobs from the laptop" || echo "BAD  jobs from the laptop"
rmmod sugilite && echo "driver removed"; insmod /gpu/sugilite.ko && gputest fill | tail -1
dmesg | grep -iE "sugilite|cma|bug|warn|oops" ; echo TEST END; poweroff -f
I
[ "${1:-}" != count ] || cat > "$o/root/init" <<'I'
#!/bin/busybox sh
/bin/busybox --install -s /bin; export PATH=/bin
mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sys /sys
sh /gpu/start.sh; for i in 1 2 3; do for h in 0 1; do rmmod sugilite; insmod /gpu/sugilite.ko hurry=$h; echo "hurry=$h"; gputest busy | grep -E " us|chip"; gputest sensor | grep -E " us|sensor"; done; done
echo TEST END; poweroff -f
I
clock=(-accel tcg,thread=multi); words=; [ "${1:-}" != count ] || clock=(-accel tcg,thread=single -icount shift=1,sleep=off) words=nr_cpus=1
chmod +x "$o/root/init"; (cd "$o/root" && find . | cpio -o -H newc -R 0:0 2>/dev/null) > "$o/root.cpio"; cat "$o/gpu.cpio" >> "$o/root.cpio"
q() { LD_LIBRARY_PATH=$t/usr/lib "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -cpu cortex-a15,neon=off,vfp-d32=off -smp 4 -m 1024 -display none "$@"; }
truncate -s 1G "$o/ram"; "$p/build/gpu/fake_gpu_host" "$o/ram" 0x40000000 "$(cat "$o/REGISTERS")" > "$o/chip.log" 2>&1 & host=$!
q -M virt,highmem=off,memory-backend=ram -object "memory-backend-file,id=ram,size=1G,mem-path=$o/ram,share=on" "${clock[@]}" -no-reboot -serial "file:$o/log" -dtb "$o/machine.dtb" -kernel "$p/build/k-virt/arch/arm/boot/zImage" -initrd "$o/root.cpio" -append "console=ttyAMA0 loglevel=5 $words" & pid=$!
for i in $(seq ${PATIENCE:-100}); do sleep 1; grep -q "TEST END" "$o/log" 2>/dev/null && break; kill -0 $pid 2>/dev/null || break; done
sleep 1; kill $pid $host 2>/dev/null || true; rm -f "$o/ram"; cat "$o/chip.log"; tr -d '\r' < "$o/log"
