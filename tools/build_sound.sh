#!/usr/bin/env bash
# Build the sound modules for a kernel that is built already, without touching it: build_sound.sh camera (for build/k-camera) or virt (for build/k-virt, with pretend hardware, for tools/sound_test.sh). Result: build/sound/camera/*.ko and the order to load them in.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); s=$p/vendor/mainline/linux-7.4; what=$1; o=$p/build/sound/$what; k=$p/build/k-$what; [ -d "$k" ] || k=$p/build/main/k-$what
export PATH=$p/vendor/hosttools/rustbin:$p/vendor/hosttools/root/usr/bin:$PATH KBUILD_BUILD_USER=a5100 KBUILD_BUILD_HOST=build
mk() { make -s -C "$s" LLVM=1 ARCH=arm O="$o/kernel" KCFLAGS="-mllvm -post-RA-scheduler=0" "$@"; }
# What modules need of a kernel, 5 MB of 500: the settings, plus ALSA, whose core is a module, too. Nothing in the kernel itself looks at these settings.
rm -rf "$o"; mkdir -p "$o/kernel/arch/arm" "$o/modules/core"
cp -r "$k"/{.config,Makefile,Module.symvers,include,scripts} "$o/kernel/"; cp -r "$k/arch/arm/include" "$o/kernel/arch/arm/"
sed -i '/CONFIG_SOUND is/d' "$o/kernel/.config"; printf 'CONFIG_%s\n' SOUND=m SND=m SND_DRIVERS=y SND_DUMMY=m SND_CTL_FAST_LOOKUP=n >> "$o/kernel/.config"
mk olddefconfig; mk syncconfig; grep -qx CONFIG_SND_PCM=m "$o/kernel/.config"
other=$(diff "$k/.config" "$o/kernel/.config" | grep '^[<>] CONFIG' | grep -v 'CONFIG_SND\|CONFIG_SOUND' || true); [ -z "$other" ] || { echo "the modules would not fit the kernel, these settings changed:"; echo "$other"; exit 1; }
cp "$s"/sound/core/*.[ch] "$s/sound/core/Makefile" "$o/modules/core/"; cp "$s/sound/sound_core.c" "$o/modules/"; cp "$s/sound/drivers/dummy.c" "$o/modules/"
cp "$p"/mainline/drivers/sound-cxd90014.c "$p"/mainline/initramfs/{sound.h,sound_lists.h,sound_sim.h} "$o/modules/"
cat > "$o/modules/Kbuild" <<'K'
obj-m := core/ soundcore.o snd-dummy.o sound-cxd90014.o
soundcore-y := sound_core.o
snd-dummy-y := dummy.o
K
[ "$what" = camera ] || echo 'CFLAGS_sound-cxd90014.o := -DSOUND_PRETEND' >> "$o/modules/Kbuild"
mk M="$o/modules" -j6 modules
for m in soundcore core/snd core/snd-timer core/snd-pcm snd-dummy sound-cxd90014; do llvm-strip --strip-debug -o "$o/$(basename "$m").ko" "$o/modules/$m.ko"; done
rm -rf "$o/kernel" "$o/modules"
echo soundcore snd snd-timer snd-pcm sound-cxd90014 > "$o/order"; ls -l "$o"/*.ko; echo "SOUND OK"
