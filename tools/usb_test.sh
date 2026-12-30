#!/usr/bin/env bash
# Both ends of the USB cable in one emulated machine: mainline/initramfs/init.sh and usb.sh make the camera's end out of the kernel's pretend controller (dummy_hcd), and the same kernel is the computer. No Android. About a minute.
# usb_test.sh [KERNEL]    KERNEL: folder of a kernel for the emulated machine, default build/k-virt. It needs tools/build_android_kernel.sh virt from after usb.sh was made
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); k=$(realpath "${1:-$p/build/k-virt}"); w=$(mktemp -d "$p/build/usb-test.XXXX"); trap 'rm -rf "$w"' EXIT; t=$p/vendor/hosttools/root
mkdir -p "$w/DCIM/101MSDCF"; head -c 3000000 /dev/urandom > "$w/DCIM/101MSDCF/DSC01234.JPG"; sum=$(md5sum < "$w/DCIM/101MSDCF/DSC01234.JPG" | cut -c1-32)
python3 -I "$p/tools/exfat_image.py" "$w/card" new 256M; python3 -I "$p/tools/exfat_image.py" "$w/card" put "$w/DCIM" DCIM
# The pretend controller copies with the processor, and the computer's driver for memory sticks refuses such a one in a kernel that can have memory without fixed addresses (CONFIG_HIGHMEM). This machine has none, so the check goes.
s=$p/vendor/mainline/linux-7.4; cp -r "$s/drivers/usb/storage" "$w/stick"; sed -i 's/if (IS_ENABLED(CONFIG_HIGHMEM) &&$/if (0 \&\&/; s|"../../scsi/|"|' "$w"/stick/*.c
PATH=$p/vendor/hosttools/rustbin:$t/usr/bin:$PATH make -s -C "$s" LLVM=1 ARCH=arm O="$k" M="$w/stick" CONFIG_USB_UAS= modules 2>&1 | grep -v rustfmt || true
modules="bsg scsi_common scsi_mod sd_mod usb-storage cdc-acm dummy_hcd"
cat > "$w/init" <<S
#!/bin/busybox sh
/bin/busybox --install -s; export PATH=/bin:/sbin:/usr/bin:/usr/sbin; mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sysfs /sys
for m in $modules; do insmod /m/\$m.ko; done
grep -q broken /proc/cmdline && mount -t configfs none /sys/kernel/config && mkdir /sys/kernel/config/usb_gadget/a5100  # then usb.sh can't make its own
sh /test.sh > /dev/ttyAMA0 2>&1 &
exec /init.sh
S
cat > "$w/test.sh" <<S
good() { echo "good \$1"; }; bad() { echo "BAD  \$1"; }
is() { if [ "\$2" = "\$3" ]; then good "\$1"; else bad "\$1: \$2 in place of \$3"; fi; }
until_there() { i=0; while [ \$i -lt 60 ] && ! [ -e \$1 ]; do sleep 0.5; i=\$((i+1)); done; }
mkdir -p /mnt /pc; mount -t exfat -o noatime,uid=1023,gid=1023 /dev/vda /mnt
until_there /dev/ttyACM1; sleep 1; stty -F /dev/ttyACM0 raw -echo; stty -F /dev/ttyACM1 raw -echo
# The kernel's log goes to the first port, too, and until stty has done its work this end sends it back as commands. Ctrl-D ends what they left open, and init.sh starts the next shell. That has to work, too.
prompt() { for i in 1 2 3 4 5; do (timeout 4 cat < /dev/ttyACM0 > /tmp/got &); printf '\n\004' > /dev/ttyACM0; sleep 2; echo 'echo answer \$((6*7))' > /dev/ttyACM0; sleep 2; grep -q "answer 42" /tmp/got && break; done  # as tools/camsh.py does it
	is "the command prompt answers on the first port\$1" "\$(tr -d '\r' < /tmp/got | grep -o 'answer 42')" "answer 42"; grep -q "answer 42" /tmp/got || cat /tmp/got; }
second() { stty -F /dev/ttyGS1 raw -echo; (timeout 5 head -c 6 < /dev/ttyGS1 > /tmp/got1 &); sleep 1; echo hello > /dev/ttyACM1; sleep 1; is "the second port\$1" "\$(cat /tmp/got1)" hello; }
d=\$(dirname \$(grep -l 0525 /sys/bus/usb/devices/*/idVendor)); ends=\$(cat \$d/*:*/bNumEndpoints | awk '{n+=("0x" \$1)+0} END{print n}')
is "the serial ports are the first interfaces" "\$(ls -d \$d/*:?.0/tty/ttyACM0 \$d/*:?.2/tty/ttyACM1 | wc -l)" 2
if grep -q broken /proc/cmdline; then is "g_serial does it when usb.sh can't, endpoints" "\$ends" 6; prompt; second; echo THE END; exit; fi
until_there /dev/sda; is "endpoints in use" "\$ends" 8; prompt; second
is "the card reader is empty" "\$(cat /sys/block/sda/size)" 0
/usb.sh photos /dev/vda; sleep 3; mount -t exfat -o ro /dev/sda /pc 2>&1
is "the photo on the computer" "\$(md5sum < /pc/DCIM/101MSDCF/DSC01234.JPG | cut -c1-32)" $sum
is "the computer can't write" "\$(cat /sys/block/sda/ro)" 1
cp /mnt/DCIM/101MSDCF/DSC01234.JPG /mnt/DCIM/101MSDCF/DSC01235.JPG && good "the camera can still write"
umount /pc; /usb.sh photos /dev/vda; sleep 3; mount -t exfat -o ro /dev/sda /pc 2>&1
is "a new photo after putting the card in again" "\$(md5sum < /pc/DCIM/101MSDCF/DSC01235.JPG | cut -c1-32)" $sum
(timeout 20 md5sum /pc/DCIM/101MSDCF/* > /tmp/sums) & second " while the computer reads"
/usb.sh eject; is "taken out while the computer has it open" "\$(cat /sys/kernel/config/usb_gadget/a5100/functions/mass_storage.0/lun.0/file)" ""; umount /pc; dd if=/dev/sda of=/dev/null count=1 2> /dev/null && bad "the computer still reads the card"
prompt " after that"
echo "/usb.sh mtp" > /dev/ttyACM0; i=0; while [ \$i -lt 20 ] && [ -e /dev/ttyACM0 ]; do sleep 0.2; i=\$((i+1)); done; [ \$i -lt 20 ] && good "MTP takes USB away"  # there is no Android here, so MTP can't start
until_there /dev/ttyACM1; sleep 1; stty -F /dev/ttyACM0 raw -echo; stty -F /dev/ttyACM1 raw -echo; prompt " when MTP did not start"; second " when MTP did not start"
dmesg | grep -iE "bug:|oops|stall" | head
echo THE END
S
{ printf 'dir /m 0755 0 0\nfile /init %s 0755 0 0\nfile /init.sh %s 0755 0 0\nfile /usb.sh %s 0755 0 0\nfile /test.sh %s 0755 0 0\n' "$w/init" "$p/mainline/initramfs/init.sh" "$p/mainline/initramfs/usb.sh" "$w/test.sh"
for m in $modules; do f=$(find "$w/stick" "$k/drivers" "$k/block" -name "$m.ko" | head -n 1); [ -z "$f" ] || printf 'file /m/%s.ko %s 0644 0 0\n' "$m" "$f"; done; } > "$w/list"
python3 "$p/tools/make_cpio.py" "$w/list" "$w/more.cpio"; cat "$p/build/initramfs.cpio" "$w/more.cpio" > "$w/initrd"
for words in "" broken; do
	LD_LIBRARY_PATH=$t/usr/lib timeout 200 "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -M virt,highmem=off -cpu cortex-a15 -smp 2 -m 256 -accel tcg,thread=multi -global virtio-mmio.force-legacy=false -display none -serial "file:$w/log$words" -no-reboot -kernel "$k/arch/arm/boot/zImage" -initrd "$w/initrd" \
		-drive "if=none,id=d,file=$w/card,format=raw" -device virtio-blk-device,drive=d -append "console=ttyAMA0 console=ttyGS0 g_serial.n_ports=2 g_serial.enable=0 $words" & q=$!
	for i in $(seq 120); do sleep 1; grep -q "THE END" "$w/log$words" 2> /dev/null && break; done; kill $q; wait $q 2> /dev/null || true
	tr -d '\r' < "$w/log$words" | sed -n '/Run \/init/,$p' | grep -vE '^\['
done
[ "$(cat "$w"/log* | grep -c "THE END")" = 2 ] && ! grep -q "^BAD" "$w"/log*
