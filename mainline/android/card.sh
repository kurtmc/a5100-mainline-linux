#!/bin/busybox sh
# Start Android from files on the memory card, out of the small system that the camera starts with: card.sh FOLDER [words for boot.sh, as on a kernel command line]
# FOLDER has host.erofs (Alpine with boot.sh), system.erofs, vendor.erofs and data.img (ext4). Only data.img is written. wifi.erofs, if it is there, has the Wi-Fi driver and its load.sh (tools/android_wifi_files.sh).
[ -n "$OWN" ] || { export OWN=1; exec unshare -m sh "$0" "$@"; }
d=$1; shift
[ -f "$d/wifi.erofs" ] && mkdir -p /wifi && mount -t erofs -o ro "$d/wifi.erofs" /wifi && sh /wifi/load.sh
# sound.erofs has the driver of the speaker and the microphones (tools/android_sound_files.sh). The number is how loud Volume Settings 7 is, 0 to 15: the other settings are each 4 dB less.
[ -f "$d/sound.erofs" ] && mkdir -p /sound && mount -t erofs -o ro "$d/sound.erofs" /sound && sh /sound/load.sh 3
mkdir -p /host; mount -t erofs -o ro "$d/host.erofs" /host || exit 1
mount -t tmpfs tmpfs /host/tmp; mount --bind "$d" /host/card; mount -t ext4 -o noatime,nodiratime "$d/data.img" /host/data || exit 1
# DCIM of the card is where every camera and computer looks for photos. Android gets it as /data/a5100/card, and a5100-card.rc shows it as DCIM/Card. The card has to be mounted for Android's group 1023 (media_rw), exFAT cannot give a file another owner later.
set -- $(df -P "$d" | tail -n 1) "$@"; dev=$1 top=$6; shift 6
rmdir /host/data/a5100/card 2> /dev/null
if mkdir -p "$top/DCIM" && [ "$(stat -c %u "$top/DCIM")" = 1023 ]; then mkdir -p /host/data/a5100/card; mount --bind "$top/DCIM" /host/data/a5100/card; else echo "NOTE: photos stay in data.img, the card is not mounted with uid=1023"; fi
# After a power cut the card keeps a mark that it was not switched off properly, and all still works. Only a computer should check and repair it, when its owner wants that.
dmesg | grep -q "exFAT-fs (${dev##*/}): Volume was not properly unmounted" && echo "NOTE: the card was not switched off properly at some time. Let a computer check it"
for f in boot.sh watch.sh; do [ -f "$d/$f" ] && mount --bind "$d/$f" /host/$f; done; [ -f "$d/android.prop" ] && mount --bind "$d/android.prop" /host/etc/android.prop
mount --bind /dev /host/dev; mount --bind /proc /host/proc
# Over the old root, not only a chroot: Android's init changes between mount namespaces, and that leads to the lowest root that nothing lies on.
cd /host && mount --move . / && exec chroot . /bin/busybox sh /boot.sh a.system=/card/system.erofs a.vendor=/card/vendor.erofs "$@"
