#!/usr/bin/env bash
# Runs the uploader on the Android 2.3 emulator (emulator-5580) against fake_google.py.
set -uo pipefail
root=$(cd "$(dirname "$0")/.." && pwd); work=$(mktemp -d); server_log=$work/server.log
adb() { "${ANDROID_HOME:-$HOME/Android/Sdk}/platform-tools/adb" -s emulator-5580 "$@"; }
pkg=local.a5100.photosync; fails=0
python3 "$root/tools/fake_google.py" > "$server_log" 2>&1 & server=$!
trap 'kill $server 2>/dev/null; rm -rf "$work"' EXIT
check() { if eval "$2"; then echo "PASS  $1"; else echo "FAIL  $1"; fails=$((fails + 1)); fi; }
photo() { head -c "$2" /dev/urandom > "$work/$1"; adb push "$work/$1" "/sdcard/DCIM/100MSDCF/$1" >/dev/null 2>&1; }
created() { grep -c "^CREATED $1 " "$server_log"; }
wait_for() { for _ in $(seq "$2"); do grep -q "$1" "$server_log" && return 0; sleep 1; done; return 1; }
boot_done() { for _ in $(seq 180); do [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && adb shell ls /sdcard/ 2>/dev/null | grep -q . && return 0; sleep 1; done; return 1; }

boot_done || { echo "emulator did not boot"; exit 1; }
echo "android $(adb shell getprop ro.build.version.release | tr -d '\r')"
adb uninstall $pkg >/dev/null 2>&1
adb shell rm -r /sdcard/DCIM >/dev/null 2>&1; adb shell mkdir /sdcard/DCIM; adb shell mkdir /sdcard/DCIM/100MSDCF
photo OLD00001.JPG 300000
adb install "$root/build/photosync-fake.apk" 2>&1 | tail -1
adb shell am broadcast -a com.android.server.DAConnectionManagerService.BootCompleted -c ANDROID.INTENT.CATEGORY.DEFAULT >/dev/null
sleep 8
photo DSC00001.JPG 6000000; photo DSC00001.ARW 100000; photo DSC00002.ARW 900000; photo BAD00003.JPG 50000; photo ERR00004.JPG 70000
check "new photo uploads with no button press"  'wait_for "^CREATED DSC00001.JPG" 90'
check "uploaded bytes match the original"       'grep -q "^CREATED DSC00001.JPG $(sha256sum "$work/DSC00001.JPG" | cut -d" " -f1)" "$server_log"'
check "RAW without a JPEG uploads"              'wait_for "^CREATED DSC00002.ARW" 90'
check "photo retries after a server error"      'wait_for "^CREATED ERR00004.JPG" 90'
check "RAW with a JPEG twin is skipped"         '[ "$(created DSC00001.ARW)" = 0 ]'
check "photo from before install is skipped"    '[ "$(created OLD00001.JPG)" = 0 ]'
check "rejected photo is retried, not recorded" '[ "$(grep -c "^REJECTED BAD00003.JPG" "$server_log")" -ge 2 ]'
adb reboot; sleep 8; boot_done || echo "emulator did not come back"
photo DSC00005.JPG 400000
check "uploads again after a restart, app never opened" 'wait_for "^CREATED DSC00005.JPG" 120'
check "nothing was uploaded twice" '[ -z "$(grep "^CREATED" "$server_log" | cut -d" " -f2 | sort | uniq -d)" ]'
echo "--- server"; cut -c1-60 "$server_log"; echo "--- app log"; adb logcat -d -s PhotoSync:* AndroidRuntime:E 2>/dev/null | tail -30
echo "failures: $fails"; exit $((fails > 0))
