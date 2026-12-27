#!/usr/bin/env bash
# Wait for the camera (switched on, USB cable in), enter update mode and start the mainline kernel from RAM.
# The person at the camera presses the centre button when it says "Resets device".
cd "$(dirname "$0")/.." || exit 1
on() { for d in /sys/bus/usb/devices/*/; do [ "$(cat "$d/idVendor" 2>/dev/null):$(cat "$d/idProduct" 2>/dev/null)" = 054c:08e7 ] && return 0; done; return 1; }
end=$((SECONDS + ${1:-10800})); until on; do [ $SECONDS -lt $end ] || { echo "GAVE UP: camera not switched on"; exit 1; }; sleep 2; done
echo "camera on at $(date +%H:%M:%S)"; sleep 3
.venv/bin/python -W ignore -u tools/camera_session.py --no-backup > build/session.log 2>&1 & s=$!
trap 'kill $s 2>/dev/null' EXIT
sleep 2
for _ in $(seq 300); do
	grep -q 'SESSION READY' build/session.log && { .venv/bin/python -I -u tools/boot_mainline.py; exit; }
	kill -0 $s 2>/dev/null || break; sleep 1
done
echo "NOT STARTED: no shell"; tail -5 build/session.log; exit 1
