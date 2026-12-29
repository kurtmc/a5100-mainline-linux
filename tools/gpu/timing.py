#!/usr/bin/env python3
"""Finds timing rules of the pixel programs on the real chip: timing.py [SECONDS [SEED [KEPT]]]

Makes random programs that obey the rules in obeys(). Each is drawn twice, as it is and with many empty places between its instructions.
If the two pictures differ, there is a rule that obeys() does not know. Such a program is made as small as possible and printed."""
import os, random, sys, time
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)), os.path.dirname(os.path.dirname(os.path.abspath(__file__)))]
import pixel
from explore import Program

R, V, WIDE = ['r%d' % i for i in range(6)], ['v%d' % i for i in range(1, 6)], 6
CONSTANTS = {i: (.3 + .1 * i,) * 4 for i in range(7)} | {7: (.25,) * 4}


def obeys(p):
    """An instruction is (operation, result, operand, operand) or None for an empty place"""
    written = {}
    for n, i in enumerate(p):
        if not i: continue
        reads = {x for x in i[2:4] if x and x[0] == 'v'}
        if len(reads) > 1: return False
        for x in reads:
            if n < written.get(x, -9) + 2: return False
        before = [p[n - k] if n >= k else None for k in (1, 2, 3)]; wrote = [q and q[1][0] == 'v' for q in before]
        if reads and i[1] in i[2:4] and wrote[1]: return False
        if reads and wrote[0] and (wrote[1] or (wrote[2] and any(x and x[0] == 'v' for x in before[0][2:4]))): return False
        if i[1][0] == 'v': written[i[1]] = n
    return True


def some(rnd, length):
    p = []
    while sum(map(bool, p)) < length:
        a, b = rnd.choice(R + V * 2), rnd.choice(R + V); op = rnd.choice(['mul', 'mul', 'add', 'max', 'mov'])
        if op == 'mul' or a[0] == b[0] == 'v': op, b = 'mul', 'c%d' % rnd.randrange(7)
        i = (op, rnd.choice(R + V * 2), a, None if op == 'mov' else b, rnd.choice(['xyzw', 'xyzw', 'xyz', 'xy', 'z']), rnd.choice(['xyzw', 'xyzw', 'yzxw', 'xxxx']))
        while not obeys(p + [i]): p.append(None)
        p.append(i)
    return p


def program(p, outputs, wide):
    q = Program().op('mov', 'r7', 'v1.xyzw').nops(WIDE)
    for n, x in enumerate(R + V): q.op('mul', x, 'r7.xyzw', 'c%d.xyzw' % (n % 7)).nops(WIDE)
    for i in p:
        if i: q.op(i[0], i[1] + '.' + i[4], i[2] + '.' + i[5], i[3] and i[3] + '.xyzw')
        if wide or not i: q.nops(WIDE if wide else 1)
    q.nops(WIDE)
    for k, x in zip('xyz', outputs): q.op('mul', 'r7.' + k, x + '.' + k * 4, 'c7.xyzw').nops(WIDE)
    return q.out('r7.xyz1')


def wrong(chip, tests):
    """For each (program, outputs) the number of pixels that differ"""
    ps = chip.pictures([program(p, o, w).code for p, o in tests for w in (True, False)], **Program.loads(CONSTANTS))
    if None in ps: raise SystemExit('the chip did not finish')
    return [sum(max(abs((x >> s & 255) - (y >> s & 255)) for s in (0, 8, 16)) > 1 for x, y in zip(ps[n], ps[n + 1])) for n in range(0, len(ps), 2)]


def smaller(chip, p, outputs):
    """Empties places, then takes places out, as long as the pictures still differ"""
    while True:
        tries = [p[:n] + [None] + p[n + 1:] for n in range(len(p)) if p[n]] + [p[:n] + p[n + 1:] for n in range(len(p)) if not p[n]]
        tries = [t for t in tries if obeys(t)]
        for n in range(0, len(tries), 6):
            some = tries[n:n + 6]; hit = [t for t, w in zip(some, wrong(chip, [(t, outputs) for t in some])) if w > 20]
            if hit: p = hit[0]; break
        else: return p


def text(p): return '; '.join('%s %s.%s = %s.%s%s' % (i[0], i[1], i[4], i[2], i[5], ', ' + i[3] if i[3] else '') if i else '-' for i in p)


def main():
    seconds, seed = float((sys.argv[1:] or ['30'])[0]), int((sys.argv[2:] or ['1'])[0])
    chip, rnd, tried, found, count, end = pixel.Chip('arithmetic', int((sys.argv[3:] or ['7'])[0])), random.Random(seed), 0, {}, 0, time.time() + seconds
    # A register that was set has to show the varying times its constant, or the tests are worth nothing
    codes = [Program().op('mul', 'r0', 'v1.xyzw', 'c%d.xyzw' % n).nops(4).out('r0.xyz1').code for n in (0, 6)]
    for picture, scale in zip(chip.pictures(codes, **Program.loads(CONSTANTS)), (.3, .9)):
        for x, y in ((3, 5), (90, 7), (50, 60)):
            got = picture[96 * y + x]; want = [(x + .5) / 96 * scale * 255, (y + .5) / 64 * scale * 255]
            if abs((got & 255) - want[0]) > 1.5 or abs((got >> 8 & 255) - want[1]) > 1.5: raise SystemExit('the set-up is wrong: %08x instead of %s' % (got, want))
    while time.time() < end and len(found) < 12:
        tests = []
        for _ in range(8):
            p = some(rnd, 14); outputs = rnd.sample(sorted({i[1] for i in p if i}), 3); tests.append((p, outputs))
        tried += len(tests)
        for (p, o), w in zip(tests, wrong(chip, tests)):
            if w <= 20 or time.time() > end: continue
            count += 1; s = text(smaller(chip, p, o)); found[s] = found.get(s, 0) + 1; print('%4d pixels  %s   -> %s' % (w, s, ' '.join(o)), flush=True)
    print('%d programs, %d wrong, %d kinds of errors' % (tried, count, len(found)))


if __name__ == '__main__': main()
