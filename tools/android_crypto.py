#!/usr/bin/env python3
"""Let programs start without BoringSSL's checksum of its own code: android_crypto.py IN OUT.

libcrypto.so computes SHA-256 over its 700 KB of code and constants each time a program loads it, before main() runs, and stops the program if the result is not the one that Google's build has written into the file. The rules
for American government software (FIPS 140) ask for that. Whoever changes the library can change the checksum too, and neon_translate.py does, so it protects from nothing here. It costs 28 ms of processor at each start of
toybox, which is every grep, cut and pidof. The tests of the ciphers themselves stay."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

START, CHECK = "BORINGSSL_bcm_power_on_self_test", "BORINGSSL_integrity_test"


def patched(data, report=print):
    elf = nt.Elf(data)
    names = android_hooks.names(elf)
    if START not in names or CHECK not in names or not names[START] & 1:
        return None
    code, at, places = nt.Code(elf), names[START] & ~1, []
    code.follow({(at, 1)})
    for pc, (targets, _) in code.jumps.items():
        if at <= pc < at + 16 and targets == [names[CHECK] & ~1]:
            places.append(pc)
    if len(places) != 1:
        raise ValueError(f"{len(places)} calls of {CHECK} at the start")
    out = bytearray(data)
    struct.pack_into("<HH", out, elf.offset(places[0]), 0x2001, 0xbf00)  # movs r0, #1: it was right
    report("starts without the checksum of its code")
    return bytes(out)


if __name__ == "__main__":
    with open(sys.argv[1], "rb") as f:
        new = patched(f.read())
    if new is None:
        sys.exit("no BoringSSL with a checksum")
    with open(sys.argv[2], "wb") as f:
        f.write(new)
