#!/bin/busybox sh
# First program of the small Alpine system that LineageOS runs in. It starts a Wayland display server, puts Android's file systems together and starts Android's init as the first process of its own namespace, as Waydroid does it, but without LXC and Python.
# Kernel command line, or arguments: a.system=IMAGE a.vendor=IMAGE a.display=drm|headless a.zram=MB a.log=1 (Android's log on the console) a.camera=test (a test picture in place of the camera) a.hold=1 (prepare everything, but do not start Android)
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

# the display server
export XDG_RUNTIME_DIR=/run/xdg; mkdir -p -m 700 $XDG_RUNTIME_DIR
/sbin/udevd --daemon 2>/dev/null; udevadm trigger --action=add; udevadm settle -t 5
seatd -g root > /run/seatd.log 2>&1 &
export LIBSEAT_BACKEND=seatd; i=0; while [ ! -S /run/seatd.sock ] && [ $i -lt 50 ]; do sleep .1; i=$((i+1)); done
weston --backend="$(arg display)" --renderer=pixman --shell=kiosk --socket=wayland-0 --idle-time=0 --continue-without-input --log=/run/weston.log &
i=0; while [ ! -S $XDG_RUNTIME_DIR/wayland-0 ] && [ $i -lt 100 ]; do sleep .1; i=$((i+1)); done
[ -S $XDG_RUNTIME_DIR/wayland-0 ] && say "display server ready" || { say "NO DISPLAY SERVER"; cat /run/weston.log; }

# Android's file systems
r=/run/android; mkdir -p $r /data
mount -o ro "$(arg system)" $r && mount -o ro "$(arg vendor)" $r/vendor || say "NO ANDROID"
mount -t tmpfs -o mode=755 dev $r/dev
for n in null zero full tty fuse; do [ -e /dev/$n ] && { touch $r/dev/$n; mount --bind /dev/$n $r/dev/$n; }; done
for n in binder hwbinder vndbinder; do chmod 666 /dev/binderfs/$n; touch $r/dev/$n; mount --bind /dev/binderfs/$n $r/dev/$n; done
for n in /dev/video*; do [ -e "$n" ] && { touch $r$n; mount --bind $n $r$n; }; done
# The camera program and Android's camera service meet in this folder (mainline/android/camera/shared.h).
mkdir -p /dev/a5100 $r/dev/a5100; mount --bind /dev/a5100 $r/dev/a5100
[ "$(arg camera)" = test ] && { /usr/share/camera/stand_in /usr/share/camera/test.jpg 6000 4000 & }
# Android's first random numbers come from this device. Its reader waits forever without one, and so does every program that asks it.
grep -q none /sys/class/misc/hw_random/rng_current && { touch $r/dev/hw_random; mount --bind /dev/urandom $r/dev/hw_random; }
mkdir $r/dev/pts $r/dev/dma_heap; mount -t devpts -o mode=644,ptmxmode=666 devpts $r/dev/pts; ln -s pts/ptmx $r/dev/ptmx
for n in /dev/dma_heap/*; do [ -e "$n" ] && { touch $r$n; mount --bind $n $r$n; }; done
for d in tmp var run mnt_extra; do mount -t tmpfs -o mode=755 $d $r/$d; done
mkdir -p $r/run/xdg; touch $r/run/xdg/wayland-0; mount --bind $XDG_RUNTIME_DIR/wayland-0 $r/run/xdg/wayland-0; chmod 777 $XDG_RUNTIME_DIR/wayland-0 $r/run/xdg
mount --bind /data $r/data; 
# Read only, as in Waydroid: Android would otherwise make nodes for the real input devices, and init would then hang on the pipes that Waydroid's display module puts beside them.
mount -t sysfs -o ro sysfs $r/sys
cat /etc/android.prop > /run/waydroid.prop; mount --bind /run/waydroid.prop $r/vendor/waydroid.prop

[ -n "$(arg hold)" ] && { say "holding"; exec sleep 100000; }
say "starting Android"
container=lxc unshare --mount --uts --ipc --pid --fork sh -c "mount --make-rprivate /; mount -t proc proc $r/proc; cd $r; pivot_root . mnt_extra; umount -l /mnt_extra; exec /init" > /run/init.log 2>&1 &
[ -f /watch.sh ] && exec $bb sh /watch.sh
exec sh
