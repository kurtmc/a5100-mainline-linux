#!/usr/bin/env bash
# Does gputest leave the chip alone unless its word is written out in full? On the camera a chip that hangs costs a battery pull. words_test.sh [FILE]: another gputest.c. Runs on a PC: gputest is built for it and gets an empty /dev,
# so whoever wants to touch the chip says "no /dev/dri/renderD128" and nothing happens.
set -uo pipefail
p=$(cd "$(dirname "$0")/../.." && pwd); k=$p/vendor/mainline/linux-7.4; b=$p/build/gpu/words; bad=0; mkdir -p "$p/build/gpu"
clang -m32 -static -nostdlib -fuse-ld=lld -Os -w -fno-builtin -fno-stack-protector -isystem "$k/tools/include/nolibc" -isystem /usr/include/drm -include "$k/tools/include/nolibc/nolibc.h" -I "$p/mainline/initramfs" "${1:-$p/mainline/initramfs/gputest.c}" -o "$b" || exit 1
try() {	# touches|stays WORDS..
	local want=$1 out is=stays; shift
	out=$(unshare -rm sh -c 'mount -t tmpfs none /dev && exec "$@"' sh "$b" "$@" 2>&1); local code=$?
	case $out in *"no /dev/dri/renderD128"*) is=touches;; esac
	if [ $is = $want ] && { [ $is = touches ] || { [ $code = 2 ] && [[ $out == *"WORD is one of these"* ]] && [[ $out == *"NOT ON THE CAMERA"* ]]; }; }; then echo "GOOD gputest $*: $is"
	else echo "BAD  gputest $*: $is, exit $code: ${out:0:120}"; bad=$((bad + 1)); fi
}
try touches; for w in fill pictures busy sensor refuses hang; do try touches $w; done
for w in h ha han hangs Hang HANG "hang " " hang" r ref refuse refused f fills p pic picture Pictures b s -h --help help all x 1 ""; do try stays "$w"; done
try stays hang now; try stays pictures 5; try stays fill hang
echo "$bad bad"; exit $((bad > 0))
