"""How Sony's camera program works the sound: run its own code on the memory of the camera (tools/ram_dump.py) and compare the driver with it.

Nothing here talks to the camera.
av_sound.py tables          the long register lists for mainline/initramfs/sound_lists.h
av_sound.py show PART       every write of one part, PART as in the function parts()
av_sound.py check           builds and runs mainline/initramfs/sound_test.c and compares each part with Sony's
"""
import itertools
import pathlib
import struct
import subprocess
import sys

sys.path.insert(0, 'tools')
import avrun  # noqa: E402
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3  # noqa: E402

MAIN = pathlib.Path('build/main').resolve() if pathlib.Path('build/main').exists() else pathlib.Path('build').resolve()
avrun.ROOT = MAIN.parent
LINK, SIZE = avrun.LINK, avrun.SIZE
AUDIO, CODEC = 0x43eeea04, 0x43e1abd8  # Sony's objects for the audio block and for the codec chip
SERIAL = LINK + 0x9c3838 + 64  # what its serial driver knows about port 1
BLOCK, PORT = 0xf3420000, 0xf2405200
RING, BYTES, RING2 = 0x8a000000, 0x10000, 0x8a020000  # as in sound_test.c
FOREVER = 0xc0000000


class Sound(avrun.Machine):
    def __init__(self):
        super().__init__()
        self.uc.mem_map(0x40000000, LINK - 0x40000000)
        self.uc.mem_map(LINK + SIZE, 0x50000000 - LINK - SIZE)
        self.uc.mem_write(0x40000000, open(MAIN / 'ram/sony.bin', 'rb').read())
        self.os_table(avrun.got_slot())
        self.frame, self.sent = 0, []
        self.stub(0x1ee38, self.no_message)
        self.stub(0x1eea8, lambda m: -0x3fe & 0xffffffff)
        self.stub(0x5dd5f0, lambda m: 0)  # its log
        self.stub(0x5dd5b8, lambda m: 0)
        self.stub(0x128fc0, self.clock)
        self.regs[0xf3400148] = 0x114  # as read on the camera

    def no_message(self, m):
        self.put(self.uc.reg_read(UC_ARM_REG_R1), 0)
        return 0

    def clock(self, m):
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), (struct.pack('<I', self.frame), b'\0\0', b'\0\0', struct.pack('<I', 1))):
            self.uc.mem_write(self.uc.reg_read(reg), value)
        return 0

    def put(self, addr, *words):
        self.uc.mem_write(addr, struct.pack('<%dI' % len(words), *words))

    def get(self, addr):
        return struct.unpack('<I', bytes(self.uc.mem_read(addr, 4)))[0]

    def run(self, offset, *args):
        """Calls a function, returns its writes"""
        _, io = self.call(offset, *args, limit=30000000)
        assert not self.fault, '%x: %s' % (offset, self.fault)
        return [(a, v & 0xffffffff) for kind, a, _, v, _ in io if kind == 'w' and a >> 24 not in (0xf0, 0xf8)]

    def order(self, *words):
        """An order to the audio block, as the layer above gives it"""
        block = self.alloc(0x54)
        self.put(block, *words, *[0] * (21 - len(words)))
        return self.run(0x5dd014, AUDIO, block)

    def tick(self, count=1):
        out = []
        for _ in range(count):
            self.frame += 1
            out += self.run(0x5dcfd8, AUDIO)
        return out


class Codec(Sound):
    def __init__(self):
        super().__init__()
        for offset in (0x4dbb28, 0x4dbb3e, 0x4dbb54, 0x4dbb6c, 0x4dbb84, 0x4dbb9c, 0x4dbbb8, 0x4dbbdc, 0x4dbe28, 0x4dbedc, 0x4dbeee, 0x4dbf04, 0x4dbf1c, 0x4dbbea, 0x4dbca2, 0x4dbd76):
            self.stub(offset, lambda m: 0)
        self.stub(0x5b544, self.serial)
        self.burst(5)

    def serial(self, m):
        at = 0x43fb110c
        self.sent.append(bytes(self.uc.mem_read(self.get(at), 2 * self.uc.mem_read(at + 8, 1)[0])))
        self.uc.mem_write(0x43fb10cc, b'\0')
        return 0

    def burst(self, frames):
        """What goes to the chip in so many frames, without what repeats the frame before"""
        first = len(self.sent)
        for _ in range(frames):
            self.frame += 1
            self.run(0x55c34, CODEC)
        return [b for i, b in enumerate(self.sent) if i >= first and (not i or b != self.sent[i - 1])]

    def order(self, *words):
        block = self.alloc(64)
        self.put(block, *words)
        self.run(0x56188, CODEC, block)
        return self.burst(6)


