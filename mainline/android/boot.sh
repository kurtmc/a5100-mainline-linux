#!/bin/busybox sh
# First program of the small Alpine system that LineageOS runs in. It puts Android's file systems together and starts Android's init as the first process of its own namespace, as Waydroid does it, but without LXC and Python.
# Kernel command line, or arguments: a.system=IMAGE a.vendor=IMAGE a.zram=MB a.log=1 (Android's log on the console) a.camera=test (a test picture in place of the camera) a.hold=1 (prepare everything, but do not start Android) a.start=long (nothing from the start before) a.zygote=two (see init.zygote_two.rc) a.lock=1 (a lock screen without a PIN too) a.google=off (without Google's apps)
PATH=/sbin:/bin:/usr/sbin:/usr/bin; export PATH; export WORDS="$*"
bb=/bin/busybox; [ -e /bin/ls ] || { $bb mount -o remount,rw /; $bb --install -s; }
[ -e /proc/self ] || mount -t proc proc /proc; mount -t sysfs sysfs /sys; [ -c /dev/null ] || mount -t devtmpfs dev /dev
arg() { echo " $(cat /proc/cmdline) $WORDS " | sed -n "s/.* a\.$1=\([^ ]*\) .*/\1/p"; }
say() { echo "BOOT $(cut -d' ' -f1 /proc/uptime) $*"; }
mkdir -p /dev/pts /dev/shm /dev/binderfs; mount -t devpts devpts /dev/pts; mount -t tmpfs shm /dev/shm; mount -t tmpfs run /run
hostname a5100; ip link set lo up
zram=$(arg zram); if [ -n "$zram" ]; then echo "${zram}M" > /sys/block/zram0/disksize && mkswap /dev/zram0 > /dev/null && swapon /dev/zram0; fi
mount -t binder binder /dev/binderfs || say "no binder"

# a root shell on a console that nobody else uses, if there is one
for c in /dev/hvc1 $([ -z "$WORDS" ] && echo /dev/hvc0); do [ -c $c ] && { (while :; do (stty raw -echo; cat | sh) < $c > $c 2>&1; sleep 1; done) & break; }; done

