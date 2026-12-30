#!/bin/bash
# Do shared pictures survive between two programs and the processor? Runs tools/gpu/share_test.c on the pretended chip, with a new and an old kernel driver, and with the driver's switches. M=FOLDER: another build of Mesa than build/mesa/x86
p=$(cd "$(dirname "$0")/../.." && pwd); m=${M:-$p/build/mesa/x86}/src; o=$p/build/gpu; bad=0
gcc -O1 -Wall -I/usr/include/libdrm -o $o/share_test $p/tools/gpu/share_test.c -L$m/egl -L$m/mesa/glapi/shared-glapi -lEGL -lGLESv2 || exit 1
echo "{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\"$m/egl/libEGL_mesa.so.0\"}}" > $o/share_vendor.json
for with in "" SUG_SHIM_VERSION=0 SUG_DEBUG=lines SUG_DEBUG=apart; do
	echo "${with:-usual}: $(env LD_LIBRARY_PATH=$m/egl:$m/gallium/targets/dri:$m/mesa/glapi/shared-glapi __EGL_VENDOR_LIBRARY_FILENAMES=$o/share_vendor.json EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=1 MESA_LOADER_DRIVER_OVERRIDE=sugilite SUG_SHIM=strict LD_PRELOAD=$m/gallium/drivers/sugilite/libsugilite_drm_shim.so $with $o/share_test 2>&1)" | tee $o/share.log
	grep -q " 0 bad" $o/share.log || bad=1
done
exit $bad
