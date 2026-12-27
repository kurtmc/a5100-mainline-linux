"""Write the RAM-only screen test for the camera (played by mainline/initramfs/play.c). screen_script.py [--feed] [--seconds N] > FILE"""
import argparse, sys
sys.path.insert(0, 'tools')
import av_screen

PICTURE, SIO = 0x90000000, 0xf2405200
ap = argparse.ArgumentParser(); ap.add_argument('--feed', action='store_true'); ap.add_argument('--seconds', type=int, default=60); arg = ap.parse_args()
out = []
def op(*a): out.append(' '.join(a))
def w(addr, value, keep=0): op('w', '%x' % addr, '%x' % keep, '%x' % value)
def setbits(addr, bits): w(addr, bits, 0xffffffff & ~bits)

rows = av_screen.table(PICTURE, arg.feed)
def emit(name):
    for phase, addr, keep, value in rows:
        if phase != name: continue
        w(addr, value, keep)
        if addr == 0xf2a11030 and value & 1:
            op('poll f2a11004 1 1 100'); op('poll f2a11030 1 0 100')

op('say 1 picture into memory'); op('bars %x 640 480' % PICTURE)
op('say 1b first PLL, as in the boot step 3cd9d4')  # without it the display runs from the bare crystal, 54 times too slow
w(0xf29000a4, 0x100000); w(0xf2a01010, 0); op('w f2a01000 feffffc0 1b'); w(0xf2a01160, 3); op('poll f2a01004 1 1 100'); w(0xf2a01030, 1); op('poll f2a01030 ffffffff 0 100')
op('say 2 display clocks and default settings'); emit('clocks+init')
op('say 2a remaining clock gates, as in the boot step 5df48a')  # the display PLL has five outputs, gates 0 4 8 16 20 of f2a10020
for bit in (0x1, 0x10, 0x100): w(0xf2a00024, bit)
for addr, bits in ((0xf3400210, (0x1, 0x10)), (0xf3400010, (0x1, 0x100, 0x400, 0x1000)), (0xf3400280, (0x10,)), (0xf3400080, (0x1, 0x4, 0x10)), (0xf3400720, (0x1,)), (0xf3400520, (0x1,))):
    for bit in bits: op('w %x ffffffff %x' % (addr, bit))
for bit in (0x100, 0x10000, 0x10, 0x100000): w(0xf2a10024, bit)
for addr in (0xf2a00020, 0xf2a10020): op('r %x' % addr)
op('say 2b timing unit')  # Sony's 4dcda4, mode 0 (tools/av_timing.py)
for a, v in ((0xf3402010, 0), (0xf340202c, 0), (0xf3402020, 1), (0xf3402080, 0x1011)): w(a, v)
op('rate 100')
for a in (0xf2a11000, 0xf2a11004, 0xf3402028, 0xf3402094, 0xf3402098): op('r', '%x' % a)
for name in ('mode0', 'mode2') + (('feed',) if arg.feed else ()) + ('layer',):
    op('say 3 ' + name); emit(name)
op('say 4 does the display make frames'); op('frame'); op('frame'); op('r f3402094'); op('r f3402098')
op('block picture'); op('frame'); emit('repeat'); op('end')
op('say 5 picture layer on'); emit('image0'); emit('image1')
op('run picture 10'); op('r f3441380'); op('r f3441384')

op('say 6 serial port to the panel')
for addr, value in ((0xf2910534, 0x40), (0xf2910134, 4), (0xf2910134, 8), (0xf2910138, 4), (0xf2a300b4, 0x1000), (0xf2a30034, 0x02000000)): w(addr, value)
op('ms 1'); op('r', '%x' % SIO)
setbits(SIO, 0x80000000); setbits(SIO, 0x40000000)
for off, value in ((0x4c, 0), (0, 0x1c), (4, 1), (8, 0), (0xc, 0xff), (0x14, 0x13), (0x18, 0), (0x1c, 0), (0x20, 0), (0x24, 1), (0x28, 5), (0x2c, 0),
                   (0x30, 1), (0x34, 0x0f), (0x38, 0), (0x3c, 1), (0x44, 0x5f), (0x48, 0)): w(SIO + off, value << 24)
for n, line in enumerate(l for l in open('mainline/panel-start.txt') if l[0] != '#'):
    data = bytes.fromhex(line.split(':')[1])
    op('say 7 panel command %d, %d bytes' % (n + 1, len(data)))
    w(SIO + 0x10, 1 << 24); w(SIO + 8, 0)
    for i in range(0, len(data), 4): w(SIO + 0x100 + i, int.from_bytes(data[i:i + 4], 'little'))
    setbits(SIO, 0x80000000); setbits(SIO, 0x40000000); w(SIO + 4, 0x21 << 24); w(SIO + 0xc, 1 << 24); w(SIO + 0x40, (len(data) // 2 - 1) << 24)
    setbits(SIO, 0x20000000)
    op('poll %x 20000000 0 50' % SIO); op('poll %x 2000000 0 1' % SIO); w(SIO + 0x10, 0)
    op('run picture 2')
op('say 8 look at the screen now'); op('go picture %d' % arg.seconds); op('say done')
print('\n'.join(out))
