#!/bin/busybox sh
# Runs beside Android: prints how the start gets on, how much memory is left, and Android's log if a.log=1 is on the kernel command line. a.watch=SECONDS: power off after that time. a.stuck=SECONDS: after
# so long without a home screen the start counts as stuck (240 if it isn't given).
# It runs as long as the camera is on, so it starts programs only when there is something to do.
PATH=/sbin:/bin:/usr/sbin:/usr/bin; export PATH
arg() { echo " $(cat /proc/cmdline) $WORDS " | sed -n "s/.* a\.$1=\([^ ]*\) .*/\1/p"; }
end=$(arg watch); log=$(arg log); stuck=$(arg stuck); told=; up=; pid=
read -r t _ < /proc/uptime; stuck=$((${t%.*} + ${stuck:-240}))
# Waiting without a new process for each second: nobody ever writes into this pipe
mkfifo /run/never 2> /dev/null; exec 9<> /run/never
pause() { read -r -t "$1" _ <&9; }
while [ -z "$pid" ]; do
	pause 1
	for p in /proc/[0-9]*; do read -r n < "$p/comm" && [ "$n" = init ] && [ "$(sed -n 's/^NSpid:[^0-9]*[0-9]*[^0-9]*//p' "$p/status")" = 1 ] && pid=${p#/proc/} && break; done 2> /dev/null
done
echo "WATCH Android's init is process $pid"
in_android() { nsenter -t "$pid" -r -m -p -i -u /system/bin/sh -c "PATH=/system/bin:/vendor/bin $*" 2>/dev/null 9<&-; }
[ "$log" = 1 ] && (while :; do in_android "logcat -b all -v monotonic -T 1" ; sleep 2; done > /dev/ttyAMA0) &
look() {
	while read -r n v _; do case $n in MemTotal:) total=$((v/1024));; MemAvailable:) free=$((v/1024));; SwapTotal:) swap=$v;; SwapFree:) swap=$(((swap-v)/1024)); break;; esac; done < /proc/meminfo
	read -r load _ _ n _ < /proc/loadavg
	echo "WATCH ${t}s of $total MB: $free MB free, $swap MB swapped, load $load, ${n#*/} threads"
}
next=0
while :; do
	read -r t _ < /proc/uptime; t=${t%.*}
	# A short start that is stuck, see boot.sh
	[ -z "$up" ] && [ -f /data/a5100/trying ] && { [ "$t" -gt "$stuck" ] || [ ! -d "/proc/$pid" ]; } && [ ! -s /data/a5100/trying ] && { echo "WATCH the short start is stuck"; echo xx > /data/a5100/trying; fsync /data/a5100/trying; }
	[ -d "/proc/$pid" ] || { echo "WATCH Android's init has ended"; tail -20 /run/init.log; [ -n "$end" ] || exit; end=0; }  # without a.watch, as on the camera, the machine stays on
	[ -z "$up" ] && [ -e /dev/a5100/up ] && { up=$t; next=0; echo "WATCH ANDROID IS UP after ${t}s"; }  # from a5100-settings.rc
	[ "$t" -ge "$next" ] && { look; [ -n "$up" ] && next=$((t + 60)) || next=$((t + 10)); }
	# The images' battery service is a stand-in that always says 85% and charging. While the camera is on it does not charge
	b=0; [ -n "$up" ] && [ -e /sys/class/power_supply/battery/capacity ] && read -r b < /sys/class/power_supply/battery/capacity
	[ "${b:-0}" -gt 0 ] && [ "$b" != "$told" ] && { in_android "cmd battery unplug; cmd battery set status 3; cmd battery set level $b" > /dev/null; told=$b; }
	[ -n "$end" ] && [ "$t" -gt "$end" ] && { dmesg | tail -40; tail -20 /run/init.log; echo "WATCH the end"; poweroff -f; }
	[ -n "$up" ] && pause 20 || pause 1
done
