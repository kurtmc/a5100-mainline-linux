"""List the camera program's functions that touch the image front end at fc000000 (base loaded as a constant), with the offsets they use. Reads the program file only."""
import collections, re, struct, sys
sys.path.insert(0, 'tools')
import avrun
d = open(avrun.IMAGE, 'rb').read(); END = 0x620000
H = struct.unpack('<%dH' % (END // 2), d[:END])
hits = []
for i in range(len(H) - 1):  # mov.w rX, #0xfc000000  (4f f0 7c 4x)
    if H[i] == 0xf04f and H[i + 1] & 0xf0ff == 0x407c: hits.append(i * 2)
lit = [o for o in range(0, END, 4) if 0xfc000000 <= struct.unpack_from('<I', d, o)[0] < 0xfc100000]
print(len(hits), 'places load fc000000;', len(lit), 'constants above it')
c = collections.Counter(struct.unpack_from('<I', d, o)[0] for o in lit)
print('constants', ' '.join('%x:%d' % x for x in sorted(c.items())))
groups, last = [], -10**9
for h in hits:
    if h - last > 0x400: groups.append([h, h, 0])
    groups[-1][1] = h; groups[-1][2] += 1; last = h
print('code areas', ' '.join('%x-%x:%d' % tuple(g) for g in groups))
