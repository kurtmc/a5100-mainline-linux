#!/usr/bin/env bash
# Unpack signed Arch packages into vendor/hosttools/root, without installing anything. Usage: fetch_pkg.sh name...
set -euo pipefail
t=$(cd "$(dirname "$0")/.." && pwd)/vendor/hosttools; mkdir -p "$t/dl" "$t/root"
for name in "$@"; do
  for repo in extra core; do
    url=$(curl -sSI -m 20 "https://archlinux.org/packages/$repo/x86_64/$name/download/" | tr -d '\r' | awk 'tolower($1)=="location:"{print $2}')
    [ -n "$url" ] && break
  done
  [ -n "$url" ] || { echo "no package $name"; exit 1; }
  f=$t/dl/$(basename "$url")
  [ -s "$f" ] || curl -sSfL -m 90 -o "$f" "$url"; curl -sSfL -m 30 -o "$f.sig" "$url.sig"
  gpgv -q --keyring /etc/pacman.d/gnupg/pubring.gpg "$f.sig" "$f" 2>/dev/null || { echo "BAD SIGNATURE $name"; rm -f "$f"; exit 1; }
  bsdtar -xf "$f" -C "$t/root" --exclude '.*' && echo "verified $(basename "$f")"
done
