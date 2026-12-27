#!/usr/bin/env bash
# Download what the build needs into vendor/, each file checked against a fixed checksum. Installs nothing on this computer.
# setup.sh           kernel source, camera USB tools, busybox: enough to build and start mainline
# setup.sh trace     also Sony's 3.10 update and published kernel source, for the tools that study Sony's software (av*.py, ddis.py, ...)
# setup.sh emulator  also the QEMU source, patched and built with a model of this chip
set -euo pipefail
cd "$(dirname "$0")/.."; mkdir -p vendor build
missing=; for t in clang ld.lld llvm-nm make flex bison bc curl git; do command -v $t > /dev/null || [ -x "vendor/hosttools/root/usr/bin/$t" ] || missing="$missing $t"; done
[ -z "$missing" ] || { echo "install these first:$missing (on Arch, tools/fetch_pkg.sh NAME unpacks one into vendor/ without installing it)"; exit 1; }
get() { # URL FILE SHA256
	mkdir -p "$(dirname "$2")"
	if ! echo "$3  $2" | sha256sum -c --status 2>/dev/null; then
		echo "downloading $(basename "$2")"; curl -fL --progress-bar -o "$2.part" "$1"
		echo "$3  $2.part" | sha256sum -c --status || { echo "WRONG CHECKSUM: $1"; rm -f "$2.part"; exit 1; }
		mv "$2.part" "$2"
	fi
}
repo() { # URL DIR COMMIT
	[ -d "$2/.git" ] || git clone -q "$1" "$2"
	git -C "$2" checkout -q "$3"
}

get https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.4.tar.xz vendor/mainline/linux-7.4.tar.xz 59e4a4492710120c2bbbb4308a230137d40e5c3addfda656ef443153f02c5db6
[ -d vendor/mainline/linux-7.4 ] || tar xf vendor/mainline/linux-7.4.tar.xz -C vendor/mainline
get https://dl-cdn.alpinelinux.org/alpine/v3.25/main/armv7/busybox-static-1.38.0-r13.apk vendor/alpine/dl/busybox-static.apk d09d5d62ce3294dfe8273e8ed29c7dfdc46d38c5f493ee902bed2412e286370d
[ -f vendor/alpine/bb/bin/busybox.static ] || { mkdir -p vendor/alpine/bb; tar xzf vendor/alpine/dl/busybox-static.apk -C vendor/alpine/bb 2>/dev/null; }
repo https://github.com/ma1co/Sony-PMCA-RE.git vendor/Sony-PMCA-RE a82f5baaa8e9c3d9f28f94699e860fb2e48cc8e0
if [ ! -x .venv/bin/python ]; then
	if command -v uv > /dev/null; then uv venv -q --python 3.12 .venv; pip() { uv pip install -q --python .venv/bin/python "$@"; }
	else python3.12 -m venv .venv; pip() { .venv/bin/python -m pip install -q "$@"; }; fi
	pip asn1crypto==1.5.1 axmlparserpy==0.0.4 certifi pycparser==2.17 pycryptodomex==3.24.2 pyusb==1.3.1 pyyaml==6.0.5 tlslite-ng==0.8.2 capstone==5.0.9 unicorn==2.1.4
fi

case "${1:-}" in
trace)
	repo https://github.com/ma1co/fwtool.py.git vendor/fwtool.py cdba742b73eed5981480c326aeb30033aabf0223
	get "https://support.d-imaging.sony.co.jp/download/IMT/Update_ILCE5100V310.exe?fm=jp" vendor/sony-fw/dl/Update_ILCE5100V310.exe a1a3a42a3bc68874c3a0af56dad241ad02f7cdb35941e5ab9bd4ce2426c2e113
	[ -d vendor/sony-fw/out ] || .venv/bin/python tools/unpack_firmware.py vendor/sony-fw/dl/Update_ILCE5100V310.exe vendor/sony-fw/out
	get https://prodgpl.blob.core.windows.net/download/DI/ILCE-5100/linux-kernel.tar.gz vendor/sony-oss/dl/linux-kernel.tar.gz 9588e62576493f6ec63c54569591813853c21411872663780730fea606bcafa8
	[ -d vendor/sony-oss/kernel ] || { mkdir -p vendor/sony-oss/kernel; tar xzf vendor/sony-oss/dl/linux-kernel.tar.gz -C vendor/sony-oss/kernel; } ;;
emulator)
	get https://download.qemu.org/qemu-11.2.0.tar.xz vendor/qemu/qemu.tar.xz baae6eac4a6dbeffaff194e23f0fe7f72514480071bb2d0f0e9b70c3b4aaded5
	[ -d vendor/qemu/src ] || { mkdir -p vendor/qemu/src; tar xf vendor/qemu/qemu.tar.xz -C vendor/qemu/src --strip-components=1; }
	mkdir -p vendor/qemu/build; [ -f vendor/qemu/build/build.ninja ] || (cd vendor/qemu/build && ../src/configure --target-list=arm-softmmu --without-default-features --enable-system --enable-tcg --enable-fdt=internal > configure.log)
	tools/build_emulator.sh ;;
esac
echo "SETUP OK"
