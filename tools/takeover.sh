#!/usr/bin/env bash
# Start mainline Linux on the camera: takeover.sh [SECONDS TO WAIT]. Switch the camera on normally, with the USB cable in and "USB Connection" set to MTP.
# Uses the camera's memory only. Taking the battery out always brings Sony's software back.
set -uo pipefail
cd "$(dirname "$0")/.."
usb() { local d; for d in /sys/bus/usb/devices/*/; do [ "$(cat "$d/idVendor" 2>/dev/null):$(cat "$d/idProduct" 2>/dev/null)" = "$1" ] && return 0; done; return 1; }
wait_usb() { local end=$((SECONDS + $2)); until usb "$1"; do [ $SECONDS -lt $end ] || return 1; sleep 0.5; done; }
usb 0525:a4a7 && { echo "mainline is already running"; exit 0; }
echo "waiting for the camera"; wait_usb 054c:08e7 "${1:-600}" || { echo "NOT STARTED: no camera in MTP mode"; exit 1; }
sleep 9 # Sony's software is still starting
echo "camera found, switching"; timeout 60 .venv/bin/python tools/senser.py load build/nloader/payload.bin build/nloader/a5100_nload.ko > build/takeover.log 2>&1
wait_usb 0525:a4a7 30 || { tail -5 build/takeover.log; echo "NOT STARTED: see build/takeover.log"; exit 1; }
sleep 2; timeout 20 python3 -I tools/camsh.py run 'uname -a; uptime'
