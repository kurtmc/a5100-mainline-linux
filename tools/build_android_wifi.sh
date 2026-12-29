#!/usr/bin/env bash
# Build Android's wpa_supplicant, which Waydroid's images lack, into build/android/vendor-files. Needs tools/fetch_android_interfaces.sh and the libraries of the system image in vendor/android/tree2.
# Android's own makefile names the files and flags: the few functions of Android's build system that it calls are replaced by ones that print.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); a=$p/vendor/android/src/aosp; w=$a/wpa_supplicant_8; m=$p/mainline/android/wifi; o=$p/build/android/wifi; out=$p/build/android/vendor-files
n=$(ls -d ~/Android/Sdk/ndk/28.* | sort -V | tail -1)/toolchains/llvm/prebuilt/linux-x86_64/bin; lib=$p/vendor/android/tree2/system/lib
mkdir -p "$o"/{obj,cc,h}
printf '%s\n' LOCAL_{SRC_FILES,CFLAGS,C_INCLUDES,SHARED_LIBRARIES,STATIC_LIBRARIES}:= > "$o/clear.mk"
printf '$(info %s)\n' 'MODULE $(LOCAL_MODULE)' 'SOURCES $(LOCAL_SRC_FILES)' 'FLAGS $(LOCAL_CFLAGS)' > "$o/print.mk"
cat > "$o/list.mk" <<'M'
my-dir = $(W)/wpa_supplicant
declare-copy-files-license-metadata =
CLEAR_VARS := $(O)/clear.mk
BUILD_EXECUTABLE := $(O)/print.mk
BUILD_STATIC_LIBRARY := $(O)/print.mk
BUILD_SHARED_LIBRARY := $(O)/print.mk
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
PLATFORM_VERSION := 13
all:
include $(W)/wpa_supplicant/Android.mk
M
make -s -f "$o/list.mk" W="$w" O="$o" all > "$o/list.txt"
field() { sed -n "/^MODULE $1\$/,/^FLAGS/p" "$o/list.txt" | sed -n "s/^$2 //p" | head -1; }
eval "flags=($(field wpa_supplicant FLAGS | sed 's/ -Werror / /'))"

# Android's interface for wpa_supplicant, version 1
i=$a/interfaces/wifi/supplicant/aidl
if [ ! -e "$o/interface" ]; then
	aidl=$(ls -d ~/Android/Sdk/build-tools/* | sort -V | tail -1)/aidl; api=$i/aidl_api/android.hardware.wifi.supplicant/1
	"$aidl" --lang=ndk --structured --stability=vintf --version 1 --hash "$(tail -n 1 "$api/.hash")" -I "$api" -o "$o/cc" -h "$o/h" $(find "$api" -name '*.aidl'); touch "$o/interface"
fi

f="--target=armv7a-linux-androideabi33 -mcpu=cortex-a5 -mfpu=vfpv4-d16 -mfloat-abi=softfp -mthumb -mllvm -post-RA-scheduler=0 -Os -ffunction-sections -fdata-sections -fPIC -fvisibility=hidden -w -DANDROID -D__ANDROID_VNDK__ -DBINDER_STABILITY_SUPPORT -D_GNU_SOURCE"
inc="-I$m -I$w/wpa_supplicant -I$w/src"; for x in common drivers eap_common eapol_supp eap_peer eap_server l2_packet radius rsn_supp tls utils wps; do inc+=" -I$w/src/$x"; done
inc+=" -I$a/core/libcutils/include -I$w/wpa_supplicant/aidl -I$o/h -I$a/libnl/include -I$a/boringssl/src/include -I$a/libbase/include -I$a/native/libs/binder/ndk/include_platform -I$a/native/libs/binder/ndk/include_cpp"
export n f inc a o p; declare -p flags > "$o/flags.sh"
compile() {
	. "$o/flags.sh"; local s=$1 t; t=$o/obj/$(echo "${1#"$p"/}" | tr / _).o; [ "$t" -nt "$s" ] && [ "$t" -nt "$o/flags.sh.old" ] && return
	case $s in
	*/libnl/*) "$n/clang" $f -D_BSD_SOURCE '-DSYSCONFDIR="/etc/libnl"' -include "$a/libnl/include/linux-private/linux/pkt_sched.h" -I"$a/libnl/include" -c -o "$t" "$s";;
	*.cpp) "$n/clang++" $f -std=c++17 "${flags[@]}" $inc -c -o "$t" "$s";;
	*) "$n/clang" $f "${flags[@]}" $inc -c -o "$t" "$s";;
	esac || { rm -f "$t"; echo "FAILED $s"; return 1; }
}
export -f compile; cmp -s "$o/flags.sh" "$o/flags.sh.old" || cp "$o/flags.sh" "$o/flags.sh.old"
sources=$({ for s in $(field wpa_supplicant SOURCES) $(field libwpa_aidl SOURCES); do echo "$w/wpa_supplicant/$s"; done
	ls "$m"/*.c "$a"/libbase/{file,logging,posix_strerror_r,stringprintf,strings,threads}.cpp "$a"/libnl/lib/*.c "$a"/libnl/lib/genl/{ctrl,family,genl,mngt}.c; find "$o/cc" -name '*.cpp'; } | sort -u)
echo "$sources" | xargs -P 14 -I{} bash -c 'e=$(compile "$1" 2>&1) || { echo "$e"; exit 1; }' _ {}
"$n/clang++" $f -Wl,-s,--gc-sections,--allow-shlib-undefined -static-libstdc++ -L"$lib" -o "$o/wpa_supplicant" $(for s in $sources; do echo "$o/obj/$(echo "${s#"$p"/}" | tr / _).o"; done) "$lib"/lib{binder_ndk,ssl,crypto,cutils}.so -llog
put() { mkdir -p "$(dirname "$2")"; cmp -s "$1" "$2" || cp "$1" "$2"; }
put "$o/wpa_supplicant" "$out/bin/hw/wpa_supplicant"; put "$w/wpa_supplicant/aidl/android.hardware.wifi.supplicant.xml" "$out/etc/vintf/manifest/android.hardware.wifi.supplicant.xml"
ls -l "$out/bin/hw/wpa_supplicant"; echo "WIFI OK"
