#!/usr/bin/env python3
"""Questions about the instruction set, asked to the real chip: explore.py QUESTION... Each question is a set of small pixel programs, and the colour of their picture is the answer."""
import os, struct, sys
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__))]
import pixel
NOP, END = (0, 0), (0, 0x4000)
C0 = 200    # constants of our own start here, operand entries at E0
E0 = 100
R, A, V, C = 0, 2, 4, 8
OPS = dict(add=1, sum=2, mul=3, rcp=4, rsq=5, exp=7, log=8, mov=0xc, select=0xf, mova=0x11, max=0x1c, min=0x1d, cmp=0x1e)
FILE = {'r': R, 'a': A, 'v': V, 'c': C}


class Program:
    """Collects instructions, and the constants and operand entries they need. Operands are written as in 'c3.xyzw', '-r0.xxxx', '1' or 'v1.xyz1'."""
    constants, table = {}, []

    def __init__(self): self.code = []

    def operand(self, text):
        neg = text[0] == '-'; text = text.lstrip('-')
        if '.' not in text: text = 'r0.' + text * 4
        name, sel = text.split('.'); sel = sel if len(sel) == 4 else sel + sel[-1] * (4 - len(sel)); s = known = 0
        for i, k in enumerate(sel):
            if k in '0h1': known |= 2 if i == 3 else 1; s |= '0h1'.index(k) << 2 * i
            else: s |= 'xyzw'.index(k) << 2 * i
        n = int(name[1:]); return FILE[name[0]], n + (C0 if name[0] == 'c' else 0), s, known, neg

    def entry(self, value):
        if value not in self.table: self.table.append(value)
        return E0 + self.table.index(value)

    def op(self, op, to, a='0', b=None, wait=False, kind=None, lo=0, hi=0):
        op = OPS.get(op, op); name, mask = (to.split('.') + ['xyzw'])[:2]; m = sum(1 << 'xyzw'.index(k) for k in mask)
        fa, na, sa, ka, xa = self.operand(a); fb, nb, sb, kb, xb = self.operand(b) if b else (0, 0, 0xe4, 0, False)
        e = self.entry(m << 26 | sa << 13 | ka << 21 | xa << 25 | sb | kb << 8 | xb << 12)
        k = kind if kind is not None else {'r': 0, 'a': 4, 'v': 8}[name[0]]
        self.code.append((e | (na & 15) << 28 | nb << 12 | fb << 20 | lo, op << 20 | k << 16 | (0xff00 if op == 0x1e else int(name[1:]) << 8) | (fa >> 1) << 5 | (na >> 4 if fa == C else 0) | wait << 29 | hi)); return self

    def cmp(self, kind, a, b, mask='xyzw'): return self.op('cmp', 'r0.' + mask, a, b, kind=kind)
    def nops(self, n=3): self.code += [NOP] * n; return self
    def raw(self, lo, hi): self.code.append((lo, hi)); return self
    @classmethod
    def loads(cls, constants={}):
        """What the chip has to know for these programs, for Chip.pictures"""
        if E0 + len(cls.table) > 128: raise ValueError('too many operand entries')
        return {'constants': {C0 + k: v for k, v in constants.items()}, 'table': {E0 + k: v for k, v in enumerate(cls.table)}}

    def out(self, a, wait=False): self.op('mov', 'v1', a, wait=wait); self.code += [NOP, END]; return self


def ask(chip, programs, constants, at=(20, 10)):
    """The colour at one place for each program, as four numbers from 0 to 255, or None if the chip did not finish."""
    Program.constants = {C0 + k: tuple(map(float, v)) for k, v in constants.items()}; answers = []
    for i in range(0, len(programs), 40):
        table = {E0 + k: v for k, v in enumerate(Program.table)}
        if E0 + len(table) > 128: raise ValueError('too many operand entries')
        for p in chip.pictures([q.code for q in programs[i:i + 40]], constants=Program.constants, table=table):
            answers.append(p and [p[at[1] * 64 + at[0]] >> 8 * k & 255 for k in range(4)])
    return answers


def show(name, values, note=''): print('%-34s %s %s' % (name, ' '.join('%4d' % v for v in values) if values else 'DID NOT FINISH', note), flush=True)


