#!/usr/bin/env bash
# Make the files that go into a folder of the memory card, and try them in the emulator the way the camera starts them.
# CARD=FOLDER takes another folder than build/android/card, SYSTEM=NAME makes system.erofs from build/android/img/NAME.img (default: system). CPU=cortex-a15 gives the machine a processor with NEON, to tell whether something fails or is only slow.
# android_card.sh build             build/android/card: host.erofs, system.erofs, vendor.erofs, data.img (empty), card.sh
# android_card.sh try NAME MB [words]  a machine with the camera's start system (android_shell.py NAME-start sh ...) and this folder on a disk; it starts Android, and then android_shell.py NAME works
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); o=$p/build/android; c=${CARD:-$o/card}; h=$p/vendor/android/host; mkdir -p "$c"
case $1 in
build)
	cp "$p"/mainline/android/{boot,watch}.sh "$h/"; cp "$p/mainline/android/android.prop" "$h/etc/"; chmod 755 "$h"/*.sh; mkdir -p "$h"/{data,proc,sys,dev,run,tmp,card}
	while read -r l; do [ -e "$h/$l" ] || [ -L "$h/$l" ] || ln -s /bin/busybox "$h/$l"; done < "$h/etc/busybox-paths.d/busybox"  # Alpine makes these at its first start
	"$p/tools/build_android_files.sh"; cp -r "$o"/host-files/. "$h/"
	mkfs.erofs --quiet --all-root -zlz4hc,12 -C 16384 -Eztailpacking -T0 --exclude-regex="usr/lib/(libLLVM|libgallium|libweston).*" "$c/host.erofs" "$h"  # only for OpenGL and Weston, which nothing uses here
	for i in system vendor; do
		l=$p/mainline/android/$i-remove.txt; s=$o/img/$([ $i = system ] && echo "${SYSTEM:-system}" || echo $i).img
		[ "$c/$i.erofs" -nt "$s" ] && [ "$c/$i.erofs" -nt "$l" ] && [ -z "$(find "$o/$i-files" -newer "$c/$i.erofs")" ] || "$p/.venv/bin/python" "$p/tools/android_erofs.py" "$s" "$c/$i.erofs" "$o/$i-files" "$l"
	done
	cp "$p"/mainline/android/{card,watch}.sh "$c/"; [ -f "$c/data.img" ] || mke2fs -q -t ext4 -E packed_meta_blocks=1,lazy_itable_init=0 -L data "$c/data.img" "${DATA:-1G}"
	ls -ls "$c";;
try)
	n=$2 mb=$3; shift 3; t=$p/vendor/hosttools/root; rm -f "$o/$n".{log,img}
	truncate -s 6G "$o/$n.img"; mke2fs -q -t ext4 -d "$c" "$o/$n.img"
	(sleep 20; "$p/tools/android_shell.py" "$n-start" sh "mkdir -p /mnt; mount -t ext4 /dev/vda /mnt; (sh /mnt/card.sh /mnt $* > /dev/ttyAMA0 2>&1 &)") &
	LD_LIBRARY_PATH=$t/usr/lib exec "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -M virt,highmem=off -cpu "${CPU:-cortex-a15,neon=off,vfp-d32=off}" -smp 4 -m "$mb" -accel tcg,thread=multi -global virtio-mmio.force-legacy=false -device virtio-rng-device \
		-display none -serial "file:$o/$n.log" -monitor "unix:$o/$n.mon,server,nowait" -no-reboot -kernel "$p/build/k-virt/arch/arm/boot/zImage" -initrd "$p/build/initramfs.cpio" -drive "if=none,id=d,file=$o/$n.img,format=raw" -device virtio-blk-device,drive=d \
		-device virtio-serial-device -chardev "socket,id=con,path=$o/$n-start.sh,server=on,wait=off" -device virtconsole,chardev=con -chardev "socket,id=sh,path=$o/$n.sh,server=on,wait=off" -device virtconsole,chardev=sh -device virtio-gpu-device,xres=640,yres=360 -device virtio-multitouch-device -device virtio-keyboard-device -qmp "unix:$o/$n.qmp,server,nowait" \
		-netdev user,id=n -device virtio-net-device,netdev=n -append "console=ttyAMA0 console=hvc0 $*";;
esac
