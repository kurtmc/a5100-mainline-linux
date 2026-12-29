#!/usr/bin/env python3
"""What does each step of a script change? compare.py FILE: the first mark is the base, for the others the registers that differ from it. Constants are c0, c1 ..., with the names from the library where known."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)) + '/..')
from gpu import registers
from show import records

BASE = int(os.environ.get('CHIP', '0x60000000'), 0)


def state(memory, address, entries, into):
    """Applies a list, and those it links to, to a dictionary of registers."""
    for reg, low, v in registers(memory[address - BASE:address - BASE + 8 * entries]):
        if reg is None: state(memory, v[1], v[0], into); continue
        if reg == 0x450 and len(v) == 5: into['c%x' % v[0]] = v[1:]
        elif reg == 0x450: into['at'] = v[0]
        elif reg in (0x451, 0x452, 0x453): into.setdefault('part', {})[reg] = v[0]
        elif reg == 0x454: into['c%x' % into['at']] = tuple(into['part'].get(r, 0) for r in (0x451, 0x452, 0x453)) + (v[0],)
        elif reg == 0x458:
            into['code at'] = v[0]
            for x in v[1:]: into.setdefault('half', []).append(x)
        elif reg == 0x459:
            for x in v: into.setdefault('half', []).append(x)
        elif reg == 0x460: into['table at'] = v[0]; [table(into, x) for x in v[1:]]
        elif reg == 0x461: [table(into, x) for x in v]
        else:
            for k, x in enumerate(v): into[reg + k] = x
        half = into.get('half', [])
        while len(half) > 1: into['i%03x' % into['code at']] = (half.pop(0), half.pop(0)); into['code at'] += 1


def table(into, x):
    into['t%02x' % into['table at']] = x; into['table at'] += 1


def steps(path):
    """Yields (name, registers, other jobs) for each mark. The registers stay from one step to the next, as in the chip."""
    now, other = {}, []
    for kind, address, entries, data in records(path):
        if kind == 1: state(data, address, entries, now)
        elif kind == 100: yield data.split(b'\0')[0].decode().strip(), dict(now), other; other = []
        else: other.append((kind, struct.unpack('<14I', data)))


if __name__ == '__main__':
    skip = ('half', 'part', 'at', 'code at', 'table at', 0x116, 0x216, 0x217)
    show = lambda k: '%03x' % k if isinstance(k, int) else k
    value = lambda v: '-' if v is None else '%08x' % v if isinstance(v, int) else ' '.join('%08x' % x for x in v)
    first = None
    for name, regs, other in steps(sys.argv[1]):
        if first is None: first = regs; print('base:', name, len(regs), 'registers'); continue
        print('--', name)
        for k in sorted(set(regs) | set(first), key=str):
            if k not in skip and regs.get(k) != first.get(k): print('   %s  %s -> %s' % (show(k), value(first.get(k)), value(regs.get(k))))
