"""List the hardware registers Sony's camera program itself reads and writes, from its code: every "load block address, then load or store" pair.
reg_uses.py FIRST LAST [--reads]   (hex addresses; --reads prints only the addresses Sony reads, one line, for sampling)"""
import collections, glob, struct, sys
import capstone
from capstone.arm import ARM_OP_MEM, ARM_OP_REG, ARM_REG_PC
SIZE = {'ldr': 4, 'str': 4, 'ldrh': 2, 'strh': 2, 'ldrb': 1, 'strb': 1}
def uses(first, last):
    d = open(glob.glob('vendor/sony-fw/out/firmware.tar_unpacked/0700_part_image/dev/nflasha3_unpacked_unpacked/av-cam.bin')[0], 'rb').read()
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB); md.detail = True; out = collections.defaultdict(lambda: {'r': set(), 'w': set()})
    want = {o for o in range(0, len(d) - 3, 4) if first & ~0xfff <= struct.unpack_from('<I', d, o)[0] <= last}
    for pos in range(0, len(d) - 4, 2):
        h = struct.unpack_from('<H', d, pos)[0]
        if h >> 11 == 9: lit = (pos + 4 & ~3) + (h & 255) * 4
        elif h == 0xf8df: lit = (pos + 4 & ~3) + (struct.unpack_from('<H', d, pos + 2)[0] & 0xfff)
        else: continue
        if lit not in want: continue
        base = struct.unpack_from('<I', d, lit)[0]; reg = None
        for n, i in enumerate(md.disasm(d[pos:pos + 48], pos)):
            ops = i.operands
            if n == 0: reg = ops[0].reg; continue
            name = i.mnemonic.split('.')[0]
            if name in SIZE and len(ops) == 2 and ops[1].type == ARM_OP_MEM and ops[1].mem.base == reg and not ops[1].mem.index and not i.writeback:
                a = base + ops[1].mem.disp
                if first <= a <= last: out[a]['r' if name[0] == 'l' else 'w'].add((i.address, SIZE[name]))
            if name in ('bx', 'b', 'bl', 'blx', 'pop') or (ops and ops[0].type == ARM_OP_REG and ops[0].reg == reg and name[:3] not in ('str', 'cmp')): break
    return out
if __name__ == '__main__':
    u = uses(int(sys.argv[1], 16), int(sys.argv[2], 16))
    if '--reads' in sys.argv: print(' '.join('%x' % a for a in sorted(u) if u[a]['r'])); sys.exit()
    for a in sorted(u): print('%x  read at %s  written at %s' % (a, ' '.join('%x' % p for p, _ in sorted(u[a]['r'])[:4]) or '-', ' '.join('%x' % p for p, _ in sorted(u[a]['w'])[:4]) or '-'))
