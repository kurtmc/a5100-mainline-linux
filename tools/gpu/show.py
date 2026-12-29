#!/usr/bin/env python3
"""Show what a tracer recorded: show.py FILE [NUMBER] [raw]. Each write as register, header bits and values."""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)) + '/..')
from gpu import registers


def records(path):
    """Yields (kind, address, entries, memory or numbers)"""
    d = open(path, 'rb').read(); at = 0
    while at < len(d):
        _, kind, address, entries, size = struct.unpack_from('<5I', d, at); at += 20
        yield kind, address, entries, d[at:at + size]; at += size


if __name__ == '__main__':
    base = int(os.environ.get('CHIP', '0x60000000'), 0)
    for i, (kind, address, entries, data) in enumerate(records(sys.argv[1])):
        if len(sys.argv) > 2 and i != int(sys.argv[2]): continue
        print('== %d kind %d, address %x, %d entries' % (i, kind, address, entries))
        if kind != 1: print(' '.join('%x' % x for x in struct.unpack('<14I', data))); continue
        part = data[address - base:address - base + 8 * entries]
        if 'raw' in sys.argv:
            for k in range(0, len(part), 32): print('%04x ' % (k // 8), ' '.join('%08x' % x for x in struct.unpack_from('<%dI' % (min(32, len(part) - k) // 4), part, k)))
            continue
        for reg, bits, values in registers(part):
            if reg is None: print('link %x, %d entries' % (values[1], values[0])); continue
            print('%03x%s %s%s' % (reg, '' if bits == 0xf000 else '/%04x' % bits, ' '.join('%08x' % v for v in values[:12]), ' ... %d' % len(values) if len(values) > 12 else ''))
