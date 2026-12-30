#!/usr/bin/env python3
"""Do the functions of mainline/android/audio.cc give the same as those of Android's libaudioutils.so? audio_test.py LIBAUDIOUTILS.so [RUNS] [SEED]. Unicorn runs both."""
import math, os, random, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt
from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM
from unicorn.arm_const import *

HEAP, STACK, END = 0x60000000, 0x7eff0000, 0x7f000000


class Machine:
    def __init__(self, data):
        elf = nt.Elf(data)
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        for l in elf.loads:
            first = l[2] & ~0xfff
            uc.mem_map(first, (l[2] + l[5] + 0xfff & ~0xfff) - first)
            uc.mem_write(l[2], data[elf.offset(l[2]):elf.offset(l[2]) + l[4]])
        self.names = android_hooks.names(elf)
        for at, size in ((HEAP, 0x4000), (STACK - 0x1000, 0x2000), (END, 0x1000)):
            uc.mem_map(at, size)
        uc.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
        uc.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
        self.count = 0
        self.plt = {self.names[n] & ~1: f for n, f in (("fminf", min), ("fmaxf", max), ("roundf", lambda v, _: math.copysign(math.floor(abs(v) + .5), v)))}  # what it calls in libm
        uc.hook_add(UC_HOOK_CODE, self.step)

    def step(self, uc, at, *_):
        self.count += 1
        if at in self.plt:
            a, b = struct.unpack("<2f", struct.pack("<2I", uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)))
            uc.reg_write(UC_ARM_REG_R0, struct.unpack("<I", struct.pack("<f", self.plt[at](a, b)))[0])
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    def call(self, name, heap, *numbers):
        self.uc.mem_write(HEAP, heap)
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2), numbers):
            self.uc.reg_write(r, v)
        self.uc.reg_write(UC_ARM_REG_SP, STACK)
        self.uc.reg_write(UC_ARM_REG_LR, END | 1)
        try:
            self.uc.emu_start(self.names[name], END, count=1000000)
        except Exception as e:
            sys.exit(f"{name} {numbers}: {e} at {self.uc.reg_read(UC_ARM_REG_PC):x}")
        assert self.uc.reg_read(UC_ARM_REG_PC) == END
        return self.uc.reg_read(UC_ARM_REG_R0), bytes(self.uc.mem_read(HEAP, len(heap)))


def main():
    data, runs, seed = open(sys.argv[1], "rb").read(), int((sys.argv + ["", "3000"])[2] or 3000), int((sys.argv[3:] or ["1"])[0])
    machines = Machine(data), Machine(android_hooks.hooked(data, f"{nt.PROJECT}/mainline/android/audio.cc"))
    r, bad, samples = random.Random(seed), 0, 0
    number = lambda: r.choice((r.uniform(-1, 1), r.uniform(-1, 1), r.uniform(-1.001, 1.001), r.uniform(-9, 9), 1.0, -1.0, 0.0, -0.0, r.randint(-32768, 32768) / 32768, (r.randint(-32768, 32767) + .5) / 32768, math.inf, -math.inf, 1e30, 1e-42))
    for n in range(runs):
        what = r.choice(("memcpy_to_i16_from_float", "audio_utils_compute_energy_mono"))
        k, at, same = r.randint(0, 200), 4 * r.randrange(8), r.random() < .3
        if what.endswith("mono"):
            kind = r.choice((1, 1, 1, 2, 3, 4, 5, 5, 6))
            body = b"".join(struct.pack("<f", number() if r.random() < .02 else r.uniform(-1, 1)) for _ in range(k)) if kind == 5 else r.randbytes(k * {1: 2, 2: 1, 3: 4, 4: 4, 6: 3}[kind])
            at += r.randrange(2) * 2 if kind == 1 else r.randrange(4) if kind in (2, 6) else 0
            said = [m.call(what, bytes(at) + body, HEAP + at, kind, k)[0] for m in machines]
            said = [struct.unpack("<f", struct.pack("<I", v))[0] for v in said]
            wrong = not (said[0] == said[1] or all(map(math.isnan, said)))
        else:
            body = b"".join(struct.pack("<f", number()) for _ in range(k))
            heap = bytes(at) + body + bytes(4 * k + 64)
            to = HEAP + at + (0 if same else (len(body) + 3 & ~3))
            said = [m.call(what, heap, to, HEAP + at, k)[1] for m in machines]
            wrong = said[0] != said[1]
        samples += k
        bad += wrong
        if wrong and bad < 10: print("BAD", n, what, k, at, same, said if what.endswith("mono") else "")
    print(f"{runs} runs, {bad} BAD; instructions for each number: {machines[0].count / samples:.1f} with NEON, {machines[1].count / samples:.1f} now")
    sys.exit(bad > 0)


if __name__ == "__main__":
    main()
