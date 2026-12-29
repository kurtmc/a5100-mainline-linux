#!/usr/bin/env python3
"""Is isa.py right about comparisons, select, if, reciprocal, root, power and address registers? Runs the vertex program recorded from light.gl in the simulator and compares its colours with the lighting formula of the OpenGL ES 1.1 specification."""
import math, os, random, struct, sys
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)), os.path.dirname(os.path.abspath(__file__)) + '/..']
from compare import steps
from isa import Run

SCENE = (.05, .1, .15); GLOW = (.02, .04, .06); MATERIAL = ((.3, .5, .7), (.8, .6, .4), (.5, .9, .6)); LIGHT = ((.2, .3, .1), (.9, .7, .8), (.6, .8, 1.)); SHINE = 5.0
SUN = (.3, .4, .87, 0.); LAMP = (.5, .6, 1.5, 1.); DOWN = (-.3, -.4, -1.)
dot = lambda a, b: sum(x * y for x, y in zip(a, b))
def unit(a): n = math.sqrt(dot(a, a)); return [x / n for x in a]


def colour(name, P, N):
    lights = [w for w in ('lamp', 'sun') if w in name]
    if 'normalize' in name: N = unit(N)
    if 'twoside' in name and dot([-x for x in P], N) < 0: N = [-x for x in N]
    out = [g + m * s for g, m, s in zip(GLOW, MATERIAL[0], SCENE)]
    if 'no light' in name: return out
    for w in lights:
        at = SUN if w == 'sun' else LAMP; L = [a - (p if at[3] else 0) for a, p in zip(at, P)]; d = math.sqrt(dot(L, L)); L = unit(L); f = 1.0
        if w == 'lamp' and 'attenuation' in name: f /= .7 + .2 * d + .3 * d * d
        if w == 'lamp' and 'spot' in name: c = dot([-x for x in L], unit(DOWN)); f *= c ** 3 if c > math.cos(25) else 0     # the library takes the 25 degrees for radians
        nl = max(0, dot(N, L)); H = unit([L[0], L[1], L[2] + 1]); s = max(0, dot(N, H)) ** SHINE if nl > 0 else 0
        out = [o + f * (MATERIAL[0][i] * LIGHT[0][i] + nl * MATERIAL[1][i] * LIGHT[1][i] + s * MATERIAL[2][i] * LIGHT[2][i]) for i, o in enumerate(out)]
    return out


def check(recorded, show=False, points=200):
    rnd = random.Random(2); good = bad = 0
    for name, regs, _ in recorded:
        part = lambda c: {int(k[1:], 16): v for k, v in regs.items() if isinstance(k, str) and k[0] == c and ' ' not in k}
        const = {k: struct.unpack('<4f', struct.pack('<4I', *v)) for k, v in part('c').items()}; worst = (0,)
        try:
            for _ in range(points):
                P = [rnd.uniform(-1, 1) for _ in range(3)] if rnd.random() < .5 else [LAMP[i] + k * DOWN[i] + rnd.uniform(-.1, .1) for k in [rnd.uniform(.5, 2)] for i in range(3)]; N = [rnd.uniform(-1, 1) for _ in range(3)]
                got = Run(part('i'), part('t'), const, {0: P + [1.0], 1: [1.0] * 4, 4: N + [1.0]}).go(0).v[1][:3]; want = colour(name, P, N)
                worst = max(worst, (max(abs(g - w) for g, w in zip(got, want)), got, want, P, N))
                if worst[0] > 1e-5: break
        except (NotImplementedError, RuntimeError, KeyError, OverflowError) as e: worst = (9, repr(e))
        ok = worst[0] < 1e-5; good += ok; bad += not ok
        if show: print('GOOD' if ok else 'BAD ', name, '' if ok else worst)
    return good, bad


def attempt(which):
    (a, f), (b, g), skip, turn = which; f, g = TESTS[f], TESTS[g]
    Run.compare = {1: f, 3: g, 4: Run.compare[4]}; Run.enter = staticmethod(lambda w: w != skip); Run.select = staticmethod(lambda c, p, q: p if c != turn else q)
    return '1 is %s, 3 is %s, "if" %s, select takes the %s' % (a, b, 'skips' if skip else 'enters', 'second' if turn else 'first'), check(RECORDED, points=25)


TESTS = {'gt': lambda p, q: p > q, 'ge': lambda p, q: p >= q, 'lt': lambda p, q: p < q, 'le': lambda p, q: p <= q, 'ne': lambda p, q: p != q}

if __name__ == '__main__':
    RECORDED = [(name, dict(regs), None) for name, regs, _ in steps(sys.argv[1])]
    if len(sys.argv) > 2:       # try the other meanings: does the test tell them apart?
        import itertools, multiprocessing
        with multiprocessing.get_context('fork').Pool(6) as pool:
            names = [(n, n) for n in TESTS]
            for text, r in sorted(pool.imap_unordered(attempt, itertools.product(names, names, (False, True), (False, True))), key=lambda x: -x[1][0])[:6]: print(text, '%d good, %d bad' % r)
    else: print('%d good, %d bad' % check(RECORDED, True))
