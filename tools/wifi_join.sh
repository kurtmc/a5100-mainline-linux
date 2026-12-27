#!/bin/sh
# Runs on the camera: join the network in /tmp/wpa.conf, get an address and test the way out. Prints no names, keys or addresses.
hide() { sed -E "s/'[^']*'/NAME/g; s/(ssid|SSID)[= ].*/ssid NAME/; s/([0-9a-f]{2}:){5}[0-9a-f]{2}/MAC/g; s/[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+/IP/g"; }
killall wpa_supplicant 2>/dev/null; ip link set wlan0 up
wpa_supplicant -i wlan0 -D nl80211 -c /tmp/wpa.conf > /tmp/wpa.log 2>&1 &
i=0; while [ $i -lt 20 ]; do grep -q CTRL-EVENT-CONNECTED /tmp/wpa.log && break; sleep 1; i=$((i+1)); done
echo "joined: $(grep -c CTRL-EVENT-CONNECTED /tmp/wpa.log), after about $i s"; hide < /tmp/wpa.log | tail -6
udhcpc -i wlan0 -n -q -t 5 -s /tmp/dhcp.sh 2>&1 | hide | tail -2
[ -s /tmp/gw ] || { echo "NO ADDRESS"; exit 1; }
echo "router:"; ping -c 5 -W 2 $(cat /tmp/gw) | tail -2 | hide
echo "internet:"; ping -c 5 -W 2 1.1.1.1 | tail -2 | hide
echo "web page:"; wget -q -T 8 -O /tmp/page http://example.com/ && grep -o "<title>.*</title>" /tmp/page
iw dev wlan0 link | grep -E "signal|bitrate|freq"; echo "kernel warnings: $(dmesg | grep -ciE 'warn|oops|bug:')"
