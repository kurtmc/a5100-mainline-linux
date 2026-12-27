#!/usr/bin/env bash
# Fetch the camera's button log every few seconds; stops when nothing new came for QUIET seconds after the first press, or after LIMIT seconds. front_watch.sh LIMIT QUIET
cd "$(dirname "$0")/.." || exit 1
end=$((SECONDS + ${1:-560})); quiet=${2:-45}; n=0; last=0
while [ $SECONDS -lt $end ]; do
	timeout 20 python3 -I tools/camsh.py run 'sed -n "/press/,\$p" /tmp/front.log | grep " changed " | grep -v "changed 00000000"' > build/front-presses.txt
	m=$(grep -c changed build/front-presses.txt); [ "$m" != "$n" ] && { n=$m; last=$SECONDS; }
	[ "$n" -gt 0 ] && [ $((SECONDS - last)) -gt "$quiet" ] && break
	sleep 5
done
echo "$n changes"; cat build/front-presses.txt
