"""Short code for NEON instructions whose registers are among d0 to d15, for neon_translate.py: the VFP unit does the work, without a call and without saving registers.

plan(i) returns the parts of the code for an instruction (ARM encoding), or None if this file does not know it. A part is a number, which is a VFP instruction (the same in ARM and Thumb code), or a tuple of the name of a
core instruction and its operands. T stands for a core register that is free, or that code() saves. One number alone can take the place of the instruction.

Like the other translations it leaves two things to the VFP unit: numbers that are too small stay as they are instead of becoming zero, and a NaN can be another NaN."""
import struct

T = "t"
WORD = 0xe << 28


def s_field(n, high, low):
    return (n & 1) << high | n >> 1 << low


def two(op, a, b):
    """A VFP instruction with one source, single precision: sA = op(sB)"""
    return op | s_field(a, 22, 12) | s_field(b, 5, 0)


def three(op, a, b, c):
    return op | s_field(a, 22, 12) | s_field(b, 7, 16) | s_field(c, 5, 0)


MOVE, NEGATE, ABSOLUTE = 0xeeb00a40, 0xeeb10a40, 0xeeb00ac0
move = lambda a, b: two(MOVE, a, b)
move2 = lambda a, b: 0xeeb00b40 | a << 12 | b  # doublewords, d0 to d15
from_core2 = lambda dn, low, high: ("vmov", dn, low, high)
from_core = lambda sn, r: ("vmovs", sn, r)
many = lambda load, rn, dn, count, back: 0xec800b00 | load << 20 | back << 21 | rn << 16 | dn << 12 | 2 * count
many_s = lambda load, rn, sn, count, back: 0xec800a00 | load << 20 | back << 21 | rn << 16 | s_field(sn, 22, 12) | count
one_s = lambda load, rn, sn, at: 0xed800a00 | load << 20 | rn << 16 | s_field(sn, 22, 12) | at >> 2


def constant(i):
    """The value of VMOV and VMVN with a constant, both halves, or None for the other instructions of that kind."""
    cmode, op, v = i >> 8 & 15, i >> 5 & 1, i >> 24 & 1
    v = v << 7 | (i >> 16 & 7) << 4 | i & 15
    if cmode == 14 and op:
        return sum(0xff << 8 * k for k in range(4) if v >> k & 1), sum(0xff << 8 * k for k in range(4) if v >> k + 4 & 1)
    if cmode == 15:
        if op:
            return None
        x = (v & 128) << 24 | (0x3e000000 if v & 64 else 0x40000000) | (v & 63) << 19
        return x, x
    if cmode == 14:
        x = v * 0x01010101
    elif cmode >= 12:
        x = v << 8 | 0xff if cmode == 12 else v << 16 | 0xffff
    elif cmode & 1:
        return None
    elif cmode >= 8:
        x = (v << (8 if cmode & 2 else 0)) * 0x10001
    else:
        x = v << 4 * cmode
    return (x ^ 0xffffffff,) * 2 if op else (x, x)


def copies(pairs):
    """Moves between single registers, (to, from) each, all at the same time. None if a value would have to wait in a third place."""
    out, pairs = [], [(a, b) for a, b in pairs if a != b]
    while pairs:
        k = next((k for k, (a, _) in enumerate(pairs) if all(a != b for j, (_, b) in enumerate(pairs) if j != k)), None)
        if k is None:
            return None
        out.append(move(*pairs.pop(k)))
    # two moves that are one of a doubleword
    done = []
    while out:
        w = out.pop(0)
        for x in out[:1]:
            a, b, c, e = w >> 11 & 30 | w >> 22 & 1, w << 1 & 30 | w >> 5 & 1, x >> 11 & 30 | x >> 22 & 1, x << 1 & 30 | x >> 5 & 1
            if a ^ 1 == c and b ^ 1 == e and a & 1 == b & 1:
                w = move2(a >> 1, b >> 1)
                out.pop(0)
        done.append(w)
    return done