# Android's file systems
r=/run/android; mkdir -p $r /data
# Google Photos and what it needs (tools/android_google.py) lie over the system image, if google.erofs is on the card. a.google=off: without them
google=/card/google.erofs; [ -f $google ] && [ "$(arg google)" != off ] || google=
if [ -n "$google" ] && mkdir -p /run/system /run/google && mount -o ro "$(arg system)" /run/system && mount -o ro $google /run/google && mount -t overlay -o ro,lowerdir=/run/google:/run/system android $r; then say "with Google's apps"
else google=; mount -o ro "$(arg system)" $r; fi
mount -o ro "$(arg vendor)" $r/vendor || say "NO ANDROID"
loopdirect > /dev/null  # mainline/initramfs/loopdirect.c
mount -t tmpfs -o mode=755 dev $r/dev
for n in null zero full tty fuse; do [ -e /dev/$n ] && { touch $r/dev/$n; mount --bind /dev/$n $r/dev/$n; }; done
for n in binder hwbinder vndbinder; do chmod 666 /dev/binderfs/$n; touch $r/dev/$n; mount --bind /dev/binderfs/$n $r/dev/$n; done
for n in /dev/video*; do [ -e "$n" ] && { touch $r$n; mount --bind $n $r$n; }; done
# The camera program and Android's camera service meet in this folder (mainline/android/camera/shared.h).
mkdir -p /dev/a5100 $r/dev/a5100; rm -f /dev/a5100/up; mount --bind /dev/a5100 $r/dev/a5100
[ "$(arg camera)" = test ] && { /usr/share/camera/stand_in /usr/share/camera/test.jpg 6000 4000 & }
# Android's first random numbers come from this device. Its reader waits forever without one, and so does every program that asks it.
grep -q none /sys/class/misc/hw_random/rng_current && { touch $r/dev/hw_random; mount --bind /dev/urandom $r/dev/hw_random; }
mkdir $r/dev/pts $r/dev/dma_heap; mount -t devpts -o mode=644,ptmxmode=666 devpts $r/dev/pts; ln -s pts/ptmx $r/dev/ptmx
for n in /dev/dma_heap/*; do [ -e "$n" ] && { touch $r$n; mount --bind $n $r$n; }; done
for d in tmp var run mnt_extra; do mount -t tmpfs -o mode=755 $d $r/$d; done
# Android draws straight to the display driver (screen.c) and reads the touch panel and the buttons itself. 1004 is its group for input devices.
for n in dri input; do [ -d /dev/$n ] && { mkdir $r/dev/$n; mount --bind /dev/$n $r/dev/$n; }; done
# Sound (mainline/android/sound.c). If the card's driver is loaded later, its files appear in this folder, and their rights have to be set then. 1005 is Android's group for sound. The file "stays" keeps the kernel from
# removing the folder with the driver: Android would not see the new one.
mkdir -p /dev/snd $r/dev/snd; touch /dev/snd/stays; mount --bind /dev/snd $r/dev/snd; chown 0:1005 /dev/snd/* 2> /dev/null; chmod 660 /dev/snd/* 2> /dev/null
chmod 666 /dev/dri/card0; chown 0:1004 /dev/input/event*; chmod 660 /dev/input/event*
# Android remembers what is in each app and looks only whether a file is newer, but all files of the image have the same date. So it has to forget everything when the image is a new one. Each image has an ID of its own
# (bytes 1072 to 1087), and Android's updatable parts (/system/apex) are all inside of the system image.
uuid() { dd if="$1" bs=16 skip=67 count=1 2> /dev/null | od -An -tx1 | tr -d ' '; }
system=$(uuid "$(arg system)")${google:+$(uuid $google)}; id="$system $( { uuid "$(arg vendor)"; cat /etc/android.prop; } | md5sum | cut -c1-32)"; old=$(cat /data/image-id 2> /dev/null)
d=/data/a5100; mkdir -p $d
# Java code that Android made for an older system image goes too: it would win over the compiled code in the new one. Not if the old mark can't be read, then nobody knows that it is another image.
case "$old" in "" | "$system"*) ;; *) rm -rf /data/dalvik-cache/arm/*;; esac
[ "$id" = "$old" ] || { rm -rf /data/system/package_cache $d/image $d/trying $d/failed; echo "$id" > /data/image-id; }
# The short start: init.rc leaves out what it knows from a start before (/data/a5100/image, made by a5100-image.sh). Only if that is whole, belongs to these images, and the last short start got to the home screen:
# init.rc then takes "trying" away. If it is still there, this is a long start, which makes all of it again. Also counted, with an x: 1 for a start that ended in the middle (mostly somebody switched the camera off),
# 3 for one that got stuck (watch.sh writes xx into "trying"). From 6 on, with no good short start between them, it is always the long start with this image.
image=new
if [ -f $d/trying ]; then echo "x$(cat $d/trying)" >> $d/failed; rm -rf $d/image $d/trying; say "the last short start did not get to its end, so this is a long one"
elif [ -f $d/image/sum ] && [ "$(cat $d/image/id)" = "$id" ] && [ "$(cat $d/failed 2> /dev/null | tr -dc x | wc -c)" -lt 6 ]; then
	if (cd $d/image && md5sum -c -s sum); then image=known; : > $d/trying; fsync $d/trying; else rm -rf $d/image; say "what is kept from the last start is damaged, so this is a long one"; fi
fi
[ "$(arg start)" = long ] && { image=new; rm -f $d/trying; }
mount --rbind /data $r/data  # with the card's photo folder (card.sh)
# Android opens its end of MTP when it starts, so it has to be there. The camera's other USB functions are made before (mainline/initramfs/usb.sh), and without them there is no MTP.
mount -t configfs none /sys/kernel/config 2> /dev/null; usb=/sys/kernel/config/usb_gadget/a5100/functions
[ -d $usb ] && mkdir -p $usb/ffs.mtp $r/dev/usb-ffs/mtp && mount -t functionfs -o rmode=0770,fmode=0660,uid=1024,gid=1024 mtp $r/dev/usb-ffs/mtp
# Read only: Android would otherwise change settings of the real devices.
mount -t sysfs -o ro sysfs $r/sys
cat /etc/android.prop > /run/waydroid.prop; mount --bind /run/waydroid.prop $r/vendor/waydroid.prop
# The home screen is black. Android's own wallpaper is not seen, but takes 9 MB of the graphics chip's memory. This black one has 16x9 pixels.
mkdir -p /data/a5100; echo iVBORw0KGgoAAAANSUhEUgAAABAAAAAJAQMAAAAB5D5xAAAAA1BMVEUAAACnej3aAAAAC0lEQVR42mNgwAkAABsAAVmYPeoAAAAASUVORK5CYII= | base64 -d > /data/a5100/black.png
chmod 755 /data/a5100; chmod 644 /data/a5100/black.png

# With the driver of the graphics chip, its files go over those that draw with the processor (tools/android_gpu_files.py). a.gpu=off leaves them away, a.gpu=NAME takes NAME.erofs. Zygote loads the
# chip's libraries once for all apps. a.pictures=N: Android draws N pictures a second.
gpu=$(grep -l "^DRIVER=sugilite" /sys/class/drm/renderD*/device/uevent 2> /dev/null | cut -d/ -f5)
files=$(arg gpu); files=/card/${files:-gpu}.erofs
if [ -n "$gpu" ] && [ -f "$files" ]; then
	mkdir -p /run/gpu; mount -o ro "$files" /run/gpu && loopdirect > /dev/null
	(cd /run/gpu && find . -type f) | while read -r n; do mount --bind "/run/gpu/$n" "$r/$n" || say "no place for $n"; done
	sed 's/^ro.hardware.egl=.*/ro.hardware.egl=mesa/; s/^ro.opengles.version=.*/ro.opengles.version=131072/; s/^\(ro.zygote.disable_gl_preload\)=.*/\1=false/' /etc/android.prop > /run/waydroid.prop  # the same file, because it is mounted already
	echo "ro.a5100.pictures=$(arg pictures)" >> /run/waydroid.prop
	chmod 666 /dev/dri/$gpu; say "drawing with the graphics chip"
