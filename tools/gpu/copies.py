#!/usr/bin/env python3
"""Which sizes can the copy engine of the real chip convert between tiles and lines? Each size is followed by copies that are known to be good, because a bad one can spoil those after it. The kernel driver refuses widths that are no multiple of 16, so they show as refused."""
import os, random, struct, sys
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)) + '/..']
import gpu

Z = [sum((x >> b & 1) << 2 * b for b in range(3)) for x in range(8)]


def to_lines(data, w, h):
    a = struct.unpack('<%dI' % (w * h), data)
    return [a[(y // 8 * (w // 8) + x // 8) * 64 + Z[x & 7] + 2 * Z[y & 7]] for y in range(h) for x in range(w)]


def ask(camera, base, sizes, to_tiles):
    room = gpu.Room(start=base); source = []; out = []
    for w, h in sizes:
        data = random.randbytes(w * h * 4); at = room.put(data, 256); to = room.space(w * h * 4, 256)
        room.fill(to, to + w * h * 4, 0x7f7f7f7f); room.copy(at, to, (w, h), (w, h), 2 * to_tiles); room.keep(to, w * h * 4); source.append(data)
    _, results, parts = camera.run(room)
    for i, ((w, h), data, part) in enumerate(zip(sizes, source, parts)):
        status = results[2 * i + 1][0]; plain = lambda d: list(struct.unpack('<%dI' % (w * h), d))
        good = to_lines(part, w, h) == plain(data) if to_tiles else plain(part) == to_lines(data, w, h)
        out.append('refused' if status == -22 else 'not run' if status != 1 else 'good' if good else 'BAD')
    return out


if __name__ == '__main__':
    random.seed(1); camera = gpu.Camera(); base = camera.place(); bad = 0; known = [(64, 32)] * 3
    for to_tiles in (0, 1):
        print('lines to tiles' if to_tiles else 'tiles to lines')
        for size in [(w, 32) for w in (640, 128, 112, 96, 80, 64, 48, 32, 16)] + [(32, h) for h in (8, 16, 24, 40)] + [(640, h) for h in (8, 16, 24, 320)] + [(72, 32), (8, 32)]:
            r = ask(camera, base, [size] + known, to_tiles); fine = r == (['refused'] + ['not run'] * 3 if size[0] % 16 else ['good'] * 4); bad += not fine
            print('  %4dx%-3d %-8s after it: %s%s' % (*size, r[0], ' '.join(r[1:]), '' if fine else '   <-- NOT AS EXPECTED'))
    print('as expected' if not bad else f'{bad} not as expected'); sys.exit(bad > 0)
