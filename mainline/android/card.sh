#!/bin/busybox sh
# Start Android from files on the memory card, out of the small system that the camera starts with: card.sh FOLDER [words for boot.sh, as on a kernel command line]
# FOLDER has host.erofs (Alpine with boot.sh), system.erofs, vendor.erofs and data.img (ext4). Only data.img is written.
[ -n "$OWN" ] || { export OWN=1; exec unshare -m sh "$0" "$@"; }
d=$1; shift
mkdir -p /host; mount -t erofs -o ro "$d/host.erofs" /host || exit 1
mount -t tmpfs tmpfs /host/tmp; mount --bind "$d" /host/card; mount -t ext4 -o noatime,nodiratime "$d/data.img" /host/data || exit 1
for f in boot.sh watch.sh; do [ -f "$d/$f" ] && mount --bind "$d/$f" /host/$f; done; [ -f "$d/android.prop" ] && mount --bind "$d/android.prop" /host/etc/android.prop
mount --bind /dev /host/dev; mount --bind /proc /host/proc
# Over the old root, not only a chroot: Android's init changes between mount namespaces, and that leads to the lowest root that nothing lies on.
cd /host && mount --move . / && exec chroot . /bin/busybox sh /boot.sh a.system=/card/system.erofs a.vendor=/card/vendor.erofs a.display=drm "$@"
