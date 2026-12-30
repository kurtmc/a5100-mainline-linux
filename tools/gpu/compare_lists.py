#!/usr/bin/env python3
"""What a change of the Mesa driver tells the chip that it was not told before: compare_lists.py OLD NEW [SCENE...]

OLD and NEW are builds of Mesa for this computer (folders with src/ in them). Both draw the scenes of es2test on the
software chip, and every job is kept (SUG_SHIM_RECORD). Printed are the registers that only one side writes, the values
of a register that only NEW writes, pairs of registers that only NEW writes one after the other inside of a draw, and
the kinds, settings and sizes of fills and copies, and forms of instructions. Addresses count as the word "place". With FILES=old.record:new.record,..
recordings that are there already are compared."""
import collections, concurrent.futures as cf, os, re, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [HERE, HERE + '/..']
import es2test, isa
from gpu import registers
from replay import records
BASE, ROOM = 0x50000000, 24 << 20
FREE = {0x451, 0x452, 0x453, 0x454, 0x459, 0x461}     # numbers of the program: constants, instructions, operands. Compared apart


def place(reg, v):
    """Registers with an address, by what docs/graphics-chip.md says"""
    unit = (reg - 0x581) % 11 == 8 and 0x581 <= reg < 0x5dd
    a = v << 4 if reg in (0x111, 0x112, 0x116) else v << 3 if unit else v if reg == 0x203 or 0x216 <= reg <= 0x222 else 0
    return BASE <= a < BASE + ROOM


class Side:
    def __init__(self):
        self.values, self.pairs, self.jobs, self.words = (collections.defaultdict(set) for _ in range(4)); self.scenes = {}; self.forms = collections.defaultdict(set)

    def add(self, scene, data):
        memory, before, kinds, flat = bytearray(ROOM), None, [], []
        for kind, at, size, d in records(data):
            if kind == 1: memory[at:at + size] = d
            if kind != 2: continue
            w = struct.unpack('<8I', d[:32]); kinds.append('fill copy draw'.split()[at])
            if at == 0: self.jobs['fill settings %x, value over 16 bits %d' % (w[3], w[2] > 0xffff)].add(scene)
            if at == 1: self.jobs['copy settings %x' % w[4]].add(scene); self.jobs['copy of %d lines' % (w[2] >> 16)].add(scene); self.jobs['copy with a width of %d' % (w[2] & 0xffff)].add(scene)
            if at != 2: continue
            flat.append('list'); self.walk(memory, w[0] - BASE, w[1], flat, scene)
        self.scenes[scene] = kinds, flat

    def walk(self, memory, at, count, flat, scene):
        last = None; code = []
        for reg, bits, values in registers(bytes(memory[at:at + 8 * count])):
            if reg is None: self.walk(memory, values[1] - BASE, values[0], flat, scene); last = 'link'; continue
            for i, v in enumerate(values):
                r = reg + (i if bits & 7 == 6 else min(i, 1) if bits & 7 == 7 else 0)
                x = 'place' if place(r, v) else v
                if r == 0x459: code.append(v)
                (self.words if r in FREE else self.values)[r].add(x)
                if r not in FREE: flat.append((r, x))
                if last != r and r not in FREE: self.pairs[last, r].add(scene); last = r
        for lo, hi in zip(code[::2], code[1::2]):       # operation, control, where from and where to; not the numbers of registers and constants
            op = hi >> 20 & 255
            self.forms['%s control %x, from files %x and %x to %x, relative %x, waits %d, last %d' % (isa.NAMES.get(op, '%02x' % op), hi >> 12 & 15, hi >> 5 & 7, lo >> 20 & 15, hi >> 16 & 15, lo >> 24 & 15, hi >> 29 & 1, hi >> 31)].add(scene)


def name(r): return r if isinstance(r, str) else 'start' if r is None else '0x%03x' % r


