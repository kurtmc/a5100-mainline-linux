"""Follow callers upwards in Sony's camera program: direct calls, function pointers in the snapshot's memory (methods of objects) and tail calls. av_up.py ADDRESS.. [-d DEPTH] (hex file offsets)
Function starts are guessed from the push at the beginning."""
import bisect, glob, re, struct, sys
d = open(glob.glob('vendor/sony-fw/out/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked_unpacked/av-cam.bin')[0], 'rb').read(); LINK = 0x43541000
H = struct.unpack('<%dH' % (len(d) // 2), d[:len(d) // 2 * 2])
calls, starts = {}, []
for i in range(len(H) - 1):
    a, b = H[i], H[i + 1]
    if a & 0xff00 == 0xb500 or a == 0xe92d and b & 0x4000 or a & 0xfff0 == 0xb570: starts.append(i * 2)
    if a & 0xf800 == 0xf000 and b & 0x8000 and b & 0xd000 in (0xd000, 0x9000):
        s = a >> 10 & 1; i1, i2 = 1 ^ (b >> 13 & 1) ^ s, 1 ^ (b >> 11 & 1) ^ s; off = (s << 24 | i1 << 23 | i2 << 22 | (a & 0x3ff) << 12 | (b & 0x7ff) << 1) - (s << 25)
        calls.setdefault(i * 2 + 4 + off, []).append(i * 2)
def pointers(f):
    want = struct.pack('<I', f + LINK | 1); out, at = [], d.find(want)
    while at >= 0:
        if at % 4 == 0: out.append(at)
        at = d.find(want, at + 1)
    return out
def owner(at):
    """The start of the function around this address. A few loads can stand before the push: accept an earlier start if something calls or points there."""
    i = bisect.bisect_right(starts, at) - 1; f = starts[i] if i >= 0 else 0
    return next((g for g in range(f, f - 14, -2) if g in calls or pointers(g)), f)
def up(f, depth, pad='', seen=None):
    seen = set() if seen is None else seen
    if f in seen or depth < 0: return
    seen.add(f); c = calls.get(f, []); p = pointers(f)
    print('%s%x: %s%s' % (pad, f, 'called at ' + ' '.join('%x(in %x)' % (x, owner(x)) for x in c[:8]) if c else 'no direct calls', '; pointer in ' + ' '.join('%x' % x for x in p[:6]) if p else ''))
    for o in dict.fromkeys(owner(x) for x in c[:8]): up(o, depth - 1, pad + '  ', seen)
if __name__ == '__main__':
    a = sys.argv[1:]; depth = int(a.pop(a.index('-d') + 1)) if '-d' in a else 4
    for x in a:
        if x != '-d': up(int(x, 16), depth)
