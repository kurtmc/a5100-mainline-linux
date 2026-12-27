"""Walk callers upwards in Sony's camera program. avup.py FILE DEPTH ADDRESS... (hex function starts). A caller's start is the nearest push before the call."""
import bisect
import collections
import struct
import sys

d = open(sys.argv[1], 'rb').read()
H = struct.unpack('<%dH' % (len(d) // 2), d[:len(d) // 2 * 2])
calls, starts = collections.defaultdict(list), []
for i in range(0x620000 // 2):
    a, b = H[i], H[i + 1]
    if a & 0xff00 == 0xb500 or a == 0xe92d and b & 0x4000:
        starts.append(i * 2)
    if a & 0xf800 == 0xf000 and b & 0xd000 in (0xd000, 0x9000):
        s = a >> 10 & 1
        t = i * 2 + 4 + (s << 24 | (1 ^ (b >> 13 & 1) ^ s) << 23 | (1 ^ (b >> 11 & 1) ^ s) << 22 | (a & 0x3ff) << 12 | (b & 0x7ff) << 1) - (s << 25)
        calls[t].append((i * 2, b & 0xd000 == 0x9000))


def up(t, depth, pad):
    for o, tail in sorted(calls.get(t, []))[:12]:
        f = starts[bisect.bisect(starts, o) - 1]
        print('%s%x in %x%s' % (pad, o, f, ' (tail)' if tail else ''))
        if depth > 1:
            up(f, depth - 1, pad + '  ')


for x in sys.argv[3:]:
    print(x)
    up(int(x, 16), int(sys.argv[2]), '  ')
