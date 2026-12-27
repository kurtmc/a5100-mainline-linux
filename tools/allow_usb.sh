#!/usr/bin/env bash
# Let the logged-in user talk to the camera in update mode, and to its new kernel's serial port. Lasts until the next reboot.
# Run with sudo. To undo it sooner: sudo rm /run/udev/rules.d/70-sony-a5100.rules
set -euo pipefail
mkdir -p /run/udev/rules.d
cat > /run/udev/rules.d/70-sony-a5100.rules <<'RULES'
# Any mode of this Sony camera (update 03e2, MTP 08e7, mass storage 07cd, service 02a9/0336, charger 0994, ...).
SUBSYSTEM=="usb", ATTR{idVendor}=="054c", TAG+="uaccess"
SUBSYSTEM=="tty", ATTRS{idVendor}=="0525", ATTRS{idProduct}=="a4a7", TAG+="uaccess"
RULES
udevadm control --reload
udevadm trigger --settle --subsystem-match=usb --attr-match=idVendor=054c
echo "Camera access allowed until the next reboot."
