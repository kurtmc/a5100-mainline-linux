#!/usr/bin/env bash
# Build everything the camera needs: command prompt ramdisk, kernel, and the module that starts it from Sony's running system.
set -euo pipefail
cd "$(dirname "$0")/.."
tools/build_init.sh shell; tools/build_kernel.sh; tools/build_loader.sh > /dev/null; tools/build_nloader.sh > /dev/null; tools/build_reload.sh > /dev/null; tools/build_helpers.sh
ls -l build/nloader/payload.bin build/nloader/a5100_nload.ko; echo "ALL BUILT"
