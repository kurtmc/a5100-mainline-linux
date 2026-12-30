#!/usr/bin/env bash
# Test the sound driver (mainline/drivers/sound-cxd90014.c) in an emulated machine with the pretend hardware of mainline/initramfs/sound_sim.h: sound_test.sh. Needs the kernel from tools/build_android_kernel.sh virt. Takes a minute.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); t=$p/vendor/hosttools/root; o=$p/build/sound/test; b=$p/build; [ -d "$b/k-virt" ] || b=$b/main
"$p/tools/build_sound.sh" virt > /dev/null; rm -rf "$o"; mkdir -p "$o/root/"{bin,dev,proc,sys,m}
cp "$p/vendor/alpine/bb/bin/busybox.static" "$o/root/bin/busybox"; cp "$p/build/sound/virt/"* "$o/root/m/"
k=$p/vendor/mainline/linux-7.4
clang --target=arm-linux-gnueabi -march=armv7-a -marm -mfloat-abi=soft -static -nostdlib -fuse-ld=lld -Os -Wall -Wno-unused-function -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -isystem "$k/tools/include/nolibc" -isystem "$b/uapi/include" -include "$k/tools/include/nolibc/nolibc.h" "$p/mainline/initramfs/beep.c" -o "$o/root/bin/beep"
cat > "$o/root/init" <<'I'
#!/bin/busybox sh
/bin/busybox --install -s /bin; export PATH=/bin
mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sys /sys; s=/sys/module/sound_cxd90014/parameters
v() { cat $s/$1; }
check() { [ "$2" = "$3" ] && echo "good $1" || echo "BAD  $1: $2, not $3"; }
# The first frame of the display after the start is lost, see sound_play().
most() { [ "$2" -le "$3" ] && [ "$2" -gt $(($3 - $4)) ] && echo "good $1, $2 of $3" || echo "BAD  $1: $2 of $3"; }
off() { check "$1: everything off" "$(v gates)" 0; }
set -- $(cat /m/order); for m in $1 $2 $3 $4; do insmod /m/$m.ko; done
for n in 1 2 3; do insmod /m/sound-cxd90014.ko trial=$n; check "trial $n: clock off, no wrong access, no card" "$(v gates) $(v wrong) $(ls /proc/asound | grep -c card0)" "0 0 0"; rmmod sound-cxd90014; done
insmod /m/sound-cxd90014.ko; cat /proc/asound/cards /proc/asound/pcm; mkdir -p /dev/snd
off "loaded"
beep; off "after a tone"; echo 0 > $s/heard; echo 0 > $s/breaks
beep count 48000; most "frames reach the speaker" "$(v heard)" $((47 * 1024)) 1500; check "in order" "$(v breaks)" 0; off "after counting"
beep record /r.wav 1; ls -l /r.wav; off "after recording"
echo 0 > $s/heard; echo 0 > $s/breaks; beep count 144000 record; most "with recording" "$(v heard)" $((141 * 1024)) 4000; check "one gap, when the recording began" "$(v breaks)" 1; most "and only its first frames are missing" "$(v jump)" 2400 2399; off "after both"
beep volume 5; beep mute 1; echo 0 > $s/heard; beep count 24000; check "silent while muted" "$(v heard)" 0; beep mute 0
beep 500 20000 & sleep 2; kill -9 $!; wait; off "the player is dead"
beep 500 20000 & sleep 2; kill -STOP $!; sleep 5; off "the player hangs"; kill -CONT $!; sleep 1; kill -9 $!; wait; off "it went on and died"
echo 4 > $s/fault; beep 500 100; echo 0 > $s/fault; beep 500 100; off "a ring did not end, and then again"
echo 300 > $s/stall; r=$(beep count 48000 2>&1); check "a ring that went round unseen is a gap" "$r" "playing: error 32"; off "after that gap"
check "nothing without its clock" "$(v wrong)" 0
rmmod sound-cxd90014 && echo "good driver removed"
dmesg | grep -iE "sound:|bug|warn|oops|deadlock|sleeping"; echo TEST END; poweroff -f
I
chmod +x "$o/root/init"; (cd "$o/root" && find . | cpio -o -H newc -R 0:0 2>/dev/null) > "$o/root.cpio"
LD_LIBRARY_PATH=$t/usr/lib timeout 200 "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -cpu cortex-a15,neon=off,vfp-d32=off -smp 4 -m 256 -display none -M virt,highmem=off -accel tcg,thread=multi -no-reboot -serial "file:$o/log" -kernel "$b/k-virt/arch/arm/boot/zImage" -initrd "$o/root.cpio" -append "console=ttyAMA0 quiet rdinit=/init" || true
tr -d '\r' < "$o/log"; ! grep -q BAD "$o/log" && grep -q "TEST END" "$o/log" && echo "SOUND TEST OK"
