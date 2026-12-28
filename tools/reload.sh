#!/usr/bin/env bash
# Replace the kernel running on the camera with build/loader/payload.bin, without a restart and without touching flash: reload.sh [-p PORT] [dry]. PAYLOAD=FILE takes another kernel, for example build/reload/android.bin.
# Needs the restart module that belongs to the kernel that is running now: build/reload/BUILD_NUMBER/a5100_reload.ko, with the kernel's name before the number if it is not the ordinary one (tools/build_reload.sh).
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); port=(); [ "${1:-}" = -p ] && { port=(-p "$2"); shift 2; }
cam() { timeout "${T:-60}" python3 -I "$p/tools/camsh.py" "${port[@]}" "$@"; }
new=${PAYLOAD:-$p/build/loader/payload.bin}; old=$(cam run 'uname -v'); r=$(cam run 'uname -r'); n=${old%% *}; n=${n#\#}; [ "$r" = 7.4.0 ] || n=$r-$n; ko=$p/build/reload/$n/a5100_reload.ko; [ -f "$ko" ] || { echo "no restart module for kernel $n"; exit 1; }
grep -q "$(strings -n 8 "$ko" | grep -o 'vermagic=.*' | cut -d= -f2 | cut -d' ' -f1)" <(cam run 'uname -r') || { echo "module does not match"; exit 1; }
sum=$(python3 -I - "$new" <<'P'
import struct, sys
d = open(sys.argv[1], 'rb').read(); s = 0
for w in struct.unpack('<%dI' % (len(d) // 4), d): s = ((s << 1 | s >> 31) + w) & 0xffffffff
print('0x%08x' % s)
P
)
cam run 'grep -c "nand\|nflash" /proc/mounts' || true
cam push "$new" /tmp/payload.bin; cam push "$ko" /tmp/a5100_reload.ko
cam run "insmod /tmp/a5100_reload.ko sum=$sum dry=1; dmesg | grep a5100-reload | tail -2" | tee /dev/stderr | grep -q 'dry run passed' || { echo "dry run did not pass, nothing started"; exit 1; }
[ "${1:-}" = dry ] && exit 0
echo "was: $old"; cam run "(sleep 1; insmod /tmp/a5100_reload.ko sum=$sum) > /dev/null 2>&1 &"; sleep 4
for i in $(seq 40); do now=$(T=15 cam run 'cat /proc/uptime; uname -v' 2>/dev/null) && { up=${now%% *}; [ "${up%.*}" -lt 60 ] && { echo "now, after about $((i * 2 + 2)) s: $now"; exit 0; }; }; sleep 2; done
echo "NO ANSWER after the restart"; exit 1
