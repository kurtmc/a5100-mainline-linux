"""Write the front controller test for the camera (played by mainline/initramfs/play.c). front_script.py [--seconds N] > FILE

Without --state it only ever sends Sony's own quiet message: type 21, byte 19 = 01, byte 21 = 1f, checksum. That is what the camera program
sends in every cycle when no setting has changed. Buttons are bytes 28 and 29 of the reply.
"""
import argparse, struct
ap = argparse.ArgumentParser(); ap.add_argument('--seconds', type=int, default=60)
ap.add_argument('--state', type=int, choices=(4, 7), help='power state, as sent by the loader at 14ed2: 4 update mode, 7 normal start. 1 and 3 switch the camera off or restart it: never add them')
arg = ap.parse_args()
SIO, GPIO5, PAD5, SEL = 0xf2405600, 0xf2910500, 0xf2912500, 0x4000
out = []
def op(*a): out.append(' '.join(a))
def w(addr, value, keep=0): op('w', '%x' % addr, '%x' % keep, '%x' % value)
def setbits(addr, bits): w(addr, bits, 0xffffffff & ~bits)

def crc(data):
    c = 0xffff
    for x in data:
        c ^= x << 8
        for _ in range(8): c = (c << 1 ^ 0x1021 if c & 0x8000 else c << 1) & 0xffff
    return c
quiet = bytearray(126); quiet[0], quiet[19], quiet[21] = 0x21, 0x01, 0x1f
quiet = bytes(quiet) + struct.pack('<H', crc(quiet))
state = bytearray(126); state[0], state[1] = 0x11, arg.state or 4
state = bytes(state) + struct.pack('<H', crc(state))

op('say 1 serial port to the front controller')
w(GPIO5 + 0x44, SEL)  # select line high before it becomes an output
for addr in (GPIO5 + 0x34, GPIO5 + 0x04, GPIO5 + 0x28, PAD5 + 0x48, PAD5 + 0x54): w(addr, SEL)
w(0xf2a300b4, 0x4000); w(0xf2a30034, 0x08000000); op('ms 1'); op('r', '%x' % SIO)
setbits(SIO, 0x80000000); setbits(SIO, 0x40000000)
for off, value in ((0x4c, 0), (0, 0x18), (4, 0), (8, 0), (0xc, 0xff), (0x14, 2), (0x18, 0), (0x1c, 6), (0x20, 0), (0x24, 1), (0x28, 0),
                   (0x2c, 0), (0x30, 1), (0x34, 0), (0x38, 0), (0x3c, 0)): w(SIO + off, value << 24)
def exchange(name, message):
    op('block %s' % name)
    w(SIO + 0x10, 1 << 24); w(SIO + 8, 0)
    for i in range(0, 128, 4): w(SIO + 0x100 + i, int.from_bytes(message[i:i + 4], 'little'))
    w(GPIO5 + 0x48, SEL)
    setbits(SIO, 0x80000000); setbits(SIO, 0x40000000); w(SIO + 4, 0x30 << 24); w(SIO + 0xc, 0x7f << 24); w(SIO + 0x40, 0xff << 24)
    setbits(SIO, 0x20000000); op('poll %x 20000000 0 50' % SIO)
    w(GPIO5 + 0x44, SEL); w(SIO + 0x10, 0); op('ms 20')
    op('end')
exchange('ask', quiet)
op('say 2 ask twice, then show the reply'); op('run ask 2')
for i in range(0, 128, 4): op('r', '%x' % (SIO + 0x100 + i))
op('crc %x' % (SIO + 0x100))
if arg.state:
    exchange('state', state); op('say 2b power state %d, sent once' % arg.state); op('run state 1')
    for n in range(6):
        op('run ask 1'); op('r %x' % (SIO + 0x100)); op('r %x' % (SIO + 0x11c)); op('ms %d' % (20 << n))
    for i in range(0, 128, 4): op('r', '%x' % (SIO + 0x100 + i))
op('block buttons'); op('run ask 1')
for i in range(0, 128, 4): op('watch %x %s' % (SIO + 0x100 + i, 'ffff' if i == 124 else 'ffffffff'))  # not the checksum
op('end')
op('say 3 press the buttons now'); op('go buttons %d' % arg.seconds); op('say done')
print('\n'.join(out))
