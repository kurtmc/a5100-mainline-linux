#!/usr/bin/env python3
"""Run pixel programs of our own on the graphics chip. A frame recorded from full.gl gives the setting, its pixel program is replaced."""
import os, struct, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path[:0] = [HERE, HERE + '/..']
import gpu
from show import records

WIDTH, HEIGHT, FIRST = 64, 32, 0x1c8  # the surface, and where the pixel program starts
END = (0, 0x4000)


def flat(memory, base, address, entries):
    """A list as single writes, with the linked lists in their places."""
    for reg, low, v in gpu.registers(memory[address - base:address - base + 8 * entries]):
        if reg is None: yield from flat(memory, base, v[1], v[0])
        elif low & 7 == 7: yield reg, v[0]; yield from ((reg + 1, x) for x in v[1:])
        else: yield from ((reg + k, x) for k, x in enumerate(v))


def lines(tiled, width=WIDTH, height=HEIGHT):
    """Tiles of 8x8 points in Z order to lines. Each point as a word."""
    w = struct.unpack('<%dI' % (width * height), tiled); out = []
    for y in range(height):
        for x in range(width):
            z = sum((x >> b & 1) << 2 * b | (y >> b & 1) << 2 * b + 1 for b in range(3))
            out.append(w[(y // 8 * (width // 8) + x // 8) * 64 + z])
    return out


class Frame:
    """The recorded frame for a memory that starts at base."""
    def __init__(self, path, base):
        self.base = base; self.fills = []; self.writes = []
        for kind, address, entries, data in records(path):
            if kind == 3: self.fills.append(struct.unpack_from('<4I', data))
            elif kind == 1 and entries > 100: self.memory = data; self.writes = list(flat(data, base, address, entries))
        cut = next(i for i, w in enumerate(self.writes) if w[0] == 0x116); self.writes = self.writes[:cut]
        self.colour = next(v for r, v in self.writes if r == 0x112) << 4

    def room(self, programs, constants={}, table={}, registers={}):
        """One picture for each program. programs: lists of (low, high); constants: number to four floats or words."""
        room = gpu.Room(start=self.base); room.data = bytearray(self.memory)
        word = lambda x: x if isinstance(x, int) else struct.unpack('<I', struct.pack('<f', x))[0]
        for n, code in enumerate(programs):
            place = room.space(WIDTH * HEIGHT * 4, 256); room.fill(self.base + place, self.base + place + WIDTH * HEIGHT * 4, 0x7f7f7f7f)
            w = [(r, registers.get(r, v) if r != 0x112 else (self.base + place) >> 4) for r, v in self.writes if r != 0x202]
            w += [(0x458, FIRST)] + [(0x459, x) for pair in code for x in pair]
            for k, v in table.items(): w += [(0x460, k), (0x461, v)]
            for k, v in constants.items(): w += [(0x450, k)] + [(0x451 + i, word(x)) for i, x in enumerate(v)]
            w += [x for x in self.writes if x[0] == 0x202]
            room.draw(w); room.keep(place, WIDTH * HEIGHT * 4)
        for i, (moved, kind, words) in enumerate(room.jobs):
            if kind == gpu.FILL: room.jobs[i] = (0, kind, words)
        return room


def record(base, script='full.gl'):
    """Records a script on the laptop for a memory at base. Needs the user's copy of the camera's libraries in build/gpu/lib."""
    out = HERE + '/../../build/gpu/trace.out'
    subprocess.run(['bash', HERE + '/trace.sh', HERE + '/' + script], env={**os.environ, 'CHIP': hex(base)}, check=True)
    return Frame(out, base)


class Chip:
    def __init__(self):
        self.camera = gpu.Camera(); self.frame = record(self.camera.place()); self.runs = 0

    def pictures(self, programs, **more):
        """Each program's picture as 2048 words 0xAABBGGRR, or None if the chip did not finish."""
        room = self.frame.room(programs, **more); self.runs += 1
        _, results, parts = self.camera.run(room)
        return [lines(p) if results[2 * i + 1][0] == 1 else None for i, p in enumerate(parts)]
