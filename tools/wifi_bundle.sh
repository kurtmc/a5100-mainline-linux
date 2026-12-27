#!/usr/bin/env bash
# Pack everything Wi-Fi needs on the camera into build/wifi.tgz: modules, Sony's firmware from the camera's own flash, iw and wpa_supplicant.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); b=$p/build/wifi; A=$p/vendor/alpine/wifi; M=$p/build/modules/lib/modules/7.4.0/kernel
F=$p/vendor/sony-fw/out/firmware.tar_unpacked/0700_part_image/dev/nflasha15_unpacked_unpacked/wlan/ath
rm -rf "$b"; mkdir -p "$b"/{mod,lib/firmware/ath6k/AR6003/hw2.1.1,usr/lib,sbin}
cp "$M"/net/wireless/cfg80211.ko "$M"/drivers/mmc/host/sdhci_f_sdh30.ko "$M"/drivers/net/wireless/ath/ath6kl/*.ko "$b/mod/"
cp "$F"/{athwlan.bin,bdata.bin,fw-4.bin} "$b/lib/firmware/ath6k/AR6003/hw2.1.1/"; cp /usr/lib/firmware/regulatory.db* "$b/lib/firmware/"
cp "$A/lib/ld-musl-armhf.so.1" "$b/lib/"; ln -s ld-musl-armhf.so.1 "$b/lib/libc.musl-armv7.so.1"
cp "$A"/sbin/{wpa_supplicant,wpa_cli} "$A/usr/sbin/iw" "$b/sbin/"
for l in crypto.so.3 ssl.so.3 dbus-1.so.3 nl-3.so.200 nl-genl-3.so.200 pcsclite.so.1 pcsclite_real.so.1; do cp -L "$A/usr/lib/lib$l" "$b/usr/lib/"; done
cat > "$b/wifi.sh" <<'S'
#!/bin/sh
# Load the Wi-Fi drivers on the camera. The chip appears when the SD controller module loads.
cd /mod || exit 1
for m in cfg80211 ath6kl_core ath6kl_sdio sdhci_f_sdh30; do grep -q "^$m " /proc/modules || insmod $m.ko $(eval echo \$opt_$m) || exit 1; done
for i in 1 2 3 4 5 6 7 8 9 10; do [ -d /sys/class/net/wlan0 ] && break; sleep 1; done
dmesg | grep -iE 'mmc|ath6kl|cfg80211|sdio' | tail -${1:-30}; [ -d /sys/class/net/wlan0 ] && echo "WLAN0 UP" || { echo "NO WLAN0"; exit 1; }
S
chmod +x "$b/wifi.sh"; tar -C "$b" -czf "$p/build/wifi.tgz" .; ls -l "$p/build/wifi.tgz" | awk '{print $5,$9}'
