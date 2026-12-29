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
    width, height, first, table = WIDTH, HEIGHT, FIRST, {}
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
            size = self.width * self.height * 4; place = room.space(size, 256); room.fill(self.base + place, self.base + place + size, 0x7f7f7f7f)
            w = [(r, registers.get(r, v) if r not in (0x111, 0x112) else (self.base + place) >> 4) for r, v in self.writes if r != 0x202]
            w += [(0x458, self.first)] + [(0x459, x) for pair in code for x in pair]
            for k, v in table.items(): w += [(0x460, k), (0x461, v)]
            for k, v in constants.items(): w += [(0x450, k)] + [(0x451 + i, word(x)) for i, x in enumerate(v)]
            w += [x for x in self.writes if x[0] == 0x202]
            room.draw(w); room.keep(place, size)
        for i, (moved, kind, words) in enumerate(room.jobs):
            if kind == gpu.FILL: room.jobs[i] = (0, kind, words)
        return room


class Mine(Frame):
    """The last draw of a scene of es2test, as the Mesa driver sets it up. v1 is the varying. kept: the v registers of a pixel"""
    width, height, first = 96, 64, 0x100

    def __init__(self, scene, base, kept=7):
        import replay
        self.base, memory, draw = base, bytearray(32 << 20), None
        for kind, place, size, data in replay.records(replay.record(scene, base)[0]):
            if kind == 1: memory[place:place + size] = data
            if kind == 2 and place == 2: draw = struct.unpack_from('<2I', data); kept_memory = bytes(memory)
        w = list(flat(kept_memory, base, *draw)); cut = next(i for i, x in enumerate(w) if x[0] == 0x116); r = dict(w)
        streams = {0x216 + i: r[0x216 + i] for i in range((r[0x20d] & 15) + 1)}; self.memory = b''.join(kept_memory[s - base:s - base + 1024] for s in streams.values())
        ins, outs = (r[0x405] & 15) + 1, (r[0x405] >> 4 & 15) + 1; more = (r[0x406] & 255) + 1; n = min(256 // (ins + outs + more + 4 * kept), 16)
        change = {k: base + 1024 * i for i, k in enumerate(streams)} | {0x443: self.first, 0x406: (kept - 1) << 24 | more - 1, 0x408: n << 16, 0x409: n << 16 | n * ins, 0x40d: n << 16 | n * (ins + outs), 0x410: 4 * n << 16 | n * (ins + outs + more)}
        self.writes = [(k, change.get(k, v)) for k, v in w[:cut]]; self.groups = n


def record(base, script='full.gl'):
    """Records a script on the laptop for a memory at base. Needs the user's copy of the camera's libraries in build/gpu/lib."""
    out = HERE + '/../../build/gpu/trace.out'
    subprocess.run(['bash', HERE + '/trace.sh', HERE + '/' + script], env={**os.environ, 'CHIP': hex(base)}, check=True)
    return Frame(out, base)


class Chip:
    def __init__(self, scene=None, kept=7):
        self.camera = gpu.Camera(); self.frame = Mine(scene, self.camera.place(), kept) if scene else record(self.camera.place()); self.runs = 0

    def pictures(self, programs, **more):
        """Each program's picture as words 0xAABBGGRR, or None if the chip did not finish."""
        room = self.frame.room(programs, **more); self.runs += 1
        _, results, parts = self.camera.run(room)
        return [lines(p, self.frame.width, self.frame.height) if results[2 * i + 1][0] == 1 else None for i, p in enumerate(parts)]
