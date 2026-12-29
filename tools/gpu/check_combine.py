#!/usr/bin/env python3
"""Is isa.py right? Runs the pixel programs recorded from combine.gl in the simulator and compares them with the formulas in the OpenGL ES 1.1 specification."""
import os, random, struct, sys
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)), os.path.dirname(os.path.abspath(__file__)) + '/..']
from compare import steps
from isa import Run

K = (.1, .2, .3, .4); FOG = (.5, .6, .7, .8)
clamp = lambda v: [min(1.0, max(0.0, x)) for x in v]
rgb = lambda f, a: lambda T, P: clamp([f(T[i], P[i], K[i], T, P) for i in range(3)] + [a(T, P)])
first = lambda T, P: T[3]
dot = lambda T, P: 4 * sum((T[i] - .5) * (P[i] - .5) for i in range(3))
EXPECTED = {
    'modulate': lambda T, P: clamp([t * p for t, p in zip(T, P)]),
    'blend with constant': lambda T, P: clamp([P[i] * (1 - T[i]) + K[i] * T[i] for i in range(3)] + [P[3] * T[3]]),
    'replace tex': rgb(lambda t, p, k, T, P: t, first), 'replace constant': rgb(lambda t, p, k, T, P: k, first), 'replace primary': rgb(lambda t, p, k, T, P: p, first),
    'replace 1-tex': rgb(lambda t, p, k, T, P: 1 - t, first), 'replace tex alpha': rgb(lambda t, p, k, T, P: T[3], first), 'replace 1-tex alpha': rgb(lambda t, p, k, T, P: 1 - T[3], first),
    'modulate tex*constant': rgb(lambda t, p, k, T, P: t * k, first), 'modulate tex*primary': rgb(lambda t, p, k, T, P: t * p, first), 'add tex+constant': rgb(lambda t, p, k, T, P: t + k, first),
    'add signed': rgb(lambda t, p, k, T, P: t + p - .5, first), 'subtract tex-primary': rgb(lambda t, p, k, T, P: t - p, first),
    'interpolate tex primary constant': rgb(lambda t, p, k, T, P: t * k + p * (1 - k), first), 'interpolate alpha of tex': rgb(lambda t, p, k, T, P: t * T[3] + p * (1 - T[3]), first),
    'dot3 rgb': rgb(lambda t, p, k, T, P: dot(T, P), first), 'dot3 rgba': lambda T, P: clamp([dot(T, P)] * 4),
    'replace scale 2': rgb(lambda t, p, k, T, P: 2 * t, first), 'replace scale 4': rgb(lambda t, p, k, T, P: 4 * t, first), 'modulate scale 4': rgb(lambda t, p, k, T, P: 4 * t * p, first),
    'no texture': lambda T, P: P,
}

if __name__ == '__main__':
    rnd = random.Random(1); good = bad = 0
    for name, regs, _ in steps(sys.argv[1]):
        code = {int(k[1:], 16): v for k, v in regs.items() if isinstance(k, str) and k[0] == 'i'}
        table = {int(k[1:], 16): v for k, v in regs.items() if isinstance(k, str) and k[0] == 't' and k != 'table at'}
        const = {int(k[1:], 16): struct.unpack('<4f', struct.pack('<4I', *v)) for k, v in regs.items() if isinstance(k, str) and k[0] == 'c' and k != 'code at'}
        fog = name.startswith('fog')
        if name not in EXPECTED and not fog: print('     no formula for', name); continue
        worst = 0
        for _ in range(200):
            T = [rnd.random() for _ in range(4)]; P = [rnd.random() for _ in range(4)]; f = rnd.random()
            try: got = Run(code, table, const, {1: P, 2: [0, 0, 0, 1], 3: [f, f, f, f]}, lambda at: T).go(0x1c8).v[1]
            except NotImplementedError as e: got = str(e); break
            want = [f * T[i] + (1 - f) * FOG[i] for i in range(3)] + [None] if fog else EXPECTED[name](T, P)
            worst = max([worst] + [abs(g - w) for g, w in zip(got, want) if w is not None])
        ok = not isinstance(got, str) and worst < 1e-6; good += ok; bad += not ok
        print('GOOD' if ok else 'BAD ', name, '' if ok else got if isinstance(got, str) else 'differs by %.3g: %s instead of %s' % (worst, got, want))
    print(good, 'good,', bad, 'bad')
