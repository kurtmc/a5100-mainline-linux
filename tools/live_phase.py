"""Where in the 40 ms picture cycle does each register change under Sony? Lays the samples of all runs over one picture, using the camera's own clock (f3c300e0) and the time of the last frame pulse (f3c30030).
live_phase.py [LIST] [PREFIX ..]   LIST is regs or regs2, prefixes are hex like f300. T = 0 is the frame pulse; the start fires 0.96 ms before it."""
import collections, glob, sys
sys.path.insert(0, 'tools')
import live_takeover as t
def fold(name):
    out = []
    for f in sorted(glob.glob('build/live/take[0-9]*/%s.bin' % name)):
        s = t.sample(open(f, 'rb').read())
        if not s or 0xf3c300e0 not in s[0] or 0xf3c30030 not in s[0]: continue
        ix = {a: i + 1 for i, a in enumerate(s[0])}
        for r in s[1]: out.append((((r[ix[0xf3c300e0]] - r[ix[0xf3c30030]]) & 0xffffffff) / 2000 % 40, f.split('/')[2], {a: r[i] for a, i in ix.items()}))
    return sorted(out, key=lambda x: x[0])
def runs(rows, a, width=.8):
    """Values over the cycle: [(from, to, {value: samples})], neighbours with the same values joined."""
    out = []
    for k in range(int(40 / width)):
        c = collections.Counter(r[2][a] for r in rows if k * width <= r[0] < (k + 1) * width and a in r[2])
        if not c: continue
        if out and set(out[-1][2]) == set(c): out[-1][1] = (k + 1) * width; out[-1][2].update(c)
        else: out.append([k * width, (k + 1) * width, c])
    return out
if __name__ == '__main__':
    name = sys.argv[1] if len(sys.argv) > 1 else 'regs'; rows = fold(name); pre = sys.argv[2:]
    print(len(rows), 'samples from', len({r[1] for r in rows}), 'runs')
    if rows:
        for a in rows[0][2]:
            if pre and not any(('%x' % a).startswith(p) for p in pre): continue
            vals = {r[2].get(a) for r in rows}
            if 1 < len(vals) <= 12: print('%x ' % a + '  '.join('%.1f-%.1f:%s' % (b, e, '/'.join('%x' % v for v, _ in c.most_common(3))) for b, e, c in runs(rows, a))[:420])
