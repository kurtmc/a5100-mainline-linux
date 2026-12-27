#!/usr/bin/env bash
# Boot the update-mode kernel in the emulator, then print Sony's own kernel log from the emulated RAM. Usage: emu_sony_log.sh SECONDS INITRD
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); d=$p/build/dry; rm -f "$d/mon.sock" "$d/ram.bin"
"$p/tools/emulate.sh" $(($1 + 15)) "$2" -monitor "unix:$d/mon.sock,server=on,wait=off" > "$d/emu.log" 2>&1 & q=$!
sleep "$1"
python3 -I - "$d/mon.sock" "$d/ram.bin" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); s.settimeout(10); s.recv(4096)
s.sendall(b'pmemsave 0x80000000 0x4000000 "%s"\n' % sys.argv[2].encode()); time.sleep(3); s.sendall(b'quit\n'); time.sleep(.5)
PY
wait $q || true
strings -n 8 "$d/ram.bin" | grep -aE '^<[0-9]>\[ *[0-9]+\.[0-9]+\]|^\[ *[0-9]+\.[0-9]+\]|a5100-boot:|SONY-INIT' | awk '!seen[$0]++'
