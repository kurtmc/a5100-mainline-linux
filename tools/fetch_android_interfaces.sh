#!/usr/bin/env bash
# Get the parts of Android's sources that our own programs for Android are built with (tools/build_android_files.sh), and wpa_supplicant (tools/build_android_wifi.sh), into vendor/android/src/aosp, about 100 MB.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); o=$p/vendor/android/src/aosp; tag=android-13.0.0_r78; mkdir -p "$o"
get() { # FOLDER PROJECT PATHS...
	local d=$o/$1 r=https://android.googlesource.com/platform/$2; shift 2
	[ -d "$d" ] || git clone -q --depth 1 --filter=blob:none --sparse -b "$tag" "$r" "$d"
	git -C "$d" sparse-checkout set "$@"
}
get interfaces hardware/interfaces camera/{common,device,metadata,provider}/aidl common/{,fmq/}aidl graphics/common/aidl wifi/supplicant/aidl
get native frameworks/native libs/{arect,binder/ndk,nativebase}
get media system/media audio/include camera private/camera/include
get core system/core libcutils/include libsystem/include libutils/include
get libhardware hardware/libhardware include
get wpa_supplicant_8 external/wpa_supplicant_8 src wpa_supplicant
get libnl external/libnl include lib
get boringssl external/boringssl src/include
get libbase system/libbase include
