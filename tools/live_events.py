"""For each live view event: which operating system calls Sony's handler makes (task wake-ups and messages), from the snapshot of live_takeover.py. Offline."""
import collections, struct, sys
sys.path.insert(0, 'tools')
import avrun, live_call as L, live_irqs as q, real_frame
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3
EVENTS = [(36, 'line event 2', {'xf3000048': 1 << 26}), (36, 'line event 3', {'xf3000048': 1 << 27}), (67, 'bit 0', {'xf3030104': 1}), (67, 'bit 1', {'xf3030104': 2}), (68, 'bit 0', {'xf3030144': 1}), (68, 'bit 1', {'xf3030144': 2}),
          (72, 'bit 0', {'xf302042c': 1}), (72, 'bit 24', {'xf302042c': 1 << 24}), (72, 'bit 25', {'xf302042c': 1 << 25}), (73, 'bit 1', {'xf3040004': 2}), (73, 'bit 4', {'xf3040004': 16}),
          (136, 'front end 8', {'xfc01ff00': 8, 'xfc01f018': 1 << 26}), (136, 'front end 10', {'xfc01ff00': 10, 'xfc0a0020': 1}), (136, 'front end 12', {'xfc01ff00': 12, 'xfc080110': 1}), (136, 'front end 0', {'xfc01ff00': 0, 'xfc088904': 1}), (40, 'x', {}), (41, 'x', {}), (47, 'x', {})]
def trace(m):
    m.log = []; old = m.on_os
    def on_os(uc, address, size, data):
        n = avrun.SLOTS.get(address - avrun.OS & ~1, 'slot%d' % (address - avrun.OS)); m.log.append((n, [uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)], (uc.reg_read(UC_ARM_REG_LR) & ~1) - avrun.LINK)); old(uc, address, size, data)
    from unicorn import UC_HOOK_CODE
    m.uc.hook_add(UC_HOOK_CODE, lambda uc, a, s, d: m.log.append((avrun.SLOTS.get(a - avrun.OS & ~1, 'slot%d' % (a - avrun.OS)), [uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)], (uc.reg_read(UC_ARM_REG_LR) & ~1) - avrun.LINK)), begin=avrun.OS, end=avrun.OS + 0xffff)
    return m
if __name__ == '__main__':
    T = q.handlers(real_frame.RAM)
    for n, name, over in EVENTS:
        m = trace(L.machine(**over)); r, io = m.call(T[n][0], T[n][1], limit=4000000)
        deref = lambda p: '[%s]' % ' '.join('%x' % x for x in struct.unpack('<6I', bytes(m.uc.mem_read(p, 24)))) if avrun.STACK <= p < avrun.STACK + 0xffff0 or 0x40000000 <= p < 0x50000000 or avrun.HEAP <= p < avrun.HEAP + 0xfffff0 else '%x' % p
        print('%d %s: %s %s' % (n, name, ' '.join('%s(%s)@%x' % (k, ','.join(deref(x) for x in a[:3]), lr) for k, a, lr in m.log if k not in ('slot392', 'slot400', 'alloc', 'slot468')), 'FAULT ' + m.fault if m.fault else ''))
