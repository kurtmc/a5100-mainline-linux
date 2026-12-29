#!/usr/bin/env python3
"""The instruction set of the graphics chip SUGILITE: disassembler and simulator. Worked out from programs whose results are known; what is marked with ? has no proof yet.

An instruction is two words, low and high, and names an entry of the operand table.

low   0- 6  operand table entry (0-7: the number itself for "address = number")
     12-19  operand B: number of the register
     20-23  operand B: file, 0 temporary, 2 address register, 4 in/out register, 8 constant; bit 0: constant relative to an address register
     24-27  operand A, constants only: bit 0 relative to an address register, bits 1,2 its component, bit 3 which one (B: a1.x is all that was seen)
     28-31  operand A: number, low bits
      0-11  jumps: the target
high  0- 3  operand A, constants only: high bits of the number
      5- 7  operand A: file, 1 address register, 2 in/out register, 4 constant
      8-11  result register; if: 1, and 4 for the other half ("else"), which looks at the flags again
     12-15  flow without condition: 1 call, 2 return, 3 jump, 4 end, 5 return ? d end of an if
     16-19  file of the result: 0 temporary, 4 address register, 8 in/out register; comparisons: which one
     20-27  operation
     29     wait for the texture ?
     31     last write of an output ?

table 0- 7  selector of operand B, two bits for each component, x first
      8, 9  components xyz / component w of B are built-in numbers, and the selector picks 0, 1/2, 1 or ?
     12     B negative
     13-20  selector of operand A
     21,22  built-in numbers for A
     25     A negative
     26-29  components of the result that are written, x first
"""
import math

NAMES = {0x01: 'add', 0x02: 'sum', 0x03: 'mul', 0x04: 'rcp', 0x05: 'rsq', 0x07: 'exp', 0x08: 'log', 0x0c: 'mov', 0x0e: 'seta', 0x0f: 'select', 0x11: 'mova', 0x1a: 'adda', 0x1c: 'max', 0x1d: 'min', 0x1e: 'cmp', 0x20: 'tex', 0x24: 'jumpif', 0x2a: 'kill?', 0x3d: 'skipif'}
FLOW = {1: 'call', 2: 'ret', 3: 'jump', 4: 'end', 5: 'ret5', 6: 'set6', 13: 'endif'}
FILES = {0: 'r', 2: 'a', 4: 'v', 8: 'c', 9: 'c[a1.x]+'}
RESULTS = {0: 'r', 4: 'a', 8: 'v'}
COMPARE = {0: 'lt', 1: 'le', 2: 'gt', 3: 'ge', 4: 'eq', 5: 'ne'}
BUILT_IN = (0.0, 0.5, 1.0, None)


def bits(v, first, last): return v >> first & (1 << last - first + 1) - 1


def operand(lo, hi, table, which):
    """(file, number, selector, built-in mask, negative)"""
    if which == 'B': return FILES.get(bits(lo, 20, 23), 'file%x ' % bits(lo, 20, 23)), bits(lo, 12, 19), bits(table, 0, 7), bits(table, 8, 9), bits(table, 12, 12)
    file, number, relative = FILES.get(bits(hi, 5, 7) << 1, 'file%x ' % bits(hi, 5, 7)), bits(lo, 28, 31), bits(lo, 24, 27)
    if file == 'c':
        number |= bits(hi, 0, 3) << 4
        if relative: file = 'c[a%d.%s]+' % (relative >> 3, 'xyzw'[relative >> 1 & 3])
    return file, number, bits(table, 13, 20), bits(table, 21, 22), bits(table, 25, 25)


def condition(hi):
    """What the four flags have to be: True, False or None for either"""
    return [{0: False, 1: True}.get(bits(hi, 18 - 2 * i, 19 - 2 * i)) for i in range(4)]


def text(lo, hi, table):
    if (lo, hi) == (0, 0): return 'nop'
    op, flow = bits(hi, 20, 27), bits(hi, 12, 15)
    if op == 0: return '%s %x' % (FLOW.get(flow, 'flow%x' % flow), bits(lo, 0, 11)) if flow in (1, 3) else FLOW.get(flow, 'flow%x' % flow) + (' %x' % lo if lo else '')
    name = NAMES.get(op, 'op%02x' % op)
    if op in (0x24, 0x3d): return '%s %s %x (%x)' % ('unless' if op == 0x3d and hi >> 10 & 1 else 'skipif' if op == 0x3d else name, ' '.join('%s%s' % ('' if w else '!', c) for w, c in zip(condition(hi), 'xyzw') if w is not None), bits(lo, 0, 11), hi & 0xfff)
    if op == 0x0e: return 'seta a%x.%s, %x' % (bits(hi, 8, 11), ''.join(c for i, c in enumerate('xyzw') if hi >> 4 + i & 1), lo)
    def show(which):
        file, number, sel, built, neg = operand(lo, hi, table, which); s = ''
        for i in range(4):
            k = sel >> 2 * i & 3
            s += '0h1?'[k] if built & (2 if i == 3 else 1) else 'xyzw'[k]
        return '%s%s%x.%s' % ('-' if neg else '', file, number, s)
    mask = ''.join(c for i, c in enumerate('xyzw') if table >> 26 + i & 1)
    to = 'flags.' if op == 0x1e else RESULTS.get(bits(hi, 16, 19), 'file%x ' % bits(hi, 16, 19)) + '%x.' % bits(hi, 8, 11)
    if op == 0x1e: name += ' ' + COMPARE.get(bits(hi, 16, 19), '.%x' % bits(hi, 16, 19))
    return '%s %s%s, %s%s%s' % (name, to, mask, show('A'), ', %d' % bits(lo, 12, 19) if op == 0x1a else ', ' + show('B') if op in (0x01, 0x03, 0x0f, 0x1c, 0x1d, 0x1e) else '', ' sync%x' % bits(hi, 28, 31) if hi >> 28 else '')


