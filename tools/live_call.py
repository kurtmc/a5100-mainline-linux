"""Run Sony's camera routines on this computer from the moment of the switch: memory and registers saved by live_takeover.py and live_pull.py.
live_call.py ADDRESS [ARG|@ ..] (hex; o = the live sensor driver object, @ = empty 256-byte buffer) | live_call.py vtable"""
import glob, struct, sys
sys.path.insert(0, 'tools')
import avrun, real_frame, sensor_power as s, live_takeover as t
def snapshot():
    ram = bytearray(real_frame.RAM)
    for name, base in (('program', 0x82d90000), ('work', 0x8e680000)): d = open('%s/%s.mem' % (t.OUT, name), 'rb').read(); ram[base - 0x80000000:base - 0x80000000 + len(d)] = d
    return bytes(ram)
def registers():
    regs = {}
    for f in ['%s/%s.bin' % (t.OUT, n) for n in ('regs', 'regs2')] + sorted(glob.glob(t.OUT + '/block-*.bin')):
        a, rows = t.sample(open(f, 'rb').read()); regs.update({x: v for x, v in zip(a, rows[-1][1:]) if not (f.endswith(('regs.bin', 'regs2.bin')) and x in regs)})
    return regs
real_frame.RAM = snapshot(); REGS = registers(); OBJ = s.objects()
PICTURE = {'lists-93': 0x53300000, 'lists-96': 0x56100000, 'raw-a': 0x54a28800, 'raw-b': 0x54cd9000, 'small': 0x52ec0000}  # Sony's virtual address = physical - 0x40000000
# front-end registers read by hand after the switch
REGS.update({0xfc01f000: 0x20000, 0xfc01f008: 0x20000, 0xfc01f010: 0x5860000, 0xfc01f144: 0xc, 0xfc01f15c: 9, 0xfc01f160: 0xa, 0xfc01f168: 8, 0xfc01e008: 0x20000, 0xfc01e010: 0x8210000, 0xfc01d000: 0x80000000, 0xfc01d010: 0x800000,
             0xfc01d014: 0x8050000, 0xfc01d018: 0x1fd1288, 0xfc01d01c: 0x1fd0288, 0xfc029000: 4, 0xfc029004: 0xf2, 0xfc029008: 0x77, 0xfc029010: 0xfd, 0xfc029014: 0xf1, 0xfc029018: 0x7f, 0xfc029020: 4, 0xfc029028: 0x7e,
             0xfc080000: 0x100, 0xfc080020: 0xfffff0, 0xfc080028: 0xfffffc, 0xfc080030: 0x107abc, 0xfc080034: 0xfffffc, 0xfc08003c: 0x10, 0xfc080054: 0x10, 0xfc080100: 0x1f7, 0xfc080108: 8, 0xfc08010c: 3, 0xfc080114: 1,
             0xfc0100f0: 0x537b0170, 0xfc0100f8: 0xeccd0a01, 0xf292b000: 0x100ff})
def machine(**over):
    m = s.machine(); m.uc.mem_map(0x50000000, 0xc000000)
    for name, at in PICTURE.items(): m.uc.mem_write(at, open('%s/%s.mem' % (t.OUT, name), 'rb').read())
    m.regs.clear(); m.regs.update(REGS); m.regs.update({int(k[1:], 16): v for k, v in over.items()}); return m
def short(io, n=30): return ' '.join('%s%x%s' % (k, a, '=%x' % (v & 0xffffffff)) if k != 'wait' else 'wait%d' % v for k, a, z, v, pc in io[:n]) + (' ...%d' % len(io) if len(io) > n else '')
if __name__ == '__main__':
    if sys.argv[1] == 'vtable':
        for i in range(2, 60):
            f, = struct.unpack_from('<I', real_frame.RAM, 0x3541000 + s.VTABLE + 4 * i - 8 + 0)
            if not 0x43541000 < f < 0x43c00000: continue
            m = machine(); b = m.alloc(256); r, io = m.call((f & ~1) - avrun.LINK, OBJ[0], b, b, 0, limit=3000000)
            print('%2d %06x ret %x %s | %s | %s' % (i - 2, (f & ~1) - avrun.LINK, r & 0xffffffff, 'FAULT ' + m.fault if m.fault else '', dict(m.calls), short(io, 14)))
    else:
        m = machine(); args = [OBJ[0] if a == 'o' else m.alloc(256) if a == '@' else int(a, 16) for a in sys.argv[2:]]; r, io = m.call(int(sys.argv[1], 16), *args, limit=6000000)
        s.show(io); print('returned %x' % (r & 0xffffffff), 'FAULT ' + m.fault if m.fault else '', dict(m.calls))
