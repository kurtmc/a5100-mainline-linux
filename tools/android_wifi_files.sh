#!/usr/bin/env bash
# Pack the Wi-Fi driver for Android into wifi.erofs: android_wifi_files.sh camera|virt [OUT]. mainline/android/card.sh runs its load.sh before it starts Android.
# camera: ath6kl, and Sony's firmware for the chip from the camera's own update (tools/wifi_bundle.sh unpacks it). virt: two pretend chips. One is for Android, the other is an access point "a5100 test" with the password "take a photo", which leads to the emulator's network.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); d=$p/build/android/wifi-$1; out=${2:-$p/build/android/$([ "$1" = camera ] && echo card/wifi.erofs || echo wifi-virt.erofs)}; rm -rf "$d"; mkdir -p "$d"
case $1 in
camera)
	cp "$p"/build/modules-android/lib/modules/*/kernel/drivers/net/wireless/ath/ath6kl/*.ko "$d/"; cp -r "$p/build/wifi/lib/firmware" "$d/"
	cat > "$d/load.sh" <<'S'
mkdir -p /lib; cp -r /wifi/firmware /lib/  # the kernel looks there, and only outside of this mount namespace
insmod /wifi/ath6kl_core.ko; insmod /wifi/ath6kl_sdio.ko
S
	;;
virt)
	k=$p/build/k-virt; a=$p/build/wifi-ap; [ -e "$a/usr/sbin/hostapd" ] || python3 "$p/tools/fetch_alpine.py" "$a" hostapd libcrypto3 libssl3 libnl3 iw musl
	cp "$k"/{crypto/ccm,lib/crypto/libarc4,net/mac80211/mac80211}.ko "$k/drivers/net/wireless/virtual/mac80211_hwsim.ko" "$a"/usr/sbin/{hostapd,iw} "$a"/lib/ld-musl-armhf.so.1 "$d/"; for l in nl-3.so.200 nl-genl-3.so.200 ssl.so.3 crypto.so.3; do cp -L "$a/usr/lib/lib$l" "$d/"; done; cp "$a/lib/ld-musl-armhf.so.1" "$d/libc.musl-armv7.so.1"
	printf '%s\n' interface=wlan1 bridge=br0 driver=nl80211 "ssid=a5100 test" hw_mode=g channel=6 ieee80211n=1 wmm_enabled=1 wpa=2 wpa_key_mgmt=WPA-PSK rsn_pairwise=CCMP "wpa_passphrase=take a photo" > "$d/hostapd.conf"
	cat > "$d/load.sh" <<'S'
# The access point is in a network of its own, together with the emulator's network card, so that Android has only Wi-Fi.
run() { p=$1; shift; LD_LIBRARY_PATH=/wifi /wifi/ld-musl-armhf.so.1 /wifi/$p "$@"; }
for m in libarc4 ccm mac80211; do insmod /wifi/$m.ko; done; insmod /wifi/mac80211_hwsim.ko radios=2
unshare -n sh -c 'echo $$ > /tmp/ap; exec sleep 1000000' &
sleep 1; ap=$(cat /tmp/ap); run iw phy phy1 set netns $ap; ip link set eth0 netns $ap
in_ap() { nsenter -t $ap -n "$@"; }
in_ap ip link add br0 type bridge; in_ap ip link set eth0 master br0; in_ap ip link set eth0 up; in_ap ip link set br0 up
(run_ap() { LD_LIBRARY_PATH=/wifi nsenter -t $ap -n /wifi/ld-musl-armhf.so.1 /wifi/hostapd /wifi/hostapd.conf; }; run_ap > /tmp/hostapd.log 2>&1 &)
sleep 3; echo "ACCESS POINT: $(grep -c AP-ENABLED /tmp/hostapd.log)"
S
	;;
esac
PATH=$p/vendor/hosttools/root/usr/bin:$PATH mkfs.erofs --quiet --all-root -zlz4hc,12 "$out" "$d"; ls -l "$out"
