#!/usr/bin/env python3
"""The instruction set of the graphics chip SUGILITE: disassembler and simulator. Worked out from programs whose results are known; what is marked with ? has no proof yet.

An instruction is two words, low and high, and names an entry of the operand table.

low   0- 6  operand table entry
     12-19  operand B: number of a temporary, an in/out register or a constant
     20-23  operand B: 0 temporary, 4 in/out register, 8 constant, 2 or 3 constant from an address register on ?
     24-27  operand A, constants only: 0 the number is complete, otherwise an address register is added ?
     28-31  operand A: number, low bits
      0-11  jumps: the target
high  0- 3  operand A, constants only: high bits of the number
      6     operand A is an in/out register
      7     operand A is a constant
      8-11  result register
     12-15  flow without condition: 1 call, 2 return, 3 jump, 4 end, 5 return ? d end of an if ?
     19     the result goes to an in/out register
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

NAMES = {0x01: 'add', 0x02: 'sum', 0x03: 'mul', 0x04: 'rcp', 0x05: 'rsq', 0x07: 'exp', 0x08: 'log', 0x0c: 'mov', 0x0e: 'mova', 0x0f: 'mad', 0x1c: 'max', 0x1d: 'min', 0x1e: 'cmp', 0x20: 'tex', 0x24: 'jumpif', 0x3d: 'if'}
FLOW = {1: 'call', 2: 'ret', 3: 'jump', 4: 'end', 5: 'ret5', 6: 'set6', 13: 'endif'}
BUILT_IN = (0.0, 0.5, 1.0, None)


def bits(v, first, last): return v >> first & (1 << last - first + 1) - 1


def operand(lo, hi, table, which):
    """(file, number, selector, built-in mask, negative)"""
    if which == 'B':
        file = {0: 'r', 4: 'v', 8: 'c'}.get(bits(lo, 20, 23), 'c[a%d]+' % bits(lo, 20, 23)); number = bits(lo, 12, 19)
        return file, number, bits(table, 0, 7), bits(table, 8, 9), bits(table, 12, 12)
    file = 'c' if hi >> 7 & 1 else 'v' if hi >> 6 & 1 else 'r'; number = bits(lo, 28, 31)
    if file == 'c':
        if bits(lo, 24, 27): file = 'c[a%d]+' % bits(lo, 24, 27)
        else: number |= bits(hi, 0, 3) << 4
    return file, number, bits(table, 13, 20), bits(table, 21, 22), bits(table, 25, 25)


def text(lo, hi, table):
    if (lo, hi) == (0, 0): return 'nop'
    op, flow = bits(hi, 20, 27), bits(hi, 12, 15)
    if op == 0: return '%s %x' % (FLOW.get(flow, 'flow%x' % flow), bits(lo, 0, 11)) if flow in (1, 3) else FLOW.get(flow, 'flow%x' % flow) + (' %x' % lo if lo else '')
    name = NAMES.get(op, 'op%02x' % op)
    if op in (0x24, 0x3d): return '%s %s %x (%x)' % (name, ''.join({1: c, 0: '!' + c, 2: '', 3: '?' + c}[bits(hi, 18 - 2 * i, 19 - 2 * i)] for i, c in enumerate('xyzw')), bits(lo, 0, 11), hi & 0xfff)
    if op == 0x0e: return 'mova %x (%04x) %x' % (lo, hi & 0xffff, bits(hi, 16, 19))
    def show(which):
        file, number, sel, built, neg = operand(lo, hi, table, which); s = ''
        for i in range(4):
            k = sel >> 2 * i & 3
            s += '0h1?'[k] if built & (2 if i == 3 else 1) else 'xyzw'[k]
        return '%s%s%x.%s' % ('-' if neg else '', file, number, s)
    mask = ''.join(c for i, c in enumerate('xyzw') if table >> 26 + i & 1)
    two = op in (0x01, 0x03, 0x0f, 0x1c, 0x1d, 0x1e)
    rest = bits(hi, 28, 31); extra = (' sync%x' % rest if rest else '') + (' .%x %02x' % (bits(hi, 16, 18), bits(hi, 8, 15)) if op == 0x1e else ' .%x' % bits(hi, 16, 18) if bits(hi, 16, 18) else '')
    return '%s %s%x.%s, %s%s%s' % (name, 'v' if hi >> 19 & 1 else 'r', bits(hi, 8, 11), mask, show('A'), ', ' + show('B') if two else '', extra)


class Run:
    """Runs a program with what is known. Registers are lists of four numbers."""
    def __init__(self, code, table, constants, inout=None, texture=None):
        self.code, self.table, self.c, self.texture = code, table, constants, texture
        self.v = {k: list(x) for k, x in (inout or {}).items()}; self.r = {}; self.flags = [False] * 4; self.a = 0; self.steps = 0

    def value(self, lo, hi, table, which):
        file, number, sel, built, neg = operand(lo, hi, table, which)
        if file == 'r': source = self.r.get(number, [0.0] * 4)
        elif file == 'v': source = self.v.get(number, [0.0] * 4)
        elif file == 'c': source = self.c.get(number, (0.0,) * 4)
        else: source = self.c.get(self.a + number, (0.0,) * 4)
        out = []
        for i in range(4):
            k = sel >> 2 * i & 3
            out.append(BUILT_IN[k] if built & (2 if i == 3 else 1) else source[k])
        return [-x for x in out] if neg else out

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
                elif (lo, hi) != (0, 0): raise NotImplementedError(text(lo, hi, table))
                continue
            if op == 0x24:
                want = [bits(hi, 18 - 2 * i, 19 - 2 * i) for i in range(4)]
                if all(w == 2 or self.flags[i] == (w == 1) for i, w in enumerate(want)): at = bits(lo, 0, 11)
                continue
            if op == 0x0e: self.a = lo; continue
            a, b, n = self.value(lo, hi, table, 'A'), self.value(lo, hi, table, 'B'), bits(hi, 8, 11)
            if op == 0x1e:
                if bits(hi, 16, 18) != 4: raise NotImplementedError('comparison %x' % bits(hi, 16, 18))
                self.flags = [x == y for x, y in zip(a, b)]; continue
            if op == 0x01: x = [p + q for p, q in zip(a, b)]
            elif op == 0x02: x = [sum(a)] * 4
            elif op == 0x03: x = [p * q for p, q in zip(a, b)]
            elif op == 0x0c: x = a
            elif op == 0x1c: x = [max(p, q) for p, q in zip(a, b)]
            elif op == 0x1d: x = [min(p, q) for p, q in zip(a, b)]
            elif op == 0x20: x = list(self.texture(a)); self.v[n] = x; continue
            else: raise NotImplementedError(text(lo, hi, table))
            file = self.v if hi >> 19 & 1 else self.r; old = file.get(n, [0.0] * 4)
            file[n] = [x[i] if table >> 26 + i & 1 else old[i] for i in range(4)]
