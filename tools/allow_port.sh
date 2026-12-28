#!/usr/bin/env bash
# Let the logged-in user switch the USB port that the camera is plugged into off and on, so that the cable can stay in. Lasts until the next reboot.
# Run with sudo while the camera is plugged in and on. Off: echo 1 > FILE. On: echo 0 > FILE.
set -euo pipefail
user=${SUDO_USER:?run this with sudo}
for d in /sys/bus/usb/devices/*; do
	[ -f "$d/idVendor" ] || continue
	id=$(cat "$d/idVendor"):$(cat "$d/idProduct")
	[[ $id == 054c:* || $id == 0525:a4a7 ]] || continue
	file=$(readlink -f "$d/port")/disable
	[ -f "$file" ] || { echo "no switch for the port of $id"; exit 1; }
	chown "$user" "$file"
	echo "$user can now switch the port of $id: $file"
	exit 0
done
echo "camera not found"
exit 1
