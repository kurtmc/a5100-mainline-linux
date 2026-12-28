#!/usr/bin/env bash
# Put the Alpine system and mainline/android into an ext4 image: android_host_image.sh OUT SIZE. The files belong to root in it.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); r=$p/vendor/android/host
cp "$p"/mainline/android/{boot,watch}.sh "$r/"; cp "$p/mainline/android/android.prop" "$r/etc/"; chmod 755 "$r"/*.sh; mkdir -p "$r"/{data,proc,sys,dev,run,tmp}
rm -f "$1"; unshare -r mke2fs -q -t ext4 -O ^metadata_csum,^orphan_file -L host -d "$r" "$1" "$2"; ls -ls "$1"
