"""Which registers from d0 to d31 an instruction for NEON or the VFP unit reads and writes, and which jump leads where: for neon_oat.py and neon_places.py.

A mask has two bits for each doubleword, one for each half: bit n is s<n> for the lower ones."""
import os, subprocess


def d(n, count=1):
    return ((1 << 2 * count) - 1) << 2 * n & (1 << 64) - 1


def s(n, count=1):
    return ((1 << count) - 1) << n & (1 << 64) - 1


def spread(mask):
    """From a mask of doublewords to one of halves."""
    out = 0
    while mask:
        k = mask & -mask
        out |= 3 * k * k
        mask ^= k
    return out


def vfp(w):
    """What a VFP instruction reads and writes: (read, written). None if it is none. The moves between NEON lanes and core registers are not here."""
    if w >> 28 == 15 or w & 0x0c000e00 != 0x0c000a00:
        return None
    double = w >> 8 & 1
    if double:
        reg, a, b, c = d, w >> 18 & 16 | w >> 12 & 15, w >> 3 & 16 | w >> 16 & 15, w >> 1 & 16 | w & 15
    else:
        reg, a, b, c = s, w >> 11 & 30 | w >> 22 & 1, w >> 15 & 30 | w >> 7 & 1, w << 1 & 30 | w >> 5 & 1
    if w & 0x0fe00000 == 0x0c400000:  # two core registers
        r = reg(c) if double else s(c, 2)
        return (r, 0) if w >> 20 & 1 else (0, r)
    if w & 0x0e000000 == 0x0c000000:
        r = reg(a) if w & 0x01200000 == 0x01000000 else d(a, (w & 0xff) // 2) if double else s(a, w & 0xff)
        return (0, r) if w >> 20 & 1 else (r, 0)
    if w >> 4 & 1:  # one core register
        if double:
            r = s(2 * b + (w >> 21 & 1))
        else:
            r = 0 if w >> 21 & 7 else s(b)  # or the status register
        return (r, 0) if w >> 20 & 1 else (0, r)
    what, how = w >> 20 & 0xb, w >> 16 & 15
    if what != 0xb:
        return reg(b) | reg(c) | (reg(a) if what in (0, 1, 9, 10) else 0), reg(a)  # 0, 1, 9 and 10 add to what is there
    sd, sm = s(w >> 11 & 30 | w >> 22 & 1), s(w << 1 & 30 | w >> 5 & 1)
    dd, dm = d(w >> 18 & 16 | w >> 12 & 15), d(w >> 1 & 16 | w & 15)
    if not w >> 6 & 1:
        return 0, reg(a)  # a constant
    if how == 7 and w >> 7 & 1:  # between the two sizes
        return (dm, sd) if double else (sm, dd)
    if how == 8:  # from an integer
        return sm, reg(a)
    if how in (12, 13):  # to an integer
        return reg(c), sd
    if how in (4, 5):  # compare
        return reg(a) | (0 if how == 5 else reg(c)), 0
    if how in (10, 11, 14, 15):  # fixed point
        return reg(a), reg(a)
    if how in (2, 3):  # half precision
        return sm | dm | sd | dd, sd
    return reg(c), reg(a)


def lane(i):
    """Does this instruction only put something into a part of its register? Then what was there before is not a value that it needs."""
    return i & 0x0f900f10 == 0x0e000b10 or i & 0xffb00000 == 0xf4a00000 and i & 0xc00 != 0xc00


class Registers:
    """(read, only kept, written) for each VFP or NEON instruction."""

    def __init__(self, uses, project):
        tool, source, header = f"{project}/build/neon/needs", f"{project}/tools/neon_needs.c", f"{project}/mainline/neon/neon.h"
        if not os.path.exists(tool) or os.path.getmtime(tool) < max(map(os.path.getmtime, (source, header))):
            subprocess.run(["gcc", "-O2", "-w", f"-I{project}/mainline/neon", source, "-lm", "-o", f"{tool}.{os.getpid()}"], check=True)
            os.replace(f"{tool}.{os.getpid()}", tool)
        self.of, words = {}, sorted(uses.of)
        said = subprocess.run([tool], input="\n".join(f"{w:x}" for w in words), capture_output=True, text=True, check=True).stdout.split("\n")
        for w, line in zip(words, said):
            known, looks, written, *_ = uses.of[w]
            if w >> 28 != 15 and w & 0x0f000f10 != 0x0e000b10:
                self.of[w] = vfp(w)[0], 0, vfp(w)[1]
            elif w >> 28 != 15:
                n = w >> 3 & 16 | w >> 16 & 15
                if w >> 20 & 1:
                    self.of[w] = d(n), 0, 0
                elif w >> 23 & 1:
                    self.of[w] = 0, 0, d(n, 1 + (w >> 21 & 1))
                else:
                    self.of[w] = (0, 0, s(2 * n + (w >> 21 & 1))) if not w & 0x00400060 else (0, d(n), d(n))
            elif not known:
                self.of[w] = None
            else:
                needs, kept = (int(x, 16) for x in line.split())
                if w & 0xffb00010 != 0xf2b00000:  # only VEXT has sources that it does not need
                    needs |= looks & ~written
                if not lane(w):
                    needs, kept = needs | kept, 0
                self.of[w] = spread(needs), spread(kept), spread(written)
        # Where a register is source and target, only the form with separate ones tells what the source is for. It does not exist for multiplications by one lane
        far = {w: canonical(w) for w in words if self.of[w] and w >> 28 == 15 and fields(w) != "dn"}
        self.of.update({w: tuple(moved(mask, c, w) for mask in self.of[c]) for w, c in far.items() if c != w})

    def __getitem__(self, w):
        if w not in self.of:
            r = vfp(w)
            self.of[w] = (r[0], 0, r[1]) if r else (0, 0, 0)
        return self.of[w]


def kind(code, pc):
    """What a jump is: "call", "jump", "return", "away" (to an address in a register) or "lost" (nobody knows where)."""
    thumb, w, _ = code.insns[pc]
    if thumb and w is None:
        h = code.half(pc)
        if h & 0xff80 == 0x4780:
            return "call"
        if h & 0xff80 == 0x4700:
            return "return" if h >> 3 & 15 == 14 else "away"
        return "return" if h & 0xff00 == 0xbd00 or h == 0x46f7 else "jump" if pc in code.jumps and code.jumps[pc][0] else "jump" if h & 0xff00 in (0xde00, 0xdf00) else "lost"
    if thumb:
        if w & 0xf8008000 == 0xf0008000:
            return "call" if w & 0xc000 == 0xc000 else "jump"
        if w & 0xfff0ffe0 == 0xe8d0f000:
            return "lost" if pc in code.lost or not code.jumps[pc][0] else "jump"
        if w & 0xfe508000 == 0xe8108000 or w & 0xffff0fff == 0xf85d0b04:  # pop
            return "return"
        return "away" if w & 0xff70f000 == 0xf850f000 and w >> 16 & 15 != 15 else "lost"
    if w >> 28 == 15 or w & 0x0f000000 == 0x0b000000 or w & 0x0ffffff0 == 0x012fff30:
        return "call"
    if w & 0x0e000000 == 0x0a000000 or w & 0x0ff000f0 == 0x07f000f0:  # the second one is UDF, which ends the program
        return "jump"
    if w & 0x0ffffff0 == 0x012fff10:
        return "return" if w & 15 == 14 else "away"
    if w & 0x0e108000 == 0x08108000 or w & 0x0fff0fff == 0x049d0004 or w & 0x0fffffff == 0x01a0f00e:
        return "return"
    return "lost"


def fields(i):
    """The fields of an instruction (ARM encoding) that name doubleword registers: "d", "n", "m"."""
    if i >> 25 == 0x79:
        if not i >> 23 & 1:
            return "dnm"
        if i >> 4 & 1:
            return "d" if not i >> 19 & 7 and not i >> 7 & 1 else "dm"
        if i >> 20 & 3 == 3:
            return "dnm" if not i >> 24 & 1 or i & 0xc00 == 0x800 else "dm"
        return "dn" if i >> 6 & 1 else "dnm"
    if i >> 24 == 0xf4:
        return "d"
    if i & 0x0c000f00 != 0x0c000b00:
        return "d" if i & 0x0fbf0fd0 == 0x0eb70ac0 else ""  # from single to double precision
    if i & 0x0fe00000 == 0x0c400000:
        return "m"
    if i & 0x0e000000 == 0x0c000000:
        return "d"
    if i >> 4 & 1:
        return "n"
    what, how = i >> 20 & 0xb, i >> 16 & 15
    if what != 0xb:
        return "dnm"
    if not i >> 6 & 1 or how in (5, 8, 10, 11, 14, 15):
        return "d"
    return "m" if how in (12, 13) or how == 7 and i >> 7 & 1 else "dm"


PLACES = {"d": (22, 12), "n": (7, 16), "m": (5, 0)}


def number(i, field):
    high, low = PLACES[field]
    return (i >> high & 1) << 4 | i >> low & 15


def renumbered(i, field, n):
    high, low = PLACES[field]
    return i & ~(1 << high | 15 << low) | n >> 4 << high | (n & 15) << low


def canonical(i):
    """The same instruction with its fields far apart, so that the registers of each one can be told."""
    for f, n in zip("dnm", (0, 8, 16)):
        if f in fields(i):
            i = renumbered(i, f, n)
    return i


def moved(mask, c, w):
    """The registers in mask, which c = canonical(w) uses, as w names them."""
    out = 0
    for f, n in zip("dnm", (0, 8, 16)):
        if f in fields(c):
            wide = 0xffffffff if f == "m" or len(fields(c)) == 1 else 0xffff
            out |= (mask >> 2 * n & wide) << 2 * number(w, f)
    return out & (1 << 64) - 1
