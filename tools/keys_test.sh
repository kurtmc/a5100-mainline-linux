#!/usr/bin/env bash
# From the pin of the shutter button to a program, with the camera's kernel on the emulated camera (tools/keys_test.c): keys_test.sh [KERNEL]    KERNEL: folder with arch/arm/boot/zImage and cxd90014-ilce-5100.dtb
# First with our driver (mainline/drivers/ilce5100-keys.c), then with gpio-keys-polled, which the device tree had before.
# It prints when a program with serve's priority hears a press, with quiet processors and with twice as many busy programs as processors. On the camera's kernel of 31 December: 4 ms (most 9) and 14 ms (most 24), busy or not.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); k=$(realpath "${1:-$p/build/k-camera}"); w=$(mktemp -d "$p/build/keys-test.XXXX"); trap 'rm -rf "$w"' EXIT; s=$p/vendor/mainline/linux-7.4
c="clang --target=arm-linux-gnueabi -march=armv7-a -marm -mfloat-abi=soft -static -nostdlib -fuse-ld=lld"; at=$((0x81528000)); tree=$((at + 0x1000)) files=$((at + 0x20000)) kernel=$((at + 0x40000))
$c -Os -Wall -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -isystem "$s/tools/include/nolibc" -isystem "$p/build/uapi/include" -include "$s/tools/include/nolibc/nolibc.h" "$p/tools/keys_test.c" -o "$w/init"
printf 'dir /dev 0755 0 0\nnod /dev/console 0600 0 0 c 5 1\nfile /keys_test %s 0755 0 0\n' "$w/init" > "$w/list"; python3 "$p/tools/make_cpio.py" "$w/list" "$w/initrd"
$c -DDTB=$tree -DKERNEL=$kernel -Wl,--oformat=binary,--build-id=none,-Ttext=$(printf 0x%x $at) -o "$w/start" "$p/tools/keys_test_start.S"
part() { [ "$(stat -c %s "$1")" -le $(($3 - $2)) ] || { echo "$1 is too large"; exit 1; }; dd if="$1" of="$w/all" bs=4096 seek=$((($2 - at) / 4096)) conv=notrunc status=none; }
for driver in sony,ilce-5100-keys gpio-keys-polled; do
	cp "$k/cxd90014-ilce-5100.dtb" "$w/dtb"; fdtput -t s "$w/dtb" /keys-gpio compatible "$driver"
	fdtput -t s "$w/dtb" /soc/display@f3441300 status disabled  # the emulator has none
	fdtput -t s "$w/dtb" /chosen bootargs "console=ttyAMA0 rdinit=/keys_test ${WORDS:-}"; fdtput -t x "$w/dtb" /chosen linux,initrd-start $(printf %x $files); fdtput -t x "$w/dtb" /chosen linux,initrd-end $(printf %x $((files + $(stat -c %s "$w/initrd"))))
	rm -f "$w/all"; part "$w/start" $at $tree; part "$w/dtb" $tree $files; part "$w/initrd" $files $kernel; part "$k/arch/arm/boot/zImage" $kernel $((kernel + 0x2000000))
	timeout 120 "$p/vendor/qemu/build/qemu-system-arm" -M cxd90014 -display none -monitor none -serial "file:$w/log" -no-reboot -kernel "$w/all" < /dev/null 2> /dev/null & q=$!
	for i in $(seq 110); do sleep 1; grep -aq "KEYS end" "$w/log" 2> /dev/null && break; done; kill $q 2> /dev/null || true; wait $q 2> /dev/null || true
	echo "$driver"; tr -d '\r' < "$w/log" | grep -aE "KEYS .*:" || { echo "nothing came:"; tail -n 15 "$w/log"; }
done
