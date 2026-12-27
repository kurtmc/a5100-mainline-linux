"""Follow each live view event through Sony's handler and the work it defers, on this computer. Prints the hardware writes and anything passed on further. Offline."""
import struct, sys
sys.path.insert(0, 'tools')
import avrun, live_call as L, live_events as E, live_irqs as q, real_frame
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
def follow(over, first, args=(), depth=6, m=None):
    """Returns the machine and a list of steps: (what ran, its register accesses, its OS calls). Jobs are run in the order they were queued."""
    m = m or L.machine(**over); jobs, calls, steps = [], [], []
    def hit(uc, a, s, d):
        n = avrun.SLOTS.get(a - avrun.OS & ~1, 'slot%d' % (a - avrun.OS & ~1)); r = [uc.reg_read(x) for x in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2)]
        if n == 'slot216': jobs.append(struct.unpack('<7I', bytes(uc.mem_read(r[1], 28))))
        calls.append((n, r, (uc.reg_read(UC_ARM_REG_LR) & ~1) - avrun.LINK))
    m.uc.hook_add(UC_HOOK_CODE, hit, begin=avrun.OS, end=avrun.OS + 0xffff)
    def run(name, f, *a): calls.clear(); m.fault = None; r, io = m.call(f, *a, limit=8000000); steps.append((name, io, list(calls), m.fault))
    run('handler %x' % first, first, *args)
    while jobs and len(steps) < depth:
        j = jobs.pop(0); at = m.alloc(64, struct.pack('<7I', *j)); run('job %x' % ((j[2] & ~1) - avrun.LINK), (j[0] & ~1) - avrun.LINK, at, j[5], j[6])
    return m, steps
if __name__ == '__main__':
    T = q.handlers(real_frame.RAM); only = [int(x) for x in sys.argv[1:]]
    for n, name, over in E.EVENTS:
        if only and n not in only: continue
        print('##', n, name)
        for what, io, calls, fault in follow(over, T[n][0], (T[n][1],))[1]:
            print('  %s: %d accesses %s' % (what, len(io), 'FAULT ' + fault if fault else '')); print('     ', ' '.join('%x=%x' % (a, v & 0xffffffff) if k == 'w' else 'wait%d' % v for k, a, z, v, pc in io if k != 'r')[:900]); print('      os:', ' '.join('%s(%x,%x)@%x' % (c, r[0], r[1], lr) for c, r, lr in calls if c not in ('slot392', 'slot400', 'alloc', 'slot468'))[:300])
