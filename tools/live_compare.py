"""Compare the picture hardware's registers while Sony's live view ran with the same registers under mainline (build/live/take, from tools/live_takeover.py)."""
import collections, sys
sys.path.insert(0, 'tools')
import live_takeover as t
def load(name): s = t.sample(open('%s/%s.bin' % (t.OUT, name), 'rb').read()); return {a: [r[i + 1] for r in s[1]] for i, a in enumerate(s[0])}, [r[0] for r in s[1]]
def brief(v): c = collections.Counter(v); return '%x' % v[0] if len(c) == 1 else '%d values, %d changes: %s' % (len(c), sum(a != b for a, b in zip(v, v[1:])), ' '.join('%x' % x for x, _ in c.most_common(6)))
if __name__ == '__main__':
    for n in sys.argv[1:] or ('regs', 'regs2'):
        a, ta = load(n); b, tb = load(n + '-mainline'); print('==', n, 'Sony %d rounds in %d ms, mainline %d rounds in %d ms' % (len(ta), ta[-1] // 1000, len(tb), tb[-1] // 1000))
        same = [r for r in a if len(set(a[r])) == len(set(b[r])) == 1 and a[r][0] == b[r][0]]; print('same and steady: %d of %d' % (len(same), len(a)))
        for r in sorted(a):
            if r not in same: print('%x  Sony %s  |  mainline %s' % (r, brief(a[r]), brief(b[r])))
        if n == 'regs': print('steady:', ' '.join('%x=%x' % (r, a[r][0]) for r in sorted(same) if a[r][0] and r >> 28 == 15 and r >> 16 != 0xf2a0))
