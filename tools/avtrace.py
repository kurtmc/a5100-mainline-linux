"""Follow calls in Sony's camera program down to hardware. avtrace.py FILE DEPTH START... (hex function starts).

Prints, per start, the call paths that reach code loading hardware addresses, and the 4 KB blocks they load.
"""
import struct
import sys

d = open(sys.argv[1], 'rb').read()
H = struct.unpack('<%dH' % (len(d) // 2), d[:len(d) // 2 * 2])


def target(i):
    a, b = H[i], H[i + 1]
    if a & 0xf800 != 0xf000 or b & 0x8000 == 0:
        return None
    kind = b & 0xd000
    if kind not in (0xd000, 0x9000):
        return None
    s = a >> 10 & 1
    off = (s << 24 | (1 ^ (b >> 13 & 1) ^ s) << 23 | (1 ^ (b >> 11 & 1) ^ s) << 22 | (a & 0x3ff) << 12 | (b & 0x7ff) << 1) - (s << 25)
    return i * 2 + 4 + off, kind == 0x9000


def scan(start, limit=0x1400):
    """One function: linear sweep until a return with no forward branch past it. Returns calls and hardware constants."""
    calls, hw, i, far, end = [], [], start // 2, start, start + limit
    while i * 2 < end and i + 1 < len(H):
        o, h = i * 2, H[i]
        wide = h & 0xe000 == 0xe000 and h & 0x1800
        lit = None
        if h & 0xf800 == 0x4800:
            lit = (o + 4 & ~3) + (h & 0xff) * 4
        elif h == 0xf8df:
            lit = (o + 4 & ~3) + (H[i + 1] & 0xfff)
        if lit and lit + 4 <= len(d):
            v = struct.unpack_from('<I', d, lit)[0]
            if v & 3 == 0 and 0xf2000000 <= v < 0xf6000000 and v & 0xfff < 0x800:
                hw.append(v)
        jump = None
        if h & 0xf000 == 0xd000 and h & 0xf00 < 0xe00:
            jump = o + 4 + ((h & 0xff) - (h & 0x80) * 2) * 2
        elif h & 0xf800 == 0xe000:
            jump = o + 4 + ((h & 0x7ff) - (h & 0x400) * 2) * 2
        elif h & 0xf500 == 0xb100:
            jump = o + 4 + ((h >> 3 & 0x1f) | (h >> 4 & 0x20)) * 2
        if jump and start <= jump < end:
            far = max(far, jump)
        stop = h == 0x4770 or h & 0xff00 == 0xbd00 or h & 0xf800 == 0xe000
        if wide:
            t = target(i)
            if t:
                calls.append(t[0])
                stop = t[1]
            elif h == 0xe8bd and H[i + 1] & 0x8000:
                stop = True
        i += 2 if wide else 1
        if stop and i * 2 > far:
            break
    return list(dict.fromkeys(calls)), hw


def walk(start, depth, path, seen):
    if start in seen or not 0 < start < 0x620000:
        return
    seen.add(start)
    calls, hw = scan(start)
    if hw:
        print('  ' + ' > '.join('%x' % p for p in path + [start]), '|', ' '.join('%x' % v for v in sorted(set(hw))[:8]))
    if depth:
        for c in calls:
            walk(c, depth - 1, path + [start], seen)


for s in sys.argv[3:]:
    print(s)
    walk(int(s, 16), int(sys.argv[2]), [], set())
