"""Find code in Sony's camera program (position-independent Thumb-2). avcam.py FILE refs OFFSET_LO OFFSET_HI | hw LO HI [CODE_LO CODE_HI]"""
import collections
import struct
import sys

d = open(sys.argv[1], 'rb').read()
H = struct.unpack('<%dH' % (len(d) // 2), d[:len(d) // 2 * 2])


def word(o):
    return struct.unpack_from('<I', d, o)[0] if 0 <= o <= len(d) - 4 else 0


def literals():
    """Yields (code offset, register, value) for every PC-relative load, and resolves a following 'add rX, pc'."""
    for i, h in enumerate(H[:-1]):
        o = i * 2
        if h & 0xf800 == 0x4800:
            reg, value = h >> 8 & 7, word((o + 4 & ~3) + (h & 0xff) * 4)
        elif h & 0xff7f == 0xf85f:
            imm = H[i + 1] & 0xfff
            reg, value = H[i + 1] >> 12, word((o + 4 & ~3) + (imm if h & 0x80 else -imm))
        else:
            continue
        for j in range(i + 1, min(i + 14, len(H))):
            if H[j] == 0x4478 | (reg & 7) | (reg & 8) << 4:
                yield o, 'pc', (value + j * 2 + 4) & 0xffffffff
                break
        yield o, 'abs', value


lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)
if sys.argv[2] == 'refs':
    for o, kind, v in literals():
        if kind == 'pc' and lo <= v < hi:
            print('%x uses %x %r' % (o, v, d[v:v + 40].split(b'\0')[0]))
else:
    a, b = (int(x, 16) for x in sys.argv[5:7]) if len(sys.argv) > 5 else (0, len(d))
    found = collections.defaultdict(list)
    for o, kind, v in literals():
        if kind == 'abs' and lo <= v < hi and a <= o < b:
            found[v].append(o)
    for v in sorted(found):
        print('%x: %d uses, at %s' % (v, len(found[v]), ' '.join('%x' % o for o in found[v][:8])))
