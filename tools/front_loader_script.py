"""Talk to the power chip exactly as Sony's boot loader does (boot5.bin 142c6 pins, 14f94 port and 100 us wait, 14de0 transfer, 14f44 end). front_loader_script.py MESSAGE... [--watch SECONDS] > FILE
MESSAGE: get (11 06, asked at every start), update (11 04), normal (11 07), settings (13, byte 12 = 89, byte 124 = 0a, sent before 11 07), quiet (the camera program's message). Nothing else may be sent, see check_script.py."""
import argparse, binascii, struct
KNOWN = {'get': bytes([0x11, 6]), 'update': bytes([0x11, 4]), 'normal': bytes([0x11, 7]), 'settings': bytes([0x13] + [0] * 11 + [0x89] + [0] * 111 + [0x0a]), 'quiet': bytes([0x21] + [0] * 18 + [1, 0, 0x1f])}
ap = argparse.ArgumentParser(); ap.add_argument('messages', nargs='+', choices=KNOWN); ap.add_argument('--watch', type=int, default=0); arg = ap.parse_args()
SIO, G, P = 0xf2405600, 0xf2910500, 0xf2912500
SEL, IN, OUT = 1 << 14, 1 << 12, 1 << 13 | 1 << 15
out = []
def op(*a): out.append(' '.join(a))
def w(addr, value): op('w %x 0 %x' % (addr, value))
def full(m): m = m + bytes(126 - len(m)); return m + struct.pack('<H', binascii.crc_hqx(m, 0xffff))
op('say pins and clock as in the loader')
for addr, bits in ((G + 0x44, SEL), (G + 4, SEL), (P + 4, SEL), (G + 4, OUT), (P + 4, OUT), (G + 8, IN), (G + 0x24, IN), (P + 0x14, IN), (G + 0x38, OUT | IN), (G + 0x34, SEL), (P + 0x44, SEL)): w(addr, bits)
w(0xf2a300b4, 0x4000); w(0xf2a30034, 0x08000000); op('ms 1')
for off, value in ((0x4c, 0), (0x1c, 0), (0x20, 0), (0x24, 0), (0x28, 0), (0x2c, 0), (0x30, 0), (0x34, 0), (0x38, 0), (0x3c, 0), (0x40, 0)): w(SIO + off, value)
def exchange(name, m):
    op('block ' + name)
    w(SIO + 0x10, 1 << 24); w(SIO + 0x14, 3 << 24); w(SIO + 0x18, 0); w(SIO, 0xd8 << 24); w(SIO + 4, 0x30 << 24); w(G + 0x48, SEL); op('ms 1')
    w(SIO + 8, 0); w(SIO + 0xc, 0x7f << 24)
    for i in range(0, 128, 4): w(SIO + 0x100 + i, int.from_bytes(m[i:i + 4], 'little'))
    op('w %x dfffffff 20000000' % SIO); op('poll %x 20000000 0 50' % SIO)
    w(G + 0x44, SEL); op('w %x dfffffff 0' % SIO); w(SIO + 0x10, 0); op('ms 3'); op('end')
for name in dict.fromkeys(arg.messages + ['quiet']): exchange(name, full(KNOWN[name]))
for name in arg.messages:
    op('say sent %s, reply:' % name); op('run %s 1' % name)
    for i in range(0, 128, 4): op('r %x' % (SIO + 0x100 + i))
    op('crc %x' % (SIO + 0x100))
if arg.watch:
    op('block look'); op('run quiet 1'); op('ms 15')
    for i in range(0, 128, 4): op('watch %x %s' % (SIO + 0x100 + i, 'ffff' if i == 124 else 'ffffffff'))
    op('end'); op('say watching'); op('go look %d' % arg.watch); op('say done')
print('\n'.join(out))
