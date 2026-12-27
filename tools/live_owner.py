"""Find the objects behind a routine: looks in the live view snapshot for objects by method table and for what points to them.
live_owner.py up METHODTABLE [DEPTH]   (hex file offset of the first method) objects with that table and the objects that point to them"""
import struct, sys
sys.path.insert(0, 'tools')
import live_call as L, real_frame
LINK = 0x43541000; RAM = real_frame.RAM; AREAS = ((0x42d90000, 0x44141000), (0x4e680000, 0x50000000))  # Sony's virtual addresses: data of the program, work memory
def word(v): p = v + 0x40000000 - 0x80000000; return struct.unpack_from('<I', RAM, p)[0] if 0 <= p < len(RAM) - 3 else 0
def find(value):
    want = struct.pack('<I', value); out = []
    for a, b in AREAS:
        lo, hi = a - 0x40000000, b - 0x40000000; at = RAM.find(want, lo, hi)
        while at >= 0:
            if at % 4 == 0: out.append(at + 0x40000000)
            at = RAM.find(want, at + 1, hi)
    return out
def code(v): return v & 1 and 0 < v - LINK < 0x620000
def table(obj):
    """The method table of an object, or None."""
    t = word(obj); return t if t % 4 == 0 and LINK + 0x620000 < t < LINK + 0xc00000 and code(word(t)) and code(word(t + 4)) else None
def holder(at, reach=0x200):
    """The object that contains this address: the nearest earlier word that points to a method table."""
    for o in range(at, at - reach, -4):
        if table(o): return o
def methods(obj, n=24):
    t = table(obj); out = []
    for i in range(n):
        if not code(word(t + 4 * i)): break
        out.append((word(t + 4 * i) & ~1) - LINK)
    return out
def up(objs, depth, pad=''):
    for o in objs:
        t = table(o); print('%s%x table %s methods %s' % (pad, o, '%x' % (t - LINK) if t else None, ' '.join('%x' % m for m in (methods(o) if t else []))))
        if depth: up(dict.fromkeys(h for r in find(o) if (h := holder(r)) and h != o), depth - 1, pad + '  ')
if __name__ == '__main__':
    if sys.argv[1] == 'up': up(find(int(sys.argv[2], 16) + LINK), int(sys.argv[3]) if len(sys.argv) > 3 else 2)
