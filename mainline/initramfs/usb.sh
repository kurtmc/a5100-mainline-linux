#!/bin/busybox sh
# The camera's end of the USB cable: the two serial ports that the tools use, as g_serial has them, and a card reader that is empty until somebody wants to see the photos on a computer.
# usb.sh start             for init.sh. If it does not work, the kernel's g_serial does its part
# usb.sh photos [DISK]     put the memory card into the card reader. The computer can only read. Again, when there are new photos: a computer that has the card open does not see them
# usb.sh eject             take it out
# usb.sh mtp               offer Android's photos with MTP as well, when Android was told to (svc usb setFunctions mtp). All of USB goes away for a second
# Endpoints: 3 for each serial port, 2 for the card reader, MTP 3. That is all 11 that the camera's controller has.
g=/sys/kernel/config/usb_gadget/a5100
put() { echo "$2" > "$g/$1"; }
case $1 in
start)
	[ -d /sys/kernel/config/usb_gadget ] || mount -t configfs none /sys/kernel/config 2> /dev/null
	udc=$(ls /sys/class/udc 2> /dev/null | head -n 1); [ -n "$udc" ] || exit 1
	if mkdir $g 2> /dev/null; then
		mkdir $g/strings/0x409 $g/configs/c.1 $g/configs/c.1/strings/0x409 $g/functions/acm.0 $g/functions/acm.1 $g/functions/mass_storage.0
		put idVendor 0x0525; put idProduct 0xa4a7  # g_serial's. tools/camsh.py looks for them
		put bDeviceClass 0xef; put bDeviceSubClass 2; put bDeviceProtocol 1  # several functions in one device
		put strings/0x409/manufacturer "Linux"; put strings/0x409/product "a5100"; put configs/c.1/strings/0x409/configuration "serial ports and photos"
		put configs/c.1/bmAttributes 0xc0; put configs/c.1/MaxPower 2
		put functions/mass_storage.0/lun.0/removable 1; put functions/mass_storage.0/lun.0/ro 1; put functions/mass_storage.0/lun.0/inquiry_string "a5100   memory card     1"
		for f in acm.0 acm.1 mass_storage.0; do ln -s $g/functions/$f $g/configs/c.1/$f; done
		put UDC "$udc" && exit 0
		rm $g/configs/c.1/*.[01]; rmdir $g/functions/* $g/configs/c.1/strings/0x409 $g/configs/c.1 $g/strings/0x409 $g
	fi
	echo 1 > /sys/module/g_serial/parameters/enable;;
photos)
	disk=${2:-$(sed -n 's|^\(/dev/mmcblk[0-9]*\)[p0-9]* /mnt .*|\1|p' /proc/mounts)}
	[ -n "$disk" ] && "$0" eject && sync && echo 1 > /proc/sys/vm/drop_caches && put functions/mass_storage.0/lun.0/file "$disk";;
eject) [ -z "$(cat $g/functions/mass_storage.0/lun.0/file)" ] || put functions/mass_storage.0/lun.0/forced_eject 1;;
mtp)
	[ -L $g/configs/c.1/ffs.mtp ] && exit
	(	# Not in front: this may have been typed into one of the ports that go away
		trap '' HUP; sleep 1; udc=$(cat $g/UDC); put UDC ""
		ln -s $g/functions/ffs.mtp $g/configs/c.1/ffs.mtp && put UDC "$udc" || { rm $g/configs/c.1/ffs.mtp; put UDC "$udc"; exit; }
		for s in CONNECTED CONFIGURED; do sleep 1; echo $s > /sys/class/android_usb/android0/state; done	# now Android starts its MTP server
	) > /dev/null 2>&1 < /dev/null &;;
*) sed -n 2,7p "$0"; exit 1;;
esac
