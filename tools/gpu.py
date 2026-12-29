#!/usr/bin/env python3
"""Make jobs for the graphics chip SUGILITE, run them on the camera and read the results.

A Room is one piece of memory. Everything in it is placed with put() or space(), lists of register writes with draw().
run() sends it to a machine that has mainline/drivers/sugilite loaded, and returns the parts that keep() asked for.
"""
import os, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
FILL, COPY, DRAW = 0, 1, 2


class Room:
    def __init__(self, size=8 << 20, start=0):
        self.start = start  # where it has to be in the camera's memory; 0 for anywhere, then addresses are moved
        self.size, self.data, self.moves, self.jobs, self.parts = size, bytearray(), [], [], []

    def space(self, size, align=128):
        """A free place. Returns where it starts."""
        at = -(-len(self.data) // align) * align
        self.data += bytes(at + size - len(self.data))
        if len(self.data) > self.size: raise ValueError('the room is full')
        return at

    def put(self, data, align=128):
        at = self.space(len(data), align); self.data[at:at + len(data)] = data
        return at

    def keep(self, at, size):
        self.parts.append((at, size))

    def inside(self, *places):
        """The camera adds the start of the memory. With it added here as well, the chip would write to a wild address."""
        for at in places:
            if not 0 <= at <= self.size: raise ValueError(f'{at:#x} is not a place in the room')

    def fill(self, start, end, value, bits=32, mask=0xf):
        self.inside(start, end)
        self.jobs.append((0b11, FILL, struct.pack('<4I', start, end, value, mask << 24 | {16: 0, 24: 1, 32: 2}[bits] << 8)))

    def copy(self, source, to, size_to, size_from, config, length=0, gap_from=0, gap_to=0):
        self.inside(source, to)
        self.jobs.append((0b11, COPY, struct.pack('<8I', source, to, size_to[1] << 16 | size_to[0], size_from[1] << 16 | size_from[0], config, length, gap_from, gap_to)))

    def draw(self, writes):
        """writes: (register, value) or (register, place, shift) for the address of a place. The end of the list is added here."""
        mark = self.space(16, 16); out = bytearray(); moves = []
        for w in list(writes) + [(0x116, mark, 4), (0x117, 1), (0x44, 0), (0x10, 0x12345678)]:
            if len(w) == 3: moves.append((len(out) + 4, w[2]))
            out += struct.pack('<2I', w[0] << 16 | 0xf000, w[1] & 0xffffffff)
        while len(out) % 16: out += struct.pack('<2I', 0x10 << 16 | 0xf000, 0x12345678)
        at = self.put(out, 16); self.moves += [(at + a, s) for a, s in moves]
        self.jobs.append((0b1, DRAW, struct.pack('<2I', at, len(out) // 8)))

    def file(self):
        out = struct.pack('<7I', 0x4e555247, self.size, len(self.moves), len(self.jobs), len(self.parts), len(self.data), self.start)
        for m in self.moves: out += struct.pack('<2I', *m)
        for moved, kind, words in self.jobs: out += struct.pack('<5I', moved, kind, 0, 0, 0) + words.ljust(32, b'\0')
        for p in self.parts: out += struct.pack('<2I', *p)
        return out + bytes(self.data)

    def read(self, data):
        """(start of the memory, [(status, microseconds)], [parts])"""
        start, = struct.unpack_from('<I', data); at = 4; results = []; parts = []
        for _ in self.jobs: results.append(struct.unpack_from('<iI', data, at)); at += 8
        for _, size in self.parts: parts.append(data[at:at + size]); at += size
        return start, results, parts


class Camera:
    def __init__(self):
        sys.path.insert(0, HERE)
        import camsh
        self.shell = camsh.Camera()
        self.shell.push(open(HERE + '/../build/gpurun', 'rb').read(), '/tmp/gpurun'); self.shell.run('chmod 755 /tmp/gpurun')

    def place(self):
        """Where a memory of 8 MB starts."""
        return int(self.shell.run('/tmp/gpurun')[1], 16)

    def run(self, room):
        if not self.shell.push(room.file(), '/tmp/gpu.in'): raise IOError('the jobs did not arrive whole')
        status, text = self.shell.run('/tmp/gpurun /tmp/gpu.in /tmp/gpu.out', 30)
        if status not in (0, 1) or b'gpurun:' in text: raise IOError(text.decode(errors='replace'))
        return room.read(self.shell.pull('/tmp/gpu.out'))


def recorded(path, start):
    """A Room with everything a tracer from tools/gpu recorded for this start."""
    d = open(path, 'rb').read(); at = 0; room = Room(start=start)
    while at < len(d):
        _, kind, address, entries, size = struct.unpack_from('<5I', d, at); body = d[at + 20:at + 20 + size]; at += 20 + size
        if kind == 1: room.data = bytearray(body); room.jobs.append((0, DRAW, struct.pack('<2I', address, entries)))
        elif kind == 100: continue
        elif kind == 3: room.jobs.append((0, FILL, body[:12] + struct.pack('<I', struct.unpack_from('<I', body, 12)[0] & 0x0f000300)))
        else: raise ValueError('kind %d' % kind)
    return room


def registers(data):
    """Splits a list. Yields (register, low bits of the header, [values]).

    Entries are pairs of words. The low three bits of the first say what it is: 0 one write, 1 a link to another list (its
    length above, its address in the second word), 6 a run of registers, 7 the first value to the register and all others
    to the next one. Bits 4 to 11 count the entries that follow with two more values each. Bits 12 to 15 select bytes.
    A link is given as register None.
    """
    w = struct.unpack('<%dI' % (len(data) // 4), data); i = 0
    while i + 1 < len(w):
        if w[i] & 7 == 1: yield None, 1, [w[i] >> 3, w[i + 1]]; i += 2; continue
        n = 1 + 2 * (w[i] >> 4 & 0xff)
        yield w[i] >> 16, w[i] & 0xf00f, list(w[i + 1:i + 1 + n])
        i += 1 + n


def proof(folder):
    """A room whose result is known without 3D: a fill, a plain copy and an empty list. Writes in and expect to the folder."""
    import hashlib, random
    room = Room(); data = random.Random(1).randbytes(4096)
    source, to, filled = room.put(data), room.space(4096), room.space(4096)
    room.fill(filled, filled + 4096, 0x89abcdef); room.copy(source, to, (0, 0), (0, 0), 1 << 3, 4096); room.draw([])
    room.keep(to, 4096); room.keep(filled, 4096)
    open(folder + '/in', 'wb').write(room.file())
    open(folder + '/expect', 'w').write(hashlib.md5(data + struct.pack('<I', 0x89abcdef) * 1024).hexdigest())


if __name__ == '__main__':
    proof(sys.argv[1])