elif [ -n "$gpu" ]; then
	chmod 600 /dev/dri/$gpu  # gralloc.c would take the chip's memory
fi
[ -n "$(arg zone)" ] && echo "persist.sys.timezone=$(arg zone)" >> /run/waydroid.prop  # until somebody chooses another one in Android
[ -n "$(arg sound)" ] && echo "ro.a5100.sound=$(arg sound)" >> /run/waydroid.prop  # a.sound=N: so many blocks of 20 ms are ready for the speaker, see sound.c

# Android waits for its lock screen at the start and whenever the camera comes on, even if nothing is locked. Without a PIN (no such file, or 4 bytes of ones at its start) it gets the settings that know no lock screen
# (framework-open.txt). A new PIN locks the camera from the next start on. a.lock=1: always with a lock screen.
lock=$(arg lock); for p in /data/system_de/0/spblob/*.pwd; do [ -f "$p" ] && [ "$(head -c 4 "$p" | od -An -tx1 | tr -d ' ')" != ffffffff ] && lock=1; done
open=$r/system/etc/framework-res-open.apk; [ "$lock" != 1 ] && [ -f $open ] && mount --bind $open $r/system/framework/framework-res.apk

[ "$(arg zygote)" = two ] && echo "ro.a5100.zygote=zygote_two" >> /run/waydroid.prop  # an experiment, see init.zygote_two.rc
echo "ro.a5100.image=$image" >> /run/waydroid.prop  # for init.rc

[ -n "$(arg hold)" ] && { say "holding"; exec sleep 100000; }
say "starting Android"
mkfifo /run/never
(container=lxc unshare --mount --uts --ipc --pid --fork sh -c "mount --make-rprivate /; mount -t proc proc $r/proc; cd $r; pivot_root . mnt_extra; umount -l /mnt_extra; exec /init" > /run/init.log 2>&1; echo $? > /run/ended; echo > /run/never) &  # how it ended is for watch.sh, which waits at that pipe
[ -f /watch.sh ] && exec $bb sh /watch.sh
exec sh
