"""Did this memory keep its contents over a restart? Fill it with mainline/initramfs/ramtest.c (ramtest fill START SIZE SEED), restart, copy it out, then: memory_keeps.py FILE START SEED"""
import struct
import sys

data = open(sys.argv[1], "rb").read()
start, seed = (int(a, 0) for a in sys.argv[2:4])
good = [w == ((start + 4 * i) ^ seed) * 2654435761 & 0xffffffff for i, (w,) in enumerate(struct.iter_unpack("<I", data[:len(data) & ~3]))]
print(f"{sum(good)} of {len(good)} words are as they were written")
for at in range(0, len(good), 16384):
    part = good[at:at + 16384]
    if not all(part):
        print(f"{start + 4 * at:08x}: {len(part) - sum(part)} of {len(part)} words changed, the first at {start + 4 * (at + part.index(False)):08x}")