def known(chip):
    """First of all: what is known has to come out"""
    k = {0: (.25, .5, .75, 1), 1: (.1, .2, .3, .4)}; P = Program; q = []
    q.append(('constant 64 128 191 255', P().out('c0.xyzw'))); q.append(('swizzle 255 191 128 64', P().out('c0.wzyx'))); q.append(('built in 0 128 255', P().op('mov', 'r0', 'r0.0h11').out('r0.xyzw')))
    q.append(('add 89 179 255 255', P().op('mov', 'r0', 'c0.xyzw').op('add', 'r0', 'r0.xyzw', 'c1.xyzw').out('r0.xyzw'))); q.append(('gradient', P().out('v1.xyzw')))
    q.append(('rcp of 4: 64', P().op('mov', 'r0', 'c2.xyzw').op('rcp', 'r1', 'r0.xxxx').nops().out('r1.xyzw')))
    for (n, _), v in zip(q, ask(chip, [p for _, p in q], k | {2: (4, 2, 1, .5)})): show(n, v)


def place(chip):
    """What v0 holds at the start"""
    k = {0: (1 / 64, 1 / 32, 1, 1), 1: (16, 16, 0, 0), 2: (0.5, .5, .5, .5)}; P = Program
    q = [('v0.xy / size', P().op('mul', 'r0', 'v0.xyzw', 'c0.xyzw').out('r0.xyzw')), ('fraction of v0.xy', P().op('mova', 'a0', 'v0.xyzw').op('add', 'r0', 'v0.xyzw', '-a0.xyzw').out('r0.xyzw'))]
    for at in ((0, 0), (20, 10), (63, 31)):
        for (n, _), v in zip(q, ask(chip, [p for _, p in q], k, at)): show('%s at %d,%d' % (n, *at), v)


def compare(chip):
    """All comparisons with a < b, a = b, a > b, and a negative number"""
    k = {0: (.25, .5, .75, -1), 1: (.5, .5, .5, 0)}; P = Program
    q = [P().op('mov', 'r0', 'c0.xyzw').cmp(n, 'r0.xyzw', 'c1.xyzw').op('select', 'r1', 'r0.1111', 'r0.0000').out('r1.xyzw') for n in range(16)]
    for n, v in enumerate(ask(chip, q, k)): show('comparison %d: < = > -' % n, v)


def latency(chip):
    """How many empty instructions a result needs"""
    k = {0: (.25, .5, .75, 1), 1: (4, 4, 4, 4), 2: (.5, .5, .5, .5)}; P = Program; q = []
    for op, want in (('rcp', 64), ('rsq', 128), ('exp', 16), ('log', 2)):
        for n in range(6):
            p = P().op('mov', 'r0', 'c1.xyzw').op('mov', 'r1', 'c2.xyzw').nops(4).op(op, 'r1', 'r0.xxxx' if op != 'exp' else '-r0.xxxx').nops(n)
            if op == 'log': p.op('mul', 'r1', 'r1.xyzw', 'c0.xxxx')
            q.append(('%s, %d empty' % (op, n), p.out('r1.xyzw')))
    for n in range(4): q.append(('v written, %d empty: 64' % n, P().op('mov', 'v1', 'c0.xxxx').nops(n).op('mov', 'r0', 'v1.xyzw').out('r0.xyzw')))
    for n in range(2): q.append(('mova, %d empty: 0' % n, P().op('mov', 'r0', 'c0.xyzw').op('mova', 'a0', 'r0.xyzw').nops(n).op('mov', 'r1', 'a0.xyzw').out('r1.xyzw')))
    for n in range(2): q.append(('select right away: 255 0 0 0', P().op('mov', 'r0', 'c0.xyzw').cmp(1, 'r0.xyzw', 'c2.xyzw').nops(n).op('select', 'r1', 'r0.1111', 'r0.0000').out('r1.xyzw')))
    for (n, _), v in zip(q, ask(chip, [p for _, p in q], k)): show(n, v)


def registers(chip):
    """r8 to r15, a0 to a3, and v registers over the kept ones"""
    k = {i: ((i + 1) / 32,) * 4 for i in range(16)}; P = Program; q = []
    for read in range(16):
        p = P()
        for i in range(16): p.op('mov', 'r%d' % i, 'c%d.xyzw' % i)
        q.append(('r%d: %d' % (read, (read + 1) * 255 / 32 + .5), p.out('r%d.xyzw' % read)))
    for read in range(4):
        p = P()
        for i in range(4): p.op('mov', 'a%d' % i, 'c%d.xyzw' % i)
        q.append(('a%d: %d' % (read, (read + 1) * 255 / 32 + .5), p.nops().out('a%d.xyzw' % read)))
    for (n, _), v in zip(q, ask(chip, [p for _, p in q], k)): show(n, v)