def memory(i, trusted):
    """VLD1 and VST1. An address that is no multiple of 4 is an error for the VFP unit but not for NEON. The compiler says with the size of the lanes that it is one, or in the bits for the alignment.
    trusted is off for code by hand, where only the bits count."""
    rn, dn, rm, load, back = i >> 16 & 15, i >> 12 & 15, i & 15, i >> 21 & 1, i & 15 != 15
    if i >> 22 & 1 or rn == 15:
        return None
    if not i >> 23 & 1:
        count = {7: 1, 10: 2, 6: 3, 2: 4}.get(i >> 8 & 15)
        if not count or dn + count > 16:
            return None
        if i >> 4 & 3 or trusted and i >> 6 & 3 >= 2:
            if rm in (13, 15):
                return [many(load, rn, dn, count, back)]
            return [many(load, rn, dn, count, 0), ("add", rn, rm)]
        out = []
        for k in range(2 * count):
            out += [("ldr", T, rn, 4 * k), from_core(2 * dn + k, T)] if load else [("vmovr", T, 2 * dn + k), ("str", T, rn, 4 * k)]
        size = 8 * count
    else:
        size, how = i >> 10 & 3, i >> 8 & 3
        if how or size == 3 and not load:
            return None
        if size < 3:  # one lane
            at = i >> 4 & 15
            lane, size = at >> 1 + size, 1 << size
            sn, part = 2 * dn + lane * size // 4, lane * size % 4
            if size == 4:
                if at & 3 == 3:
                    if back and rm == 13:
                        return [many_s(load, rn, sn, 1, 1)]
                    out = [one_s(load, rn, sn, 0)]
                else:
                    out = [("ldr", T, rn, 0), from_core(sn, T)] if load else [("vmovr", T, sn), ("str", T, rn, 0)]
            elif load:
                return None
            else:
                out = [("vmovr", T, sn)] + ([("shift", T, T, 8 * part)] if part else []) + [("strb" if size == 1 else "strh", T, rn, 0)]
        else:  # the same value in all lanes
            size, twice = 1 << (i >> 6 & 3), i >> 5 & 1
            if size == 8 or dn + twice > 15:
                return None
            if size == 4 and i >> 4 & 1:
                out = [one_s(1, rn, 2 * dn, 0), move(2 * dn + 1, 2 * dn)]
            else:
                out = [("ldr" if size == 4 else "ldrh" if size == 2 else "ldrb", T, rn, 0)]
                out += [("double", T, 8)] if size == 1 else []
                out += [("double", T, 16)] if size < 4 else []
                out += [from_core2(dn, T, T)]
            if twice:
                out.append(move2(dn + 1, dn))
    if back:
        out.append(("addn", rn, size) if rm == 13 else ("add", rn, rm))
    return out


FLOATS = {0xf2000d00: 0xee300a00, 0xf2200d00: 0xee300a40, 0xf3000d10: 0xee200a00, 0xf2000d10: 0xee000a00, 0xf2200d10: 0xee000a40, 0xf2000c10: 0xeea00a00, 0xf2200c10: 0xeea00a40}  # add, subtract, multiply, and add or subtract the product
SCALED = {0x900: 0xee200a00, 0x100: 0xee000a00, 0x500: 0xee000a40}
CHANGES = {0xf3b90700: ABSOLUTE, 0xf3b90780: NEGATE, 0xf3bb0600: 0xeeb80ac0, 0xf3bb0680: 0xeeb80a40, 0xf3bb0700: 0xeebd0ac0, 0xf3bb0780: 0xeebc0ac0}  # and between integers and numbers


def plan(i, trusted=True):
    parts = simple(i, trusted)
    return scaled(i) if parts is None else parts


