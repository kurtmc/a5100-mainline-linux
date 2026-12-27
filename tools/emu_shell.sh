#!/usr/bin/env bash
# Start the full chain in the emulator with its USB serial port on a pty, wait for the prompt, then run: emu_shell.sh SECONDS COMMAND... ({} is the port)
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); log=$p/build/emu.log; t=$1; shift
"$p/tools/emulate.sh" "$t" "$p/build/sony-test.cpio" -chardev pty,id=usbserial > "$log" 2>&1 & q=$!
trap 'kill $q 2>/dev/null || true' EXIT
for i in $(seq "$t"); do port=$(grep -aoP 'redirected to \K/dev/pts/\d+' "$log" || true); grep -aq 'USB-HOST: open port: ok' "$log" && break; kill -0 $q || break; sleep 1; done
echo "prompt after ${i}s on $port"; sleep 2
for c in "$@"; do echo "--- $c"; eval "${c//\{\}/$port}" || echo "status $?"; done
