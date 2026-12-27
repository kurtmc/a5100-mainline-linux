#!/bin/busybox sh
# Command prompt on the console for tools/camsh.py. Restarts the camera about 15 minutes after the last command.
/bin/busybox --install -s
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
mount -t devtmpfs dev /dev
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t tmpfs tmpfs /tmp
echo 4000 > /tmp/left
grep -q 'ILCE-5100' /proc/device-tree/model 2>/dev/null && while left=$(cat /tmp/left); [ "${left:-1}" -gt 0 ]; do
	mem w 0xf2402004 0x10	# restart the loader's 90 s watchdog
	echo $((${left:-1} - 1)) > /tmp/left
	sleep 20
done &
echo "A5100-INIT: mainline userspace is running"
dmesg -n 1
stty -echo -onlcr
while :; do
	setsid -c sh /proc/self/fd/0
	sleep 1
done
