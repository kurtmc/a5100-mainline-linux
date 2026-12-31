#!/bin/busybox sh
# Are the memory card and Android's data disk on it whole? Reads only. Run it in the small system before card.sh, the card not mounted: check.sh DISK FOLDER, for example check.sh /dev/mmcblk0p1 a5100
# The folder of this file needs e2fsck of Alpine with its libraries (tools/fetch_alpine.py): Android's is too old for data.img. fsck.exfat comes out of Android's own system.erofs.
# Not seen by either: other contents inside a file.
here=$(cd "$(dirname "$0")" && pwd); disk=$1 folder=$2; card=/tmp/check-card; system=/tmp/check-system; mkdir -p $card $system
grep -q "^$disk " /proc/mounts && { echo "$disk is mounted, unmount it first"; exit 2; }
mount -t exfat -o ro "$disk" $card || exit 2
mount -t erofs -o ro,loop "$card/$folder/system.erofs" $system || { umount $card; exit 2; }
mkdir -p "$here/android"; cp $system/system/bin/bootstrap/linker $system/system/bin/fsck.exfat $system/system/lib/libc++.so $system/system/lib/bootstrap/*.so "$here/android/"
umount $system $card
echo "== the card"; LD_LIBRARY_PATH=$here/android "$here/android/linker" "$here/android/fsck.exfat" -n "$disk" 2>&1 | grep -vE "tzdata|linker"
mount -t exfat -o ro "$disk" $card || exit 2
echo "== data.img"; LD_LIBRARY_PATH=$here "$here/ld-musl-armhf.so.1" "$here/e2fsck" -fn "$card/$folder/data.img" 2>&1 | tail -n 40; umount $card
echo "If data.img says 'skipping journal recovery', it was not stopped cleanly and small differences are normal: mount and unmount it once, then only a clean result counts"
