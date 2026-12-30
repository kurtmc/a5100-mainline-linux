#!/bin/bash
# Puts the SUGILITE driver into Mesa's sources: apply.sh MESA. Made for 26.3.3. Can be run again after a change here.
set -e
here=$(cd "$(dirname "$0")" && pwd); mesa=$(cd "$1" && pwd)
to=$mesa/src/gallium/drivers/sugilite; winsys=$mesa/src/gallium/winsys/sugilite/drm
mkdir -p "$to/shim" "$winsys"
new() { cmp -s "$1" "$2" || cp "$1" "$2"; }     # keeps the dates of what did not change
for f in "$here"/sugilite/*; do new "$f" "$to/$(basename "$f")"; done
for f in "$here"/winsys/*; do new "$f" "$winsys/$(basename "$f")"; done
for f in "$here"/shim/sugilite_shim.c "$here"/chip/chip.[ch]; do new "$f" "$to/shim/$(basename "$f")"; done
new "$here/../drivers/sugilite/sugilite_drm.h" "$to/sugilite_drm.h"
grep -q with_gallium_sugilite "$mesa/meson.build" || patch -d "$mesa" -p1 < "$here/mesa.patch"
grep -q droid_copy_video "$mesa/src/egl/drivers/dri2/platform_android.c" || patch -d "$mesa" -p1 < "$here/video.patch"
grep -q es2_functions "$mesa/src/compiler/glsl/builtin_functions.cpp" || patch -d "$mesa" -p1 < "$here/start.patch"
grep -q move_array "$mesa/src/mesa/main/varray.c" || patch -d "$mesa" -p1 < "$here/draws.patch"
grep -q "Only now: a shader that the cache knows" "$mesa/src/compiler/glsl/glsl_parser_extras.cpp" || patch -d "$mesa" -p1 < "$here/known.patch"
grep -q "deflateInit(&strm, Z_BEST_SPEED)" "$mesa/src/util/compress.c" || patch -d "$mesa" -p1 < "$here/pack.patch"
grep -q disk_cache_set_ready "$mesa/src/util/disk_cache.h" || patch -d "$mesa" -p1 < "$here/ready.patch"