def together(chip):
    """Two constants, two v registers, or both from one"""
    k = {0: (.25, .5, .75, 1), 1: (.1, .2, .3, .4)}; P = Program
    q = [('c0 + c1: 89 179 255', P().op('add', 'r0', 'c0.xyzw', 'c1.xyzw').out('r0.xyzw')), ('c0 + c0.x: 128 191 255', P().op('add', 'r0', 'c0.xyzw', 'c0.xxxx').out('r0.xyzw')),
         ('v1 + v0 * 0', P().op('add', 'r0', 'v1.xyzw', '-v0.0000').out('r0.xyzw')), ('v1', P().out('v1.xyzw')), ('v1 + v1: twice', P().op('add', 'r0', 'v1.xyzw', 'v1.xyzw').out('r0.xyzw')), ('v1 + v1.y', P().op('add', 'r0', 'v1.xyzw', 'v1.yyyy').out('r0.xyzw')),
         ('v2', P().out('v2.xyzw')), ('v1 + v2', P().op('add', 'r0', 'v1.xyzw', 'v2.xyzw').out('r0.xyzw')), ('c0 in B: 64 128 191', P().op('add', 'r0', 'r0.0000', 'c0.xyzw').out('r0.xyzw'))]
    for (n, _), v in zip(q, ask(chip, [p for _, p in q], k)): show(n, v)


def numbers(chip):
    """How exact numbers are, and what comes out of infinity and nothing"""
    P = Program; q = []; k = {0: (0, 0, 0, 0), 1: (-1, 2, .25, -.25), 2: (.5, .5, .5, .5)}
    for n in range(10, 26):
        k[n] = (1 + 2.0 ** -n, 2.0 ** (n - 8), 1, 0); q.append(('1 + 2^-%d - 1, enlarged: 64' % n, P().op('mov', 'r0', 'c%d.xxxx' % n).op('add', 'r0', 'r0.xxxx', '-r0.1111').op('mul', 'r0', 'r0.xxxx', 'c%d.yyyy' % n).out('r0.xyzw')))
    for name, op, a in (('rcp of 0', 'rcp', 'c0.xxxx'), ('rsq of 0', 'rsq', 'c0.xxxx'), ('log of 0', 'log', 'c0.xxxx'), ('rsq of -1', 'rsq', 'c1.xxxx'), ('log of -1', 'log', 'c1.xxxx')):
        for sign in ('', '-'): q.append((name + ' ' + sign, P().op('mov', 'r0', a).op(op, 'r1', 'r0.xyzw').nops().out(sign + 'r1.xyzw')))
        q.append((name + ' * 0 + 1/4', P().op('mov', 'r0', a).op(op, 'r1', 'r0.xyzw').nops().op('mul', 'r1', 'r1.xyzw', 'c0.xyzw').op('add', 'r1', 'r1.xyzw', 'c1.zzzz').out('r1.xyzw')))
    q.append(('floor of -1 2 .25 -.25, /4 + 1/2', P().op('mov', 'r0', 'c1.xyzw').op('mova', 'a0', 'r0.xyzw').op('mov', 'r1', 'a0.xyzw').op('mul', 'r1', 'r1.xyzw', 'c1.zzzz').op('add', 'r1', 'r1.xyzw', 'c2.xyzw').out('r1.xyzw')))
    for (n, _), v in zip(q, ask(chip, [p for _, p in q], k)): show(n, v)


def unknown(chip):
    """Every operation that was never seen, with numbers whose results tell it apart. Shown as value = (colour / 255 - 1/2) * 8, 1/32 exact."""
    k = {0: (.3, -1.7, 2.6, .8), 1: (1.4, .6, -.5, 2.2), 2: (1 / 8,) * 4}; P = Program
    for op in [o for o in range(0x40) if o not in list(OPS.values()) + [0, 0x0e, 0x1a, 0x20, 0x24, 0x2a, 0x3d]] if len(sys.argv) < 3 else [int(x, 0) for x in sys.argv[2:]]:
        try: v, = ask(chip, [P().op('mov', 'r0', 'c0.xyzw').op('mov', 'r1', 'c1.xyzw').op('mov', 'r2', 'c2.xyzw').nops(1).op(op, 'r2', 'r0.xyzw', 'r1.xyzw').nops(6).op('mul', 'r2', 'r2.xyzw', 'c2.xyzw').op('add', 'r2', 'r2.xyzw', 'r0.hhhh').out('r2.xyzw')], k)
        except Exception as e: print('%02x: %r' % (op, e)); break
        print('%02x:' % op, ' '.join('%6.2f' % ((x / 255 - .5) * 8) for x in v) if v else 'DID NOT FINISH', flush=True)


if __name__ == '__main__':
    chip = pixel.Chip()
    for name in (sys.argv[1:2] if 'unknown' in sys.argv else sys.argv[1:]):
        print('==', name); Program.table.clear(); globals()[name](chip)