def serial_port(data):
    """One transfer to the codec chip by Sony's serial driver, from the pins to the end. The request is the one that its codec code (5b544) builds."""
    message = []

    def alloc(m):
        m.put(m.uc.reg_read(UC_ARM_REG_R1), m.alloc(256))
        return 0

    def send(m):
        message.append(bytes(m.uc.mem_read(m.uc.reg_read(UC_ARM_REG_R1), 64)))
        return 0
    plain = Sound()
    plain.stub(0x1ef18, alloc)
    for offset in (0x1ee70, 0x1ee54):
        plain.stub(offset, send)
    plain.frame = 1
    plain.run(0x55c34, CODEC)
    parts = struct.unpack_from('<I', message[0], 56)[0]
    buffer = plain.alloc(len(data), data)
    plain.put(parts, buffer)
    plain.put(SERIAL, *struct.unpack('<16I', message[0]))
    plain.put(LINK + 0x9c3978 + 4, parts)
    request = plain.alloc(64, message[0])
    begin = plain.run(0x42acf4, request)
    plain.regs[PORT] &= ~0x20000000  # the transfer is over
    return begin + plain.run(0x5f3144, request)


def parts():
    """name: what Sony's code writes"""
    out = {}
    m = Sound()
    m.put(0x43eeea00, 0)  # "not started yet"
    m.regs[0xf3400148] = 0x100  # that this bit is there from the beginning is a guess
    out['start'] = m.run(0x3c2f08, AUDIO, 0, 0, 0, 0)
    out['clock off'] = m.run(0x5df4cc, 0x14)

    m = Sound()
    m.run(0x3c2860, m.get(0x43eefde4))
    m.order(0x101, 3, RING, BYTES, 2, 0)
    out['play'] = m.tick(4)
    m.order(0x10e, 0, 1, RING2, BYTES, RING2, FOREVER, 0)
    out['play start'] = m.tick(3)
    m.order(0x101, 0)
    out['off'] = m.tick(4)

    m = Sound()
    m.run(0x3c2860, m.get(0x43eefde4))
    m.order(0x102, 3, 0, 0, 0, 0, 0, 0)
    m.order(0x101, 2, RING, BYTES, 2, 0)
    out['record'] = m.tick(2)
    out['record play'] = m.tick(3)
    m.order(0x101, 0)
    out['record off'] = m.tick(4)

    c = Codec()
    speaker, mic, volume = (lambda on: (2, on)), (lambda on: (0, on, on, 0)), (lambda v: (4, v))
    for name, orders in (('codec speaker', (speaker(1), speaker(0))), ('codec mic', (mic(1), mic(0))),
                         ('codec mic first', (mic(1), speaker(1), speaker(0), mic(0))), ('codec speaker first', (speaker(1), mic(1), mic(0), speaker(0))),
                         ('codec both', (speaker(1), mic(1), speaker(0), mic(0))), ('codec volume', tuple(volume(v) for v in (*range(16), 15)))):
        out[name] = [b for o in orders for b in c.order(*o)]
    out['serial'] = serial_port(out['codec speaker'][0])
    return out


def text(name, part):
    if name.startswith('codec'):
        return [b.hex(' ') for b in part]
    return ['%08x %x' % w for w in part]


def rows(name, words):
    cells = ['{ 0x%04x, 0x%x },' % (a - BLOCK, v) for a, v in words]
    lines, line = [], ''
    for cell in cells:
        if len(line) + len(cell) > 150:
            lines.append(line)
            line = ''
        line += ' ' * bool(line) + cell
    return 'static const struct sound_write %s[] = {\n\t%s\n};\n' % (name, '\n\t'.join(lines + [line]))


def cut(words, first, last):
    """From the write to FIRST until the next write to LAST"""
    a = next(i for i, w in enumerate(words) if w[0] == BLOCK + first)
    return a, a + next(i for i, w in enumerate(words[a:]) if w[0] == BLOCK + last) + 1


def tables(sony):
    start = [w for w, _ in itertools.groupby(sony['start']) if w[0] >= BLOCK]
    play = sony['play']
    record = sony['record']
    _, a = cut(record, 0x2060, 0x2014)
    _, b = cut(record[a:], 0x2060, 0x2014)
    _, c = cut(record[a + b:], 0x2020, 0x22d8)
    print('#pragma once\n/* Register lists of the sound block, as Sony\'s software writes them. Made by tools/av_sound.py tables. What most of them mean is not known. */\n')
    print(rows('sound_start_list', start))
    print(rows('sound_play_list', play))
    print(rows('sound_clear_list', record[:a]))
    print(rows('sound_mic_list', record[a:a + b]))
    print(rows('sound_level_list', record[a + b:a + b + c]), end='')


