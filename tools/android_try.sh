#!/usr/bin/env bash
# Pack the Alpine image again and start Android from it with fresh data: android_try.sh NAME and the other arguments of android_emulator.sh. Returns at once.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); mkdir -p "$p/build/android"; rm -f "$p/build/android/$1.img" "$p/build/android/$1.log"
"$p/tools/android_host_image.sh" "$p/build/android/$1.img" 4G > /dev/null
nohup "$p/tools/android_emulator.sh" "$@" > "$p/build/android/$1.out" 2>&1 &
