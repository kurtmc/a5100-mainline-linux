#!/usr/bin/env bash
# Play a screen script on the camera's mainline kernel and photograph the screen while it runs: screen_test.sh [SCRIPT] [NAME]
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); script=${1:-$p/build/screen.txt}; name=${2:-screen}; cam="python3 -I $p/tools/camsh.py"; out=$p/build/webcam
shot() { ffmpeg -loglevel error -f v4l2 -input_format mjpeg -video_size 1920x1080 -i /dev/video0 -vf "select=gte(n\,20),crop=iw*0.5:ih*0.5:iw*0.25:ih*0.5" -frames:v 1 -q:v 2 -y "$out/$name-$1.jpg" < /dev/null; }
python3 "$p/tools/check_script.py" "$script"; mkdir -p "$out"; $cam push "$p/build/play" /tmp/play; $cam push "$script" /tmp/screen.txt
$cam run 'chmod +x /tmp/play; grep -c "/dev/nand\|nflash" /proc/mounts'  || true
shot before
$cam run '/tmp/play /tmp/screen.txt > /tmp/screen.log 2>&1 &'; sleep 4
shot 1 || true; $cam run 'cat /tmp/screen.log' || true
sleep 3; shot 2 || true
$cam run 'cat /tmp/screen.log; dmesg | grep -c "WARNING\|Unhandled\|BUG"' || true
