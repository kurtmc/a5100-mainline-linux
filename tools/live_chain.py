"""The work of Sony's live view task for one picture, run offline on the snapshot (live_call.py) with the units idle, as they are 20 to 35 ms after the frame pulse in the live samples.
live_chain.py            print how many writes each of four pictures in a row makes and which of the common ones differ
live_chain.py header     write mainline/initramfs/chain.h
Sony's 9738 calls STEPS in this order for each picture; 8738 hands parts of its work to other processor cores as jobs. The job WRITER sets up and starts the engine at f388xxxx, which takes the picture from the capture chain and writes it to memory."""
import struct, sys; sys.path.insert(0, 'tools')
import avrun, live_call as L, live_irqs as q, live_owner as o, real_frame, unicorn
from unicorn.arm_const import UC_ARM_REG_R1, UC_ARM_REG_SP
OBJ, STEPS, JOB, WRITER = 0x43ebc288, (0x2dafbc, 0x2d8440, 0x8738, 0x2d8bc8, 0x2d8dc4), 0x597e34, 0x2d8fb4
WRITER_TO, RAW = 0xf38812a0, (0x14a28800, 0x14cd9000)  # where the engine writes the picture: one of two buffers, counted from 0x80000000
IDLE = {0xf3000410: 0, 0xf3020610: 0, 0xf3002404: 0, 0xf3020284: 0, 0xf3002400: 0x802, 0xf3020280: 2, 0xf3120038: 0x101, 0xf3000038: 0x101, 0xf3120410: 0, 0xf3120310: 0}
IDLE.update({0xf3000010 | u << 8: 0 for u in (8, 9, 10, 11, 12, 13)}); IDLE.update({0xf3002480: 2, 0xf3002280: 2})
DONE = ((36, {0xf3000048: 0x4000000}), (36, {0xf3000048: 0x8000000}), (72, {0xf302042c: 0x2000000}), (72, {0xf302042c: 0x1000000}), (72, {0xf302042c: 1}), (40, {0xf3881000: 0x10}))  # interrupts at the end of a picture: they release the transfers
def pictures(n, fill=None):
    """fill: overwrite the unused stack with this byte at every function entry. Sony's code writes some fields that it never set, so their values are whatever an earlier function left on the stack."""
    m = L.machine(); lists = open(L.t.OUT + '/lists-96.mem', 'rb').read(); m.uc.mem_map(0x96100000, len(lists)); m.uc.mem_write(0x96100000, lists); jobs = []; out = []; handler = q.handlers(real_frame.RAM)
    def entry(uc, a, size, _):
        h, h2 = struct.unpack('<2H', uc.mem_read(a, 4))
        if h & 0xff00 == 0xb500 or h == 0xe92d and h2 & 0x4000: uc.mem_write(uc.reg_read(UC_ARM_REG_SP) - 0x800, bytes([fill]) * 0x800)
    if fill is not None: m.uc.hook_add(unicorn.UC_HOOK_BLOCK, entry)
    m.uc.hook_add(unicorn.UC_HOOK_CODE, lambda uc, a, size, _: jobs.append(uc.reg_read(UC_ARM_REG_R1)), begin=o.LINK + JOB, end=o.LINK + JOB + 1)
    for _ in range(n):
        for line, status in DONE:
            m.regs.update(status); m.call(*handler[line][:2], limit=3000000); m.regs.update({a: 0 for a in status})
            if m.fault: raise SystemExit('fault in interrupt %d: %s' % (line, m.fault))
        m.regs.update(IDLE); io = []
        for f in STEPS:
            todo = [f]
            while todo:
                g = todo.pop(0)
                jobs.clear(); r, x = m.call(g, OBJ, limit=30000000); io += [(g, k, a, v & 0xffffffff) for k, a, z, v, pc in x]
                if m.fault: raise SystemExit('fault in %x: %s' % (g, m.fault))
                todo += [(j & ~1) - o.LINK for j in jobs]
        out.append(io)
    return out
def writes(io): return [(f, a, v) for f, k, a, v in io if k == 'w']
if __name__ == '__main__':
    p = [writes(x) for x in pictures(4)]
    LINK_BITS = {0xf3120038, 0xf3000038, 0xf3100038}  # depend on the half of the picture: written by picture.h
    # the output unit's tables are written for the first picture only, so compare by register: the last value each picture leaves behind
    last = [{a: v for _, a, v in x} for x in p]; swap = sorted(a for a in last[1] if len({x.get(a) for x in last[1:]}) > 1 or last[0][a] != last[1][a])
    if len(sys.argv) < 2: print('writes', [len(x) for x in p], '| registers that change from picture to picture:', {'%x' % a: ['%x' % x[a] for x in last] for a in swap}); sys.exit()
    if len(swap) != 2 or any(last[0][a] != last[2][a] for a in swap) or last[0][swap[0]] != last[1][swap[1]]: raise SystemExit('expected two addresses that swap')
    junk = {x[1] for f in (0, 0xa5, 0x5a) for x, y in zip(p[0], writes(pictures(1, f)[0])) if x != y}  # values that Sony's code never set: leave those registers as they are
    writer = [(a, v) for f, a, v in p[0] if f == WRITER]
    if {a for a, _ in writer} & junk or dict(writer)[WRITER_TO] not in RAW: raise SystemExit('the writer is not as expected')
    setup = [(a, v) for f, a, v in p[0] if f not in (WRITER, STEPS[-1]) and a not in junk]; go = [(a, v) for f, a, v in p[0] if f == STEPS[-1] and a not in LINK_BITS | junk]
    if [a for f, a, v in p[0] if f == STEPS[-1]][:3] != [0xf3120038, 0xf3000038, 0xf3100038]: raise SystemExit('the chain start does not begin with the link bits')
    table = lambda name, rows: 'static const unsigned int %s[][2] = {\n%s\n};\n' % (name, '\n'.join('\t' + ' '.join('{ 0x%08x, 0x%x },' % r for r in rows[i:i + 6]) for i in range(0, len(rows), 6)))
    open('mainline/initramfs/chain.h', 'w').write('#pragma once\n/* Made by tools/live_chain.py: every register write of Sony\'s live view task for one picture, in its order. chain_setup prepares the units, chain_writer sets up and starts the engine that writes the picture to memory, chain_go starts the units and must follow the link bits (picture.h).\n * Left out, because Sony writes whatever is on the stack there: ' + ' '.join('%08x' % a for a in sorted(junk)) + '.\n * chain_swap: registers that hold the address of one of two buffers, and what to exclusive-or for the other one. Sony swaps them for every picture: two in the chip, and the buffer in memory (counted from 0x80000000). */\n'
        + table('chain_setup', setup) + table('chain_writer', writer) + table('chain_go', go) + table('chain_swap', [(a, last[0][a] ^ last[1][a]) for a in swap] + [(WRITER_TO, RAW[0] ^ RAW[1])]))
    print('chain.h: %d, %d and %d writes, swapped: %s' % (len(setup), len(writer), len(go), ' '.join('%x' % a for a in swap)))
