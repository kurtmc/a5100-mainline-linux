#!/bin/busybox sh
# Command prompt on the console for tools/camsh.py. Restarts the camera about 15 minutes after the last command.
/bin/busybox --install -s
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
mount -t devtmpfs dev /dev
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t tmpfs tmpfs /tmp
echo 4000 > /tmp/left
own=$(cat /sys/module/g_serial/parameters/enable 2>/dev/null)
[ "$own" = N ] && echo 45 > /tmp/left	# USB without g_serial, see below. If it fails nobody can talk to the camera, and it restarts after 15 minutes. tools/camsh.py sets this back when it connects
grep -q 'ILCE-5100' /proc/device-tree/model 2>/dev/null && while left=$(cat /tmp/left); [ "${left:-1}" -gt 0 ]; do
	mem w 0xf2402004 0x10	# restart the loader's 90 s watchdog
	{ echo > /sys/module/recorder/parameters/fed; } 2>/dev/null	# mainline/mach/recorder.c says in its record when this stops
	echo $((${left:-1} - 1)) > /tmp/left
	sleep 20
done &
# With "g_serial.enable=0" on its command line the kernel leaves the USB cable to usb.sh. The console is there from now on, so the command prompt moves to it.
[ "$own" = N ] && /usb.sh start
prompt() {
	[ "$own" = N ] && [ -c /dev/ttyGS0 ] && exec < /dev/ttyGS0 > /dev/ttyGS0 2>&1	# each time: the end of a shell cuts off everything that has its port open. /dev/console is spared
	stty -echo -onlcr
}
prompt
echo "A5100-INIT: mainline userspace is running"
dmesg -n 1
while :; do
	setsid -c sh /proc/self/fd/0
	sleep 1
	prompt
done
