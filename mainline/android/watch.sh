#!/bin/busybox sh
# Runs beside Android: prints how the start gets on, how much memory is left, and Android's log if a.log=1 is on the kernel command line. a.watch=SECONDS: power off after that time.
PATH=/sbin:/bin:/usr/sbin:/usr/bin; export PATH
arg() { echo " $(cat /proc/cmdline) $WORDS " | sed -n "s/.* a\.$1=\([^ ]*\) .*/\1/p"; }
end=$(arg watch); log=$(arg log); r=/run/android; last=; told=
pid=; i=0; while [ -z "$pid" ] && [ $i -lt 60 ]; do sleep 1; i=$((i+1)); pid=$(for p in /proc/[0-9]*; do [ "$(sed -n 's/^NSpid:[^0-9]*[0-9]*[^0-9]*//p' $p/status 2>/dev/null)" = 1 ] && [ "$(cat $p/comm)" = init ] && echo ${p#/proc/}; done | head -1); done
echo "WATCH Android's init is process $pid"
in_android() { nsenter -t "$pid" -r -m -p -i -u /system/bin/sh -c "PATH=/system/bin:/vendor/bin $*" 2>/dev/null; }
[ "$log" = 1 ] && (while :; do in_android "logcat -b all -v uptime -T 1" ; sleep 2; done > /dev/ttyAMA0) &
while :; do
	t=$(cut -d. -f1 /proc/uptime)
	[ -d "/proc/$pid" ] || { echo "WATCH Android's init has ended"; tail -20 /run/init.log; [ -n "$end" ] || exit; end=0; }  # without a.watch, as on the camera, the machine stays on
	set -- $(awk '/^MemTotal/{t=$2}/^MemAvailable/{a=$2}/^SwapTotal/{s=$2}/^SwapFree/{f=$2} END{print int(t/1024), int(a/1024), int((s-f)/1024)}' /proc/meminfo)
	[ -n "$last" ] && n=1 || n=$(in_android "getprop sys.boot_completed; getprop init.svc.zygote; getprop init.svc.surfaceflinger; getprop init.svc.bootanim" | tr '\n' ' ')
	most=$(grep -s ^Threads /proc/[0-9]*/status | sed 's|/proc/\([0-9]*\)/status:Threads:.\(.*\)|\2 \1|' | sort -rn | head -1)
	set -- "$@" $(cat /proc/loadavg)
	echo "WATCH ${t}s of $1 MB: $2 MB free, $3 MB swapped, load $4, ${7#*/} threads (${most% *} in $(tr '\0' ' ' < /proc/${most#* }/cmdline 2>/dev/null)). booted, zygote, surfaceflinger, animation: $n"
	case "$n" in 1*) [ -z "$last" ] && { last=$t; echo "WATCH ANDROID IS UP after ${t}s"; };; esac
	# The images' battery service is a stand-in that always says 85% and charging. While the camera is on it does not charge
	b=$(cat /sys/class/power_supply/battery/capacity 2>/dev/null)
	[ -n "$last" ] && [ "${b:-0}" -gt 0 ] && [ "$b" != "$told" ] && { in_android "cmd battery unplug; cmd battery set status 3; cmd battery set level $b" > /dev/null; told=$b; }
	[ -n "$end" ] && [ "$t" -gt "$end" ] && { dmesg | tail -40; tail -20 /run/init.log; echo "WATCH the end"; poweroff -f; }
	sleep 10
done
