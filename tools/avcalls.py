"""List callers of functions in Sony's camera program. avcalls.py FILE ADDRESS... (hex). Decodes Thumb-2 BL, BLX and B.W directly."""
import struct
import sys

d = open(sys.argv[1], 'rb').read()
want = {int(x, 16) for x in sys.argv[2:]}
H = struct.unpack('<%dH' % (len(d) // 2), d[:len(d) // 2 * 2])
hits = {w: [] for w in want}
for i in range(len(H) - 1):
    a, b = H[i], H[i + 1]
    if a & 0xf800 != 0xf000 or b & 0x8000 == 0:
        continue
    kind = {0xd000: 'bl', 0xc000: 'blx', 0x9000: 'b.w'}.get(b & 0xd000)
    if not kind:
        continue
    s = a >> 10 & 1
    i1, i2 = 1 ^ (b >> 13 & 1) ^ s, 1 ^ (b >> 11 & 1) ^ s
    off = (s << 24 | i1 << 23 | i2 << 22 | (a & 0x3ff) << 12 | (b & 0x7ff) << 1) - (s << 25)
    pc = i * 2 + 4
    t = ((pc & ~3) if kind == 'blx' else pc) + off
    if t in want:
        hits[t].append('%s@%x' % (kind, i * 2))
for w in sorted(want):
    print('%x: %d callers: %s' % (w, len(hits[w]), ' '.join(hits[w][:40])))
