#!/usr/bin/env python3
"""Does the chip as a program (mainline/mesa/chip) draw what OpenGL says? check_play.py PROGRAM RECORDING: the recording is from full.gl or combine.gl, a texture over the whole surface, with a colour that goes from corner to corner in full.gl."""
import os, subprocess, struct, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_combine import EXPECTED, FOG


def picture(w, h, size): return bytes((i * 7 + (i >> 8) * 13) & 255 for i in range(w * h * size))


def main(program, recording, texture):
    good = bad = 0
    with tempfile.TemporaryDirectory() as folder:
        print(subprocess.run([program, recording, folder], capture_output=True, text=True).stdout.strip())
        for n in sorted(os.listdir(folder), key=int):
            name, size, points = open(folder + '/' + n, 'rb').read().split(b'\n', 2); name = name.decode().strip('\0 '); w, h = map(int, size.split())
            f = EXPECTED.get({'full': 'modulate'}.get(name, name))
            if not f: continue
            worst = 0
            for y in range(h):
                for x in range(w):
                    s, t = (x + .5) / w, (y + .5) / h; T = [v / 255 for v in texture[4 * (y * w + x):][:4]]; P = [s, t, 64 / 255, 1] if name == 'full' else [1, .5, .25, 1]
                    got = points[4 * (y * w + x):][:4]; worst = max([worst] + [abs(a - b * 255) for a, b in zip(got, f(T, P))])
            ok = worst < 1.01; good += ok; bad += not ok
            if not ok: print('BAD ', name, 'differs by %.1f' % worst)
    print(good, 'good,', bad, 'bad'); return bad


if __name__ == '__main__': sys.exit(main(sys.argv[1], sys.argv[2], picture(64, 32, 4)) != 0)
