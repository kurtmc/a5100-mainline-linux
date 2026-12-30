#!/usr/bin/env bash
# Make the files that go into a folder of the memory card, and try them in the emulator the way the camera starts them.
# CARD=FOLDER takes another folder than build/android/card, SYSTEM=NAME makes system.erofs from build/android/img/NAME.img (default: system). CPU=cortex-a15 gives the machine a processor with NEON, to tell whether something fails or is only slow. GPU=1 gives it the graphics chip (tools/fake_gpu_host.c, which prints into NAME-chip.log).
# The machine's card is build/android/NAME.img, exFAT as in the camera (tools/exfat_image.py). It is made new for each start. DISK=FILE takes this card and keeps what is on it.
# QEMU="WORDS" gives more words to QEMU, see tools/instructions.c.
# SOUND=1 gives it a sound card (tools/fake_sound.sh). tools/sound_test.py listens to it.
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
	n=$2 mb=$3; shift 3; t=$p/vendor/hosttools/root; rm -f "$o/$n.log"; disk=${DISK:-$o/$n.img}
	m="virt,highmem=off"; initrd=$p/build/initramfs.cpio; more=()
	if [ -n "${GPU:-}" ]; then
		g=$o/$n-gpu; "$p/tools/fake_gpu_machine.sh" "$g" "$mb"; cat "$initrd" "$g/gpu.cpio" > "$g/initrd"; initrd=$g/initrd; m+=",memory-backend=ram"; truncate -s "${mb}M" "$g/ram"
		more=(-object "memory-backend-file,id=ram,size=${mb}M,mem-path=$g/ram,share=on" -dtb "$g/machine.dtb")
		(exec 9<&-; "$p/build/gpu/fake_gpu_host" "$g/ram" 0x40000000 "$(cat "$g/REGISTERS")" > "$o/$n-chip.log" 2>&1 & h=$!; while kill -0 $$ 2> /dev/null; do sleep 1; done; kill $h; rm -f "$g/ram") &
	fi
	if [ -n "${SOUND:-}" ]; then "$p/tools/fake_sound.sh" "$o/$n-sound.cpio"; cat "$initrd" "$o/$n-sound.cpio" > "$o/$n-initrd"; initrd=$o/$n-initrd; fi
	[ -n "${DISK:-}" ] || { rm -f "$disk"; python3 -I "$p/tools/exfat_image.py" "$disk" new 6G; python3 -I "$p/tools/exfat_image.py" "$disk" put "$c" A5100/ANDROID; }
	(for i in $(seq 30); do sleep 1; "$p/tools/android_shell.py" "$n-start" sh true 2 > /dev/null 2>&1 && break; done; "$p/tools/android_shell.py" "$n-start" sh "[ ! -d /gpu ] || sh /gpu/start.sh; [ ! -d /sound ] || sh /sound/start.sh; mkdir -p /mnt; mount -t exfat -o noatime,uid=1023,gid=1023,fmask=0117,dmask=0002 /dev/vda /mnt; (sh /mnt/A5100/ANDROID/card.sh /mnt/A5100/ANDROID $* > /dev/ttyAMA0 2>&1 &)") &
	LD_LIBRARY_PATH=$t/usr/lib exec "$t/usr/bin/qemu-system-arm" -L "$t/usr/share/qemu" -M "$m" "${more[@]}" -cpu "${CPU:-cortex-a15,neon=off,vfp-d32=off}" -smp 4 -m "$mb" -accel tcg,thread=multi -global virtio-mmio.force-legacy=false -device virtio-rng-device \
		-display none -serial "file:$o/$n.log" -monitor "unix:$o/$n.mon,server,nowait" -no-reboot -kernel "$p/build/k-virt/arch/arm/boot/zImage" -initrd "$initrd" -drive "if=none,id=d,file=$disk,format=raw" -device virtio-blk-device,drive=d \
		-device virtio-serial-device -chardev "socket,id=con,path=$o/$n-start.sh,server=on,wait=off" -device virtconsole,chardev=con -chardev "socket,id=sh,path=$o/$n.sh,server=on,wait=off" -device virtconsole,chardev=sh -device virtio-gpu-device,xres=640,yres=360 -device virtio-multitouch-device -device virtio-keyboard-device -qmp "unix:$o/$n.qmp,server,nowait" \
		-netdev user,id=n -device virtio-net-device,netdev=n ${QEMU:-} -append "console=ttyAMA0 console=hvc0 $*";;
esac
