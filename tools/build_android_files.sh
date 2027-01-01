#!/usr/bin/env bash
# Build our own programs for Android into build/android/vendor-files and build/android/system-files, in the folders they have in the images. A file that did not change keeps its date. Needs tools/fetch_android_interfaces.sh, and libbinder_ndk.so of the system image in vendor/android/tree2.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); m=$p/mainline/android; a=$p/vendor/android/src/aosp; o=$p/build/android; n=$(ls -d ~/Android/Sdk/ndk/28.* | sort -V | tail -1)/toolchains/llvm/prebuilt/linux-x86_64/bin
f="--target=armv7a-linux-androideabi33 -mcpu=cortex-a5 -mfpu=vfpv4-d16 -mfloat-abi=softfp -mllvm -post-RA-scheduler=0 -O2 -Wall -Wno-unused-parameter -fPIC -fvisibility=hidden -I$n/../sysroot/usr/include/drm -I$a/libhardware/include -I$a/core/libcutils/include -I$a/core/libutils/include -I$a/core/libsystem/include -I$a/native/libs/nativebase/include -I$a/native/libs/arect/include -I$a/media/audio/include"
put() { mkdir -p "$(dirname "$2")"; cmp -s "$1" "$2" || cp "$1" "$2"; }
mkdir -p "$o"/{new,vendor-files/lib/hw,system-files,host-files/usr/share/camera}
for x in gralloc.default:gralloc audio.primary.a5100:sound "hwcomposer.waydroid:screen compose"; do  # in the place of Waydroid's
	"$n/clang" $f -shared -Wl,-s,-soname,${x%:*}.so -o "$o/new/${x%:*}.so" $(for s in ${x#*:}; do echo "$m/$s.c"; done) -llog $([[ $x != *compose* ]] || echo -lEGL -lGLESv2); put "$o/new/${x%:*}.so" "$o/vendor-files/lib/hw/${x%:*}.so"
done

# The camera service. Its interface code is made from Android's definitions. The NDK's libbinder_ndk.so lacks what services need, the one from the image has it.
i=$a/interfaces; g=$o/aidl; parts="camera/provider camera/device camera/common camera/metadata graphics/common common common/fmq"
if [ ! -e "$g/done" ]; then
	rm -rf "$g"; mkdir -p "$g"/{cc,h,obj}; aidl=$(ls -d ~/Android/Sdk/build-tools/* | sort -V | tail -1)/aidl; dirs=; for x in $parts; do dirs+=" -I $i/$x/aidl"; done
	for x in $parts; do
		v=$(ls "$i/$x"/aidl/aidl_api/* | grep -E '^[0-9]+$' | sort -n | tail -1)
		"$aidl" --lang=ndk --structured --stability=vintf --version "$v" --hash "$(tail -n 1 "$i/$x"/aidl/aidl_api/*/"$v"/.hash)" $dirs -o "$g/cc" -h "$g/h" $(find "$i/$x/aidl/android" -name '*.aidl')
	done
	touch "$g/done"
fi
b="-I$m/camera -I$g/h -I$a/native/libs/binder/ndk/include_platform -I$a/native/libs/binder/ndk/include_cpp -I$a/media/camera/include -I$a/media/private/camera/include -Wno-deprecated-declarations -Wno-shift-op-parentheses -DBINDER_STABILITY_SUPPORT -D__ANDROID_VNDK__ -include $m/camera/build.h"
export n f b g
compile() { local s=$1 t=$g/obj/$(basename "$1").o c=clang++ x=-std=c++17; [[ $s == *.c ]] && c=clang x=; [ "$t" -nt "$s" ] && [ "$t" -nt "$g/done" ] && [ "$s" != "$main" ] || "$n/$c" $f $x $b -c -o "$t" "$s"; }
export -f compile; export main=$m/camera/service.cc
sources="$main $a/media/camera/src/camera_metadata.c $(find "$g/cc" -name '*.cpp' ! -path '*automotive*')"
printf '%s\n' $sources | xargs -P 14 -I{} bash -c 'compile {}'
lib=$p/vendor/android/tree2/system/lib
"$n/clang++" $f -Wl,-s,--gc-sections,--allow-shlib-undefined -static-libstdc++ -o "$o/new/a5100-camera" $(for s in $sources; do echo "$g/obj/$(basename "$s").o"; done) "$lib/libbinder_ndk.so" -llog; put "$o/new/a5100-camera" "$o/vendor-files/bin/hw/a5100-camera"

mkdir -p "$o/host-files/sbin"; put "$p/build/loopdirect" "$o/host-files/sbin/loopdirect"  # from tools/build_helpers.sh

# Waydroid's display module also offered two services that move Android's windows into a desktop. SurfaceFlinger waits for them as long as the list of services promises them.
python3 -I - "$p/vendor/android/tree/vendor/etc/vintf/manifest.xml" "$o/new/manifest.xml" <<'P'
import re, sys
t = open(sys.argv[1]).read()
t, n = re.subn(r"    <hal format=\"hidl\">\n        <name>vendor\.waydroid\.(display|window)</name>.*?</hal>\n", "", t, flags=re.S)
open(sys.argv[2], "w").write(t)
sys.exit(n == 0)
P
put "$o/new/manifest.xml" "$o/vendor-files/etc/vintf/manifest.xml"

# Volume Settings has 7 steps. With Android's curve for a speaker the first ones cannot be heard: here each step is 4 dB.
python3 -I - "$p/vendor/android/tree/vendor/etc/default_volume_tables.xml" "$o/new/default_volume_tables.xml" <<'P'
import re, sys
t, n = re.subn(r'(name="DEFAULT_DEVICE_CATEGORY_SPEAKER_VOLUME_CURVE">).*?(</reference>)', r"\1<point>1,-2800</point><point>100,0</point>\2", open(sys.argv[1]).read(), flags=re.S)
open(sys.argv[2], "w").write(t)
sys.exit(n != 1)
P
put "$o/new/default_volume_tables.xml" "$o/vendor-files/etc/default_volume_tables.xml"

# The camera app. As a part of the system it may have its permission from the start.
[ "$o/new/A5100Camera.apk" -nt "$(find "$m/app" -type f -printf '%T@ %p\n' | sort -n | tail -n 1 | cut -d' ' -f2-)" ] || "$p/tools/build_camera_app.sh" "$o/new/A5100Camera.apk"
put "$o/new/A5100Camera.apk" "$o/system-files/system/app/A5100Camera/A5100Camera.apk"

# The library that shows web pages, Google's sign-in among them, without NEON in its checksums
x=system/product/app/webview/webview.apk; [ "$o/new/webview.apk" -nt "$p/tools/android_webview.py" ] || "$p/.venv/bin/python" "$p/tools/android_webview.py" "$p/vendor/android/tree2/$x" "$o/new/webview.apk"; put "$o/new/webview.apk" "$o/system-files/$x"

# Files that are not built: mainline/android/vendor-files has the folders of the vendor image. The stand-in for the camera hardware goes into the system around Android.
for x in $(cd "$m/vendor-files" && find . -type f); do put "$m/vendor-files/$x" "$o/vendor-files/$x"; done
for x in $(cd "$m/system-files" && find . -type f); do put "$m/system-files/$x" "$o/system-files/$x"; done
# Settings that Android has fixed at build time. boot.sh takes the second file when no PIN is set.
for x in "framework/framework-res:framework" "etc/framework-res-open:framework framework-open"; do
	"$p/tools/android_framework.py" "$p/vendor/android/tree2/system/framework/framework-res.apk" "$o/new/framework-res.apk" $(for l in ${x#*:}; do echo "$m/$l.txt"; done) > "$o/new/framework.log"; put "$o/new/framework-res.apk" "$o/system-files/system/${x%:*}.apk"
done
# Some functions of Android's own Java code, replaced by those in mainline/android/java. The next step compiles them
x=system/framework/framework.jar; [ "$o/new/framework.jar" -nt "$(ls -t $(find "$m/java" -type f) "$p"/tools/android_java.py "$p/tools/AndroidJava.java" | head -n 1)" ] || "$p/tools/android_java.py" "$p/vendor/android/tree2/$x" "$o/new/framework.jar"; put "$o/new/framework.jar" "$o/system-files/$x"
# The Java code of Android and of our app, compiled for this processor. What did not change since the last time is not compiled again. Hard links: these files are large.
"$p/tools/android_dex.py"
cp -rlf "$o/compiled/." "$o/system-files/"
# The camera compiles apps by itself as well, those that are installed later. Its compiler must not make NEON instructions either: each of them would be imitated, every time
x=system/apex/com.android.art/lib/libart-compiler.so; debugfs -R "dump /$x $o/new/compiler.was" "$o/img/system.img" 2> /dev/null
python3 -c "import sys; sys.path.insert(0, '$p/tools'); import android_dex as d; open('$o/new/compiler', 'wb').write(d.without_neon(open('$o/new/compiler.was', 'rb').read()))"; put "$o/new/compiler" "$o/system-files/$x"
(cd "$o/system-files" && find . -path "*/arm/*" -type f) | while read -r x; do [ -e "$o/compiled/$x" ] || rm "$o/system-files/$x"; done
"$n/clang" $f -static -Wl,-s -o "$o/new/stand_in" "$m/camera/stand_in.c"; put "$o/new/stand_in" "$o/host-files/usr/share/camera/stand_in"
[ "$o/host-files/usr/share/camera/test.jpg" -nt "$p/tools/test_photo.c" ] || { gcc -O2 -o "$o/new/test_photo" "$p/tools/test_photo.c"; ffmpeg -loglevel error -f lavfi -i testsrc2=size=6000x4000 -frames:v 1 -pix_fmt uyvy422 -f rawvideo - | "$o/new/test_photo" "$o/host-files/usr/share/camera/test.jpg"; }
[ "$o/host-files/usr/share/camera/test.dng" -nt "$p/tools/dng_test.c" -a "$o/host-files/usr/share/camera/test.dng" -nt "$p/mainline/initramfs/dng.h" ] || { gcc -O2 -w -o "$o/new/dng_test" "$p/tools/dng_test.c"; "$o/new/dng_test" "$o/host-files/usr/share/camera/test.dng" > /dev/null; }
