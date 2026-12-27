"""Find text in Sony's camera program and the code that uses it. avstr.py REGEX   Prints: text address, text, code addresses (Thumb "ldr rX, =offset; add rX, pc" pairs)."""
import glob, re, struct, sys
d = open(glob.glob('vendor/sony-fw/out/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked_unpacked/av-cam.bin')[0], 'rb').read()
def users():
    """target file offset -> code offsets that build it relative to pc"""
    out = {}
    for p in range(0, 0x620000, 2):
        h, = struct.unpack_from('<H', d, p)
        if h >> 11 == 9: r, lit, n = h >> 8 & 7, (p + 4 & ~3) + (h & 255) * 4, 2
        elif h == 0xf8df: k, = struct.unpack_from('<H', d, p + 2); r, lit, n = k >> 12, (p + 4 & ~3) + (k & 0xfff), 4
        else: continue
        if lit + 4 > len(d): continue
        v, = struct.unpack_from('<I', d, lit)
        if v >= len(d): continue
        for q in range(p + n, p + n + 40, 2):
            g, = struct.unpack_from('<H', d, q)
            if g & 0xff78 == 0x4478 and (g & 7 | g >> 4 & 8) == r: out.setdefault(v + q + 4, []).append(p); break
    return out
if __name__ == '__main__':
    u = users()
    for m in re.finditer(rb'[\x20-\x7e]{4,}', d):
        if re.search(sys.argv[1].encode(), m.group()): print('%x  %s  <- %s' % (m.start(), m.group().decode()[:110], ' '.join('%x' % x for a in range(m.start(), m.end()) for x in u.get(a, []))[:120]))
