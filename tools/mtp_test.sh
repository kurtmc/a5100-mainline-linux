#!/usr/bin/env bash
# Android's MTP server and a computer in one emulated machine: mtp_test.sh NAME
# NAME is a running machine of android_card.sh with a kernel that has mainline/virt.config's USB parts. Its start needs, before card.sh: insmod dummy_hcd.ko; insmod android_usb.ko; usb.sh start
# Its card has the photo DCIM/101MSDCF/DSC01234.JPG and in A5100/ANDROID/usb the programs usb.sh and mtp_look (tools/mtp_look.c is the computer).
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); u=/mnt/A5100/ANDROID/usb
"$p/tools/android_shell.py" "$1" in "svc usb setFunctions mtp 2>&1; sleep 5; echo state: \$(getprop sys.usb.state); ls /dev/usb-ffs/mtp" 60
"$p/tools/android_shell.py" "$1-start" sh "sh $u/usb.sh mtp 2>&1; ls /sys/kernel/config/usb_gadget/a5100/configs/c.1; cat /sys/kernel/config/usb_gadget/a5100/UDC" 60
for i in $(seq 30); do "$p/tools/android_shell.py" "$1" in "logcat -d -s MtpService" 60 | grep -q "Adding MTP storage" && break; sleep 3; done
out=$("$p/tools/android_shell.py" "$1-start" sh "cp $u/mtp_look /tmp/; chmod 755 /tmp/mtp_look; /tmp/mtp_look DSC01234.JPG /tmp/got.jpg 2>&1; md5sum /tmp/got.jpg /mnt/DCIM/101MSDCF/DSC01234.JPG | cut -c1-32; ls /dev/ttyGS*" 110); echo "$out"
sums=$(grep -E '^[0-9a-f]{32}$' <<< "$out"); [ "$(wc -l <<< "$sums")" = 2 ] && [ "$(sort -u <<< "$sums" | wc -l)" = 1 ] && echo "good the photo came over MTP"
