"""Sony's power-on register tables from the settings store: pins (f9014a), interrupts (fc0000), registers (fb0000). Each entry is {0 set bits | 1 keep bits | 2 write, address, value}. port_table.py [raw]"""
import struct, sys
sys.path.insert(0, 'tools'); import avrun
s = avrun.machine().settings
def table(i):
    try: d = bytes(s.getProperty(i).data)
    except Exception as e: print('%x: %r' % (i, e)); return []
    out = []
    for k in range(0, len(d) - 11, 12):
        e = struct.unpack_from('<III', d, k)
        if e == (0, 0, 0): break
        out.append(e)
    print('%x: %d bytes, %d entries' % (i, len(d), len(out))); return out
T = {i: table(i) for i in (0xf9014a, 0xfc0000, 0xfb0000)}
reg = {}
for i, t in T.items():
    for op, a, v in t:
        if 'raw' in sys.argv: print('%x %s %x %08x' % (i, ('|=', '&=', '=')[op] if op < 3 else op, a, v))
        o = reg.get(a, 0); reg[a] = o | v if op == 0 else o & v if op == 1 else v
        for base in (a & ~15,):
            if a & 15 == 4: reg[base] = reg.get(base, 0) | v
            if a & 15 == 8: reg[base] = reg.get(base, 0) & ~v
names = {0xf2910000: ('dir', 'rdata', 'inen', 'port', 'out'), 0xf2912000: ('oen', 'ien', 'drv1', 'drv2', 'pud1', 'pud2')}
for base, n in names.items():
    print(n)
    for b in range(18):
        row = [reg.get(base + b * 0x100 + k * 16) for k in range(len(n))]
        if any(x is not None for x in row): print('%3d' % b, ' '.join('%8s' % ('-' if x is None else '%x' % x) for x in row))
print('other registers:', ' '.join('%x=%x' % (a, v) for a, v in sorted(reg.items()) if not 0xf2910000 <= a < 0xf2913000 and not a & 12))
