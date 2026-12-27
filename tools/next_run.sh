#!/usr/bin/env bash
# One power-on: film, sample Sony's display timing, switch to mainline, then try the replay with the start step. RAM only.
set -uo pipefail
cd "$(dirname "$0")/.."; w() { python3 -c "
import sys; sys.path.insert(0,'tools'); import screen_hunt as h; sys.exit(0 if h.wait_usb('$1',$2) else 1)"; }
echo "$(date +%T) waiting for the camera"; w 054c:08e7 "${1:-7200}" || { echo "not switched on"; exit 1; }
pgrep -f 'ffmpeg.*video0' > /dev/null || { python3 -c "
import sys; sys.path.insert(0,'tools'); import screen_hunt as h; h.film_start()"; }
sleep 14; echo "$(date +%T) sampling"; timeout 50 .venv/bin/python tools/sample_sony.py; w 054c:08e7 30; sleep 3
echo "$(date +%T) switching"; timeout 60 .venv/bin/python tools/senser.py load build/nloader/payload.bin build/nloader/a5100_nload.ko > build/hunt/load5.log 2>&1; w 0525:a4a7 30 || exit 1
sleep 2; echo "$(date +%T) mainline up"; timeout 58 python3 tools/lf_test.py start-0001-wake start-0003 start-0002 start-1001
