#!/usr/bin/env bash
# Pack the driver of the speaker and the microphones for Android into sound.erofs: android_sound_files.sh camera|virt [OUT]. mainline/android/card.sh runs its load.sh before it starts Android, and says there how loud the loudest is.
# The modules come from tools/build_sound.sh, beep from tools/build_helpers.sh. virt: with pretend hardware, for an emulated machine (android_card.sh try, without SOUND=1). FROM=FOLDER takes the modules from there.
set -euo pipefail
p=$(cd "$(dirname "$0")/.." && pwd); from=${FROM:-$p/build/sound/$1}; out=${2:-$p/build/android/$([ "$1" = camera ] && echo card/sound.erofs || echo sound-virt.erofs)}; d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
cp "$from"/{soundcore,snd,snd-timer,snd-pcm,sound-cxd90014}.ko "$d/"; cp "$p/build/beep" "$d/"
cat > "$d/load.sh" <<'S'
# Some may be loaded already. Whatever fails, Android starts, then without sound.
for m in soundcore snd snd-timer snd-pcm sound-cxd90014; do [ -d /sys/module/$(echo $m | tr - _) ] || insmod /sound/$m.ko; done
[ -c /dev/snd/controlC0 ] && /sound/beep volume "$1"
chown 0:1005 /dev/snd/* 2> /dev/null; chmod 660 /dev/snd/* 2> /dev/null  # boot.sh does that, too, but this may run later
S
PATH=$p/vendor/hosttools/root/usr/bin:$PATH mkfs.erofs --quiet --all-root -zlz4hc,12 "$out" "$d"; ls -l "$out"