def simple(i, trusted):
    dn, n, m, q = i >> 12 & 15, i >> 16 & 15, i & 15, i >> 6 & 1
    if i >> 24 == 0xf4:
        return memory(i, trusted)
    if i >> 28 == 14 and i & 0x0f100f10 == 0x0e000b10 and i >> 23 & 1 and not i >> 7 & 1:  # VDUP from a core register
        r, twice = dn, i >> 21 & 1
        if n + twice > 15 or r in (13, 15):
            return None
        size = 1 if i >> 22 & 1 else 2 if i >> 5 & 1 else 4
        out = [] if size == 4 else [("pack", T, r)] if size == 2 else [("uxtb", T, r), ("double", T, 8), ("double", T, 16)]
        return out + [from_core2(n, *((r, r) if size == 4 else (T, T)))] + ([move2(n + 1, n)] if twice else [])
    if i >> 25 != 0x79 or i >> 22 & 1 or i >> 5 & 1 and not i & 0xfeb80090 == 0xf2800010:
        return None
    if i & 0xfeb80090 == 0xf2800010:  # a constant
        value = constant(i)
        if value is None:
            return None
        low, high = value
        if low == high:
            out = [("set", T, low), from_core2(dn, T, T)]
        else:
            out = [("set", T, low), from_core(2 * dn, T), ("set", T, high), from_core(2 * dn + 1, T)]
        return out + ([move2(dn + 1, dn)] if q else [])
    if i & 0x01800000 == 0x01800000 and i >> 20 & 3 == 3 and not i >> 4 & 1:
        if i & 0xffb00f80 == 0xf3b00c00:  # VDUP from a lane
            if i >> 16 & 7 != 4:
                return None
            source = 2 * m + (i >> 19 & 1)
            return copies([(2 * dn + k, source) for k in range(4 if q else 2)]) or [move2(dn, dn)]
        op = CHANGES.get(i & 0xffbf0f90)
        if op:
            if q and abs(dn - m) == 1:
                return None
            return [two(op, 2 * dn + k, 2 * m + k) for k in range(4 if q else 2)]
        return None
    if i >> 7 & 1:
        return None
    if i & 0xffb00000 == 0xf2b00000 and not i >> 4 & 1:  # VEXT
        by, size = i >> 8 & 15, 16 if q else 8
        if by & 3:
            return None
        source = [2 * n + k for k in range(size // 4)] + [2 * m + k for k in range(size // 4)]
        out = copies([(2 * dn + k, source[by // 4 + k]) for k in range(size // 4)])
        return [move2(dn, dn)] if out == [] else out
    if not i >> 23 & 1:
        if i & 0xffb00f10 == 0xf2200110 and n == m:  # VMOV
            return [move2(dn + k, m + k) for k in range(1 + q)] if dn != m else [move2(dn, dn)]  # the second one is an instruction that does nothing
        op = FLOATS.get(i & 0xffb00f10)
        if op:
            return [three(op, 2 * dn + k, 2 * n + k, 2 * m + k) for k in range(4 if q else 2)]
        if i & 0xffb00f10 == 0xf3000d00 and not q:  # VPADD
            add = lambda a, b, c: three(0xee300a00, a, b, c)
            first, second = add(2 * dn, 2 * n, 2 * n + 1), add(2 * dn + 1, 2 * m, 2 * m + 1)
            if dn != m:
                return [first, second]
            return [second, first] if dn != n else [first, move(2 * dn + 1, 2 * dn)]
    return None


def scaled(i):
    """Products with one lane, single precision: the fields for this are not like the others."""
    if i & 0xfeb00050 != 0xf2a00040 or i >> 22 & 1 or i >> 7 & 1:
        return None
    op, q, dn, n, lane = SCALED.get(i & 0xf00), i >> 24 & 1, i >> 12 & 15, i >> 16 & 15, 2 * (i & 15) + (i >> 5 & 1)
    if not op or lane >> 1 in range(dn, dn + 1 + q):
        return None
    return [three(op, 2 * dn + k, 2 * n + k, lane) for k in range(4 if q else 2)]


def modified(v):
    """A number as a constant of a Thumb instruction, or None."""
    if v < 256:
        return v
    b = v & 255
    if v == b * 0x10001:
        return 0x100 | b
    if v == b * 0x1010101:
        return 0x300 | b
    if v == (v >> 8 & 255) * 0x1000100:
        return 0x200 | v >> 8 & 255
    for by in range(8, 32):
        r = (v << by | v >> 32 - by) & 0xffffffff
        if r < 256 and r & 128:
            return by << 7 | r & 127
    return None


def rotated(v):
    """The same for ARM instructions."""
    for by in range(16):
        r = (v << 2 * by | v >> 32 - 2 * by) & 0xffffffff
        if r < 256:
            return by << 8 | r
    return None


def core(part, thumb):
    """The words of one part, in the order that the ARM encoding has: high halfword first for Thumb."""
    if isinstance(part, int):
        return [part]
    name, *x = part
    if name == "vmov":
        return [0xec400b10 | x[2] << 16 | x[1] << 12 | x[0]]
    if name == "vmovs":
        return [0xee000a10 | s_field(x[0], 7, 16) | x[1] << 12]
    if name == "vmovr":
        return [0xee100a10 | s_field(x[1], 7, 16) | x[0] << 12]
    split = lambda op, v: op | v >> 11 << 26 & 1 << 26 | (v >> 8 & 7) << 12 | v & 255
    if name == "set":
        r, v = x
        for value, a, t in ((v, 0xe3a00000, 0xf04f0000), (v ^ 0xffffffff, 0xe3e00000, 0xf06f0000)):
            c = modified(value) if thumb else rotated(value)
            if c is not None:
                return [split(t | r << 8, c) if thumb else a | r << 12 | c]
        half = lambda top, v: (0xf2c00000 if top else 0xf2400000) | (v >> 12) << 16 | (v >> 11 & 1) << 26 | (v >> 8 & 7) << 12 | r << 8 | v & 255 if thumb else (0xe3400000 if top else 0xe3000000) | (v >> 12) << 16 | r << 12 | v & 0xfff
        return [half(0, v & 0xffff)] + ([half(1, v >> 16)] if v >> 16 else [])
    if name in ("ldr", "str", "ldrh", "strh", "ldrb", "strb"):
        r, n, at = x
        if thumb:
            return [{"ldr": 0xf8d00000, "str": 0xf8c00000, "ldrh": 0xf8b00000, "strh": 0xf8a00000, "ldrb": 0xf8900000, "strb": 0xf8800000}[name] | n << 16 | r << 12 | at]
        if name in ("ldrh", "strh"):
            return [(0xe1d000b0 if name == "ldrh" else 0xe1c000b0) | n << 16 | r << 12 | (at >> 4) << 8 | at & 15]
        return [{"ldr": 0xe5900000, "str": 0xe5800000, "ldrb": 0xe5d00000, "strb": 0xe5c00000}[name] | n << 16 | r << 12 | at]
    if name == "add":
        return [0xeb000000 | x[0] << 16 | x[0] << 8 | x[1] if thumb else 0xe0800000 | x[0] << 16 | x[0] << 12 | x[1]]
    if name == "addn":
        return [(0xf1000000 | x[0] << 16 | x[0] << 8 if thumb else 0xe2800000 | x[0] << 16 | x[0] << 12) | x[1]]
    if name == "double":  # r |= r << n
        r, n = x
        return [0xea400000 | r << 16 | (n >> 2) << 12 | r << 8 | (n & 3) << 6 | r if thumb else 0xe1800000 | r << 16 | r << 12 | n << 7 | r]
    if name == "pack":  # the low half of a register twice
        a, b = x
        return [0xeac04000 | b << 16 | a << 8 | b if thumb else 0xe6800810 | b << 16 | a << 12 | b]
    if name == "uxtb":
        return [0xfa5ff080 | x[0] << 8 | x[1] if thumb else 0xe6ef0070 | x[0] << 12 | x[1]]
    if name == "shift":  # to the right
        a, b, n = x
        return [0xea4f0010 | n >> 2 << 12 | a << 8 | (n & 3) << 6 | b if thumb else 0xe1a00020 | a << 12 | n << 7 | b]
    if name == "push":
        return [0xf84d0d04 | x[0] << 12 if thumb else 0xe52d0004 | x[0] << 12]
    if name == "pop":
        return [0xf85d0b04 | x[0] << 12 if thumb else 0xe49d0004 | x[0] << 12]
    raise ValueError(name)


def touches(parts):
    """The core registers that the parts name."""
    out = set()
    for p in parts:
        if isinstance(p, int):
            if p & 0x0e000e00 == 0x0c000a00:
                out.add(p >> 16 & 15)
        else:
            name, *x = p
            out.update({"vmov": x[1:], "vmovs": x[1:], "vmovr": x[:1], "set": x[:1], "add": x, "addn": x[:1], "double": x[:1], "pack": x, "uxtb": x, "shift": x[:2]}.get(name, x[:2]))
    return out


def pack(w, thumb):
    return struct.pack("<HH", w >> 16, w & 0xffff) if thumb else struct.pack("<I", w)


def code(parts, thumb, free):
    """The code for a list of parts. free has the core registers whose values nobody needs behind it. None if it cannot be done."""
    used, saved = touches(parts), None
    if any(not isinstance(p, int) and T in p for p in parts):
        t = next((r for r in (12, 14, 3, 2, 1, 0) if r in free and r not in used), None)
        if t is None:
            if 13 in used:
                return None
            t = saved = next(r for r in (12, 3, 2, 1, 0, *range(4, 12)) if r not in used)
        parts = [p if isinstance(p, int) else tuple(t if x is T else x for x in p) for p in parts]
        if saved is not None:
            parts = [("push", saved), *parts, ("pop", saved)]
    return b"".join(pack(w, thumb) for p in parts for w in core(p, thumb))
