#!/usr/bin/env python3
"""Compiled Java code uses d30 and d31, which this processor does not have, as a place for numbers on their way between memory and core registers: neon_oat.py FILE.oat [OUT]

ART's compiler keeps these two for itself, and every use goes through the kernel's imitation. Here each method gets one of d0 to d7 for them that none of its instructions names: whatever is in it at the start is of no
use to the method (an argument that it does not look at), and a call may change it. Prints what it changed. The instructions keep their places, so nothing else in the file has to know."""
import collections, lzma, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon_registers as registers, neon_translate


def methods(data):
    """(start, size, address - offset) of each method, from the symbols in .gnu_debugdata."""
    at = lambda e, n: struct.unpack_from("<10I", e, struct.unpack_from("<I", e, 32)[0] + 40 * n)
    count, names = struct.unpack_from("<HH", data, 48)
    text = debug = None
    for n in range(count):
        s = at(data, n)
        name = data[at(data, names)[4] + s[0]:].split(b"\0", 1)[0]
        text, debug = s if name == b".text" else text, s if name == b".gnu_debugdata" else debug
    if not text or not debug:
        return
    small = lzma.decompress(data[debug[4]:debug[4] + debug[5]])
    for n in range(struct.unpack_from("<H", small, 48)[0]):
        s = at(small, n)
        if s[1] == 2:
            for k in range(s[4], s[4] + s[5], 16):
                _, value, size, _, _, where = struct.unpack_from("<IIIBBH", small, k)
                if size and value & 1 and text[3] <= value < text[3] + text[5]:
                    yield value - 1, size, text[3] - text[4]


def changed(data):
    """The new contents, and what happened."""
    out, done, known = bytearray(data), collections.Counter(), registers.Registers(neon_translate.Uses(set()), neon_translate.PROJECT)
    for start, size, shift in sorted(set(methods(data))):
        code = struct.unpack_from(f"<{size // 2}H", data, start - shift)
        k, uses = 0, {}
        while k + 1 < len(code):  # the numbers behind the last instruction can look like code. Then a register too many counts as used
            if code[k] >> 11 < 0x1d:
                k += 1
                continue
            word = code[k] << 16 | code[k + 1]
            i = neon_translate.from_thumb(word)
            if i and (i >> 25 == 0x79 or i >> 24 == 0xf4 or i & 0x0c000e00 == 0x0c000a00 and i >> 28 < 15):
                uses[k] = i
            k += 2
        high = {k: i for k, i in uses.items() if {registers.number(i, f) for f in registers.fields(i)} & {30, 31}}
        if not high:
            continue
        done["methods"] += 1
        taken = set()
        for k, i in uses.items():
            r = known[i] if i >> 28 != 15 else None
            if r is None:
                taken |= {registers.number(i, f) + n for f in registers.fields(i) for n in (0, 1)}
            else:
                taken |= {n for n in range(32) if (r[0] | r[1] | r[2]) >> 2 * n & 3}
        free = [n for n in range(7, -1, -1) if n not in taken]
        need = sorted({registers.number(i, f) for i in high.values() for f in registers.fields(i)} & {30, 31})
        if len(free) < len(need):
            done["methods without a free register"] += 1
            continue
        for k, i in high.items():
            new = i
            for f in registers.fields(i):
                n = registers.number(i, f)
                if n in need:
                    new = registers.renumbered(new, f, free[need.index(n)])
            if neon_translate.wants(new):
                done["instructions that stay"] += 1
                continue
            word = neon_translate.to_thumb(new)
            struct.pack_into("<HH", out, start - shift + 2 * k, word >> 16, word & 0xffff)
            done["instructions"] += 1
    return bytes(out), done


if __name__ == "__main__":
    with open(sys.argv[1], "rb") as f:
        new, done = changed(f.read())
    print(", ".join(f"{n} {what}" for what, n in done.items()) or "nothing to do")
    if len(sys.argv) > 2:
        with open(sys.argv[2], "wb") as f:
            f.write(new)
