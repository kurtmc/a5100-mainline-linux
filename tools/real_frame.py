"""Run Sony's per-frame display code on this computer with the camera's own memory (build/ram, from tools/ram_dump.py). Prints the register writes in order.
real_frame.py [FRAMES] | import frames(n) -> list of lists of (address, value, code offset)"""
import json, struct, sys
sys.path.insert(0, 'tools')
import avrun
from unicorn.arm_const import UC_ARM_REG_R1
RAM = open('build/ram/sony.bin', 'rb').read()
class Real(avrun.Machine):
    def __init__(self):
        init, avrun.LINK = avrun.LINK, avrun.LINK
        super().__init__(False, 0)
        self.uc.mem_map(0x40000000, avrun.LINK - 0x40000000); self.uc.mem_map(avrun.LINK + avrun.SIZE, 0x50000000 - avrun.LINK - avrun.SIZE)
        self.uc.mem_write(0x40000000, RAM); self.os_table(avrun.got_slot())
        self.regs.update({int(k, 16): v for k, v in json.load(open('build/ram/regs.json')).items()})
        self.stub(0x4de376, lambda m: 0)
        def none(m): m.uc.mem_write(m.uc.reg_read(UC_ARM_REG_R1), struct.pack('<I', 0)); return 0
        self.stub(0x1ee38, none)
def frames(n):
    m, out = Real(), []
    for _ in range(n):
        io = []
        for f in (0x3f6990, 0x5ee9de):
            _, x = m.call(f, limit=6000000); io += x
            if m.fault: print('%x stopped:' % f, m.fault, file=sys.stderr)
        out.append([(a, v & 0xffffffff, pc) for k, a, s, v, pc in io if k == 'w'])
    return out, m
if __name__ == '__main__':
    import collections
    fr, m = frames(int(sys.argv[1]) if len(sys.argv) > 1 else 3); print('os calls', dict(m.calls))
    for n, w in enumerate(fr): print('frame', n, len(w), 'writes', dict(collections.Counter('%x' % (a >> 8) for a, _, _ in w)))
    live = json.load(open('build/ram/regs.json')); bad = {k: '%x>%x' % (v, m.regs[int(k, 16)]) for k, v in live.items() if m.regs.get(int(k, 16)) != v}; print('settings that differ from the camera afterwards:', bad)
    keys = {0xf3445538, 0xf3446538, 0xf344004c, 0xf3440048, 0xf344006c, 0xf3440044, 0xf3440064, 0xf34413a0, 0xf344503c}
    print(' '.join('%x=%x' % (a, v) for a, v, _ in fr[-1] if a in keys or a >> 8 == 0xf34400 or a >> 8 == 0xf3441 >> 0))
