#!/usr/bin/env python3
"""Does mainline/android/art.cc find the same static fields as ART's own function? art_test.py LIBART.so [RUNS] [SEED]. Unicorn runs both with classes that are made up here."""
import os, random, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM
from unicorn.arm_const import *

NAME = "_ZN3art6mirror5Class15FindStaticFieldENS_6ObjPtrINS0_8DexCacheEEEj"
CLASS, FIELDS, DEX, STACK, END = 0x60001000, 0x60010000, 0x60000100, 0x7e080000, 0x7f000000


def main():
    before, runs, seed = open(sys.argv[1], "rb").read(), int((sys.argv[2:] or ["400"])[0]), int((sys.argv[3:] or ["1"])[0])
    data = android_hooks.hooked(before, f"{nt.PROJECT}/mainline/android/art.cc")
    elf = nt.Elf(data)
    own = android_hooks.names(elf)[NAME]
    ours = elf.ph[max(k for k, h in enumerate(elf.ph) if h[0] == 1)][2] + 32 * elf.phnum | 1  # the only function there is, behind the program headers
    assert any(data[elf.offset(pc):elf.offset(pc) + 4] == nt.thumb_branch(pc, ours & ~1, link=True) for pc in range(elf.loads[1][2] & ~1, elf.loads[1][2] + elf.loads[1][4] - 4, 2)), "nobody calls it"
    uc, done = Uc(UC_ARCH_ARM, UC_MODE_ARM), 0
    for l in elf.loads:
        first, end = max(done, l[2] & ~0xfff), l[2] + l[5] + 0xfff & ~0xfff
        if end > first:
            uc.mem_map(first, end - first)
            done = end
        uc.mem_write(l[2], data[elf.offset(l[2]):elf.offset(l[2]) + l[4]])
    for at, size in ((0x60000000, 0x100000), (STACK - 0x10000, 0x11000), (END, 0x1000)):
        uc.mem_map(at, size)
    count = [0]
    uc.hook_add(UC_HOOK_CODE, lambda *_: count.__setitem__(0, count[0] + 1))

    def call(f, *numbers):
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2), numbers):
            uc.reg_write(r, v)
        uc.reg_write(UC_ARM_REG_SP, STACK)
        uc.reg_write(UC_ARM_REG_LR, END | 1)
        count[0] = 0
        try:
            uc.emu_start(f, END, count=100000)
        except UcError:  # it goes on to the parents, which there are none of
            return "not here", count[0]
        return uc.reg_read(UC_ARM_REG_R0), count[0]

    r, bad, found, cost = random.Random(seed), 0, 0, [[], []]
    for _ in range(runs):
        n = r.choice((0, 1, 2, 3, 7, 50, 300, 2000))
        numbers, base = sorted(r.sample(range(n * r.choice((1, 2, 5)) + 3), n)), r.randrange(60000)
        if r.random() < .1:
            r.shuffle(numbers)  # must be right all the same
        uc.mem_write(CLASS, struct.pack("<15I", 0, 0, 0, 0, DEX + 64 * (r.random() < .1), *[0] * 9, FIELDS if n or r.random() < .5 else 0))
        uc.mem_write(FIELDS, struct.pack("<I", n) + b"".join(struct.pack("<4I", CLASS, 8, base + x, 0) for x in numbers))
        want = base + (r.choice(numbers) if n and r.random() < .9 else r.randrange(20000))
        said = [call(f, CLASS, DEX, want) for f in (own, ours)]
        bad += said[0][0] != said[1][0]
        if said[0][0] != "not here":
            found += 1
            if n == 2000:
                for k in (0, 1):
                    cost[k].append(said[k][1])
    print(f"{runs} runs, {found} found, {bad} BAD; instructions for one of 2000 fields, median: {sorted(cost[0])[len(cost[0]) // 2]} before, {sorted(cost[1])[len(cost[1]) // 2]} now")
    sys.exit(bad > 0)


if __name__ == "__main__":
    main()
