#!/bin/bash
# What does Mesa's part of Android's drawing cost the processor? Plays a file of tools/gpu/record_gl.c with the driver on the pretended chip.
# play_gl.sh cost FILE FIRST LAST      instructions of the PC's Mesa for each picture (callgrind), by library and function. The chip itself is not calculated
# play_gl.sh pictures FILE OUT         every finished picture into the folder OUT, calculated by the pretended chip
# BLOBS=FILE: with a cache for programs like Android's, which starts with what is in FILE and is written there at the end
# M=FOLDER takes another build of Mesa than build/mesa/x86. SHIM=FILE: with the pretended chip of another build, which an old one needs for windows (then SUG_SHIM_VERSION=0)
set -e; p=$(cd "$(dirname "$0")/../.." && pwd); m=${M:-$p/build/mesa/x86}/src; o=$p/build/gpu
[ -f $o/play_gl ] && [ $o/play_gl -nt $p/tools/gpu/play_gl.c ] || { mkdir -p $o/gl; python3 $p/tools/gpu/gl_calls.py ${INCLUDE:-/usr/include} $o/gl; gcc -O1 -g -Wall -Wno-unused -I$o/gl -I$p/tools/gpu -I/usr/include/libdrm -o $o/play_gl $p/tools/gpu/play_gl.c -L$m/egl -L$m/mesa/glapi/shared-glapi -lEGL -lGLESv2; }
echo "{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\"$m/egl/libEGL_mesa.so.0\"}}" > $o/play_vendor.json
export LD_LIBRARY_PATH=$m/egl:$m/gallium/targets/dri:$m/mesa/glapi/shared-glapi __EGL_VENDOR_LIBRARY_FILENAMES=$o/play_vendor.json EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=${NOCACHE:-$([ -z "$BLOBS" ] && echo 1 || echo 0)} MESA_SHADER_CACHE_DIR=$o/cache MESA_LOADER_DRIVER_OVERRIDE=sugilite
chip="LD_PRELOAD=${SHIM:-$m/gallium/drivers/sugilite/libsugilite_drm_shim.so}"
case $1 in
cost) rm -f $o/play.callgrind; env $chip SUG_SHIM=idle valgrind --tool=callgrind --collect-atstart=no --instr-atstart=no --callgrind-out-file=$o/play.callgrind $o/play_gl "$2" "$3" "$4" 2>&1 | grep -vE "^==.*(Callgrind|Copyright|Using|Command|For inter)"
	n=$(($4 - $3 + 1)); python3 $p/tools/gpu/play_cost.py $o/play.callgrind $n;;
pictures) mkdir -p "$3"; env $chip $o/play_gl "$2" -1 -1 "$3";;
*) sed -n 2,7p "$0";;
esac
