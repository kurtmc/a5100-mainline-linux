#!/usr/bin/env bash
# Try the switch to mainline at every moment of a picture with the pretend camera: check_sweep.sh [STEP_US] [NAME=VALUE ..] (names as in mainline/initramfs/frames_sim.h)
# The moments do not depend on each other, so they run side by side on half of the processors. Prints each bad moment and a total, and returns 1 if there was one.
cd "$(dirname "$0")/.." || exit 2
step=100; case $1 in [0-9]*) step=$1; shift;; esac
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
gcc -O2 -Wall -Wno-parentheses -o "$d/check" mainline/nloader/check_test.c || exit 2
one() { env "${@:3}" "$1/check" "$2" > "$1/$2.out" 2> "$1/$2.err" && ! grep -qi 'jammed\|nothing' "$1/$2.err" || echo "$2 us: $(head -c 160 "$1/$2.out" | tr -d '\0' | grep -a '^BAD') $(head -1 "$1/$2.err")"; rm -f "$1/$2.out" "$1/$2.err"; }
export -f one
seq 0 "$step" 40000 | xargs -P $(( ($(nproc) + 1) / 2 )) -I{} bash -c 'one "$@"' _ "$d" {} A=1 "$@" | sort -n > "$d/bad"
cat "$d/bad"; echo "${*:-nothing set}: $(seq 0 "$step" 40000 | wc -l) moments, $(wc -l < "$d/bad") failed"; [ ! -s "$d/bad" ]