def main(old, new, scenes):
    sides = Side(), Side(); out = es2test.OUT + '/lists'; os.makedirs(out, exist_ok=True)
    if os.environ.get('FILES'):
        for n, two in enumerate(os.environ['FILES'].split(',')):
            for side, f in zip(sides, two.split(':')): side.add(str(n), open(f, 'rb').read())
    else:
        for k, (side, build) in enumerate(zip(sides, (old, new))):
            es2test.M = os.path.abspath(build) + '/src'; vendor = '%s/vendor%d.json' % (out, k)
            open(vendor, 'w').write('{"file_format_version":"1.0.0","ICD":{"library_path":"%s/egl/libEGL_mesa.so.0"}}' % es2test.M)
            def one(s):
                f = '%s/%s.%d' % (out, s, k)
                if os.path.exists(f): os.unlink(f)
                es2test.run(True, s, {'SUG_SHIM_RECORD': f, 'SUG_SHIM_BASE': hex(BASE), '__EGL_VENDOR_LIBRARY_FILENAMES': vendor}); return s, open(f, 'rb').read()
            with cf.ThreadPoolExecutor(6) as pool:
                for s, d in pool.map(one, scenes): side.add(s, d)
    a, b = sides
    print('%d scenes; registers written: %d by the old side, %d by the new one' % (len(b.scenes), len(a.values.keys() | a.words.keys()), len(b.values.keys() | b.words.keys())))
    for text, x, y in ('only by the new one', b, a), ('only by the old one', a, b):
        print('registers written %s:' % text, ' '.join(name(r) for r in sorted((x.values.keys() | x.words.keys()) - (y.values.keys() | y.words.keys()))) or 'none')
    print('values written only by the new one:'); some = False
    for r in sorted(b.values):
        more = b.values[r] - a.values[r]
        if more: some = True; print('  %s: %s' % (name(r), ' '.join(v if v == 'place' else '%x' % v for v in sorted(more, key=str)[:16])), '... %d' % len(more) if len(more) > 16 else '')
    if not some: print('  none')
    print('neighbours only with the new one:', ', '.join('%s after %s (%s)' % (name(q), name(p), ' '.join(sorted(b.pairs[p, q])[:3])) for p, q in sorted(b.pairs.keys() - a.pairs.keys(), key=str)) or 'none')
    print('fills and copies only with the new one:', ', '.join('%s (%s)' % (j, ' '.join(sorted(b.jobs[j])[:3])) for j in sorted(b.jobs.keys() - a.jobs.keys())) or 'none')
    print('forms of instructions only with the new one:', ', '.join('%s (%s)' % (f, ' '.join(sorted(b.forms[f])[:3])) for f in sorted(b.forms.keys() - a.forms.keys())) or 'none', '(of %d)' % len(b.forms))
    order = [s for s in b.scenes if a.scenes.get(s, (0, 0))[0] != b.scenes[s][0]]; print('scenes with other fills, copies and draws, or in another order: %d of %d' % (len(order), len(b.scenes)))
    for s in order: print('  %s: %s | %s' % (s, ' '.join(a.scenes.get(s, ([], []))[0]), ' '.join(b.scenes[s][0])))
    same = [s for s in b.scenes if a.scenes.get(s, (0, 0))[1] == b.scenes[s][1]]; print('scenes with the same registers, values and order in every list, apart from the programs themselves: %d of %d' % (len(same), len(b.scenes)))
    for s in b.scenes:
        if s in same: continue
        x, y = a.scenes.get(s, ([], []))[1], b.scenes[s][1]; i = next((i for i, (p, q) in enumerate(zip(x, y)) if p != q), min(len(x), len(y)))
        show = lambda l: ' '.join('list' if e == 'list' else name(e[0]) + '=' + (e[1] if e[1] == 'place' else '%x' % e[1]) for e in l[max(i - 1, 0):i + 4])
        print('  %s: %d and %d writes, first other one %d: %s | %s' % (s, len(x), len(y), i, show(x), show(y)))


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2], sys.argv[3:] or re.findall(r'SCENE\((\w+)\)', open(HERE + '/es2test.c').read().split('scenes[] = {')[1]))