class Run:
    """Runs a program with what is known. Registers are lists of four numbers. The meanings that a test has to decide between are attributes."""
    compare = {0: lambda p, q: p < q, 1: lambda p, q: p <= q, 2: lambda p, q: p > q, 3: lambda p, q: p >= q, 4: lambda p, q: p == q, 5: lambda p, q: p != q}
    select = staticmethod(lambda flag, p, q: p if flag else q)
    enter = staticmethod(lambda wanted: not wanted)     # an "if" jumps over its block when its condition holds

    def __init__(self, code, table, constants, inout=None, texture=None):
        self.code, self.table, self.texture = code, table, texture
        self.files = {'r': {}, 'a': {}, 'v': {k: list(x) for k, x in (inout or {}).items()}, 'c': constants}; self.v = self.files['v']; self.flags = [False] * 4; self.steps = 0

    def value(self, lo, hi, table, which):
        file, number, sel, built, neg = operand(lo, hi, table, which)
        if '[' in file: number += int(self.files['a'].get(int(file[3]), [0.0] * 4)['xyzw'.index(file[5])])
        source = self.files[file[0]].get(number, [0.0] * 4); out = []
        for i in range(4):
            k = sel >> 2 * i & 3
            out.append(BUILT_IN[k] if built & (2 if i == 3 else 1) else source[k])
        return [-x for x in out] if neg else out

    def holds(self, hi): return all(w is None or w == f for w, f in zip(condition(hi), self.flags))

    def go(self, at):
        back = []
        while True:
            self.steps += 1
            if self.steps > 5000: raise RuntimeError('does not end')
            lo, hi = self.code.get(at, (0, 0)); op, flow, table = bits(hi, 20, 27), bits(hi, 12, 15), self.table.get(lo & 0x7f, 0); at += 1
            if op == 0:
                if flow == 1: back.append(at); at = bits(lo, 0, 11)
                elif flow == 2: at = back.pop()
                elif flow == 3: at = bits(lo, 0, 11)
                elif flow == 4: return self
                elif flow != 13 and (lo, hi) != (0, 0): raise NotImplementedError(text(lo, hi, table))
                continue
            if op == 0x24:
                if self.holds(hi): at = bits(lo, 0, 11)
                continue
            if op == 0x3d:
                if self.enter(self.holds(hi)) == (hi >> 10 & 1): at = bits(lo, 0, 11)
                continue
            n = bits(hi, 8, 11)
            if op == 0x0e:
                old = self.files['a'].get(n, [0.0] * 4); self.files['a'][n] = [float(lo) if hi >> 4 + i & 1 else old[i] for i in range(4)]; continue
            a, b = self.value(lo, hi, table, 'A'), self.value(lo, hi, table, 'B') if op != 0x1a else [float(bits(lo, 12, 19))] * 4
            if op == 0x1e:
                f = self.compare.get(bits(hi, 16, 19))
                if f is None: raise NotImplementedError('comparison %x' % bits(hi, 16, 19))
                self.flags = [f(p, q) for p, q in zip(a, b)]; continue
            if op in (0x01, 0x1a): x = [p + q for p, q in zip(a, b)]
            elif op == 0x02: x = [sum(a)] * 4
            elif op == 0x03: x = [p * q for p, q in zip(a, b)]
            elif op == 0x04: x = [1 / a[0] if a[0] else math.inf] * 4
            elif op == 0x05: x = [abs(a[0]) ** -.5 if a[0] else math.inf] * 4
            elif op == 0x07: x = [2 ** min(a[0], 127)] * 4
            elif op == 0x08: x = [math.log2(a[0]) if a[0] > 0 else -math.inf] * 4
            elif op == 0x0c: x = a
            elif op == 0x0f: x = [self.select(f, p, q) for f, p, q in zip(self.flags, a, b)]
            elif op == 0x11: x = [math.floor(p) for p in a]
            elif op == 0x1c: x = [max(p, q) for p, q in zip(a, b)]
            elif op == 0x1d: x = [min(p, q) for p, q in zip(a, b)]
            elif op == 0x20: self.v[n] = list(self.texture(a)); continue
            else: raise NotImplementedError(text(lo, hi, table))
            file = self.files[RESULTS[bits(hi, 16, 19)]]; old = file.get(n, [0.0] * 4)
            file[n] = [x[i] if table >> 26 + i & 1 else old[i] for i in range(4)]