def ours():
    """The same parts from sound.h"""
    subprocess.run(['gcc', '-Wall', '-Wextra', '-Wno-unused-function', '-o', 'build/sound_test', 'mainline/initramfs/sound_test.c'], check=True)
    out = {}
    for line in subprocess.run(['build/sound_test', 'order'], check=True, capture_output=True, text=True).stdout.splitlines():
        if line[0] == '=':
            words = out.setdefault(line[2:], [])
        else:
            words.append(tuple(int(x, 16) for x in line.split()))
    out['serial'] = []
    for name in [n for n in out if n.startswith('codec')]:
        writes, bursts = out[name], []
        for a, v in writes:
            if a == PORT + 0x100:
                bursts.append(b'')
            if a >> 8 == PORT + 0x100 >> 8:
                bursts[-1] += struct.pack('<I', v)
        if name == 'codec speaker':
            out['serial'] = writes[:len(writes) // len(bursts)]
        out[name] = bursts
    return out


# Where the driver does it differently on purpose: writes that only Sony's software makes, and writes that only the driver makes
LEFT_OUT = [
    ('play start', (BLOCK + 0x1418, FOREVER)),  # a second time, for a stop order that may have come in between
    ('serial', (0xf2a30038, 0x02000000)),       # the port's clock off: the display driver has it on for ever
]
ADDED = [('record play', (BLOCK + at, v)) for at, v in ((0x1400, RING), (0x1404, BYTES), (0x140c, RING))]  # Sony plays the ring that it records, the driver another one


# One start and then these: Sony's software starts the block once and never again, and the driver does that too if it finds the clock on
DAYS = 'play|record|play off play|play off record|record off record|record off play|play off record off record off play off'.split('|')


def after(day, mine):
    """The registers of the block at the end of such a day: Sony's, ours. And its divider"""
    first, block = Sound(), lambda regs: {a: v for a, v in regs.items() if BLOCK <= a < BLOCK + 0x4000 and v}
    first.put(0x43eeea00, 0)
    first.regs[0xf3400148] = 0x100
    first.run(0x3c2f08, AUDIO, 0, 0, 0, 0)
    m, regs = Sound(), dict(mine['start'])
    m.regs.update(first.regs)
    m.run(0x3c2860, m.get(0x43eefde4))
    for what in day.split():
        if what == 'play':
            m.order(0x101, 3, RING, BYTES, 2, 0)
            m.tick(4)
            m.order(0x10e, 0, 1, RING2, BYTES, RING2, FOREVER, 0)
        elif what == 'record':
            m.order(0x102, 3, 0, 0, 0, 0, 0, 0)
            m.order(0x101, 2, RING, BYTES, 2, 0)
        else:
            m.order(0x101, 0)
        m.tick(5)
        for part in {'play': ('play', 'play start'), 'record': ('record', 'record play'), 'off': ('off',)}[what]:
            regs.update(mine[part])
    return block(m.regs), block(regs), m.regs[0xf3400148]


def check(sony):
    mine, bad = ours(), 0
    for day in DAYS:
        want, have, divider = after(day, mine)
        differ = {a for a in want | have if want.get(a) != have.get(a)}
        same = not differ and divider == 0x114
        bad += not same
        print('%s after %s: %d registers, %d differ, divider %x' % ('good' if same else 'BAD ', day, len(want), len(differ), divider), ' '.join('%x' % a for a in sorted(differ)[:8]))
    for name in sony:
        want, have = ([k for k, _ in itertools.groupby(x[name])] for x in (sony, mine))
        for words, known in ((want, LEFT_OUT), (have, ADDED)):
            for write in (w for part, w in known if part == name):
                del words[len(words) - 1 - words[::-1].index(write)]
        same = want == have
        bad += not same
        print('%s %-20s %4d %s' % ('good' if same else 'BAD ', name, len(want), 'transfers' if name.startswith('codec') else 'writes'))
        if not same:
            at = next((i for i, (a, b) in enumerate(zip(want, have)) if a != b), min(len(want), len(have)))
            for who, words in (('Sony', want), ('here', have)):
                print('     %s from %d: %s' % (who, at, ' | '.join(text(name, words[at:at + 4]))))
    return bad


if __name__ == '__main__':
    sony = parts()
    what = sys.argv[1] if len(sys.argv) > 1 else ''
    if what == 'tables':
        tables(sony)
    elif what == 'show':
        print('\n'.join(text(sys.argv[2], sony[sys.argv[2]])) if len(sys.argv) > 2 else ' | '.join(sony))
    elif what == 'check':
        sys.exit(check(sony) != 0)
    else:
        sys.exit(__doc__)
