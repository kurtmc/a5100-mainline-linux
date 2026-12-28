"""Read a recording of tools/live_still.py. As a module: load(DIR) gives the writes as a numpy table and the names of the tasks.

still_log.py DIR summary              marks, writes per 100 ms and per block
still_log.py DIR show FROM TO [HEX MASK]   writes between two times in ms after the full press, only addresses with (address & MASK) == HEX"""
import re, sys
import numpy as np
LINK = 0x43541000
SIZE = {0: 4, 1: 2, 2: 1}
def load(d):
    w = np.fromfile(d + '/writes.bin', '<u4').reshape(-1, 6); order = np.argsort(w[:, 0] & 0x3fffffff, kind='stable'); w = w[order]; t = (w[:, 0] & 0x3fffffff).astype(np.int64)
    marks = {int(r[2]): int(r[0] & 0x3fffffff) for r in w if r[1] == 4}; press = marks[3]
    out = np.zeros(len(w), dtype=[('us', 'f8'), ('size', 'u1'), ('at', 'u4'), ('value', 'u4'), ('pc', 'u4'), ('lr', 'u4'), ('task', 'u4'), ('cpu', 'u1'), ('irq', 'u1')])
    out['us'] = (t - press) / 2; out['size'] = np.array([4, 2, 1, 0])[w[:, 0] >> 30]
    for i, n in ((1, 'at'), (2, 'value'), (3, 'pc'), (4, 'lr')): out[n] = w[:, i]
    out['task'] = w[:, 5] & ~np.uint32(7); out['cpu'] = w[:, 5] & 3; out['irq'] = w[:, 5] >> 2 & 1
    names = {int(a, 16): b for a, b in re.findall(r'task ([0-9a-f]+) (.*)', open(d + '/trace.txt').read())}
    return out[out['at'] != 4], names, {k: (v - press) / 2 for k, v in marks.items()}
def place(v):
    v = int(v) & ~1
    return '%x' % (v - LINK) if LINK <= v < LINK + 0x630000 else 'm%x' % v if 0x3f000000 <= v < 0x40000000 else 'k%x' % v
def line(r, names): return '%10.1f cpu%d%s %-15s %08x %s %-8x < %-8s %s' % (r['us'] / 1000 if 0 else r['us'], r['cpu'], '!' if r['irq'] else ' ', names.get(int(r['task']), '%x' % r['task'])[:15], r['at'], {4: 'w', 2: 'h', 1: 'b'}[int(r['size'])], r['value'], place(r['pc']), place(r['lr']))
if __name__ == '__main__':
    w, names, marks = load(sys.argv[1])
    if sys.argv[2] == 'summary':
        print('marks (ms after the full press):', {k: round(v / 1000, 1) for k, v in marks.items()}); ms = w['us'] / 1000; lo, hi = int(ms.min() // 100), int(ms.max() // 100) + 1
        blocks = np.unique(w['at'] >> 16); print('block     ' + ' '.join('%5d' % (k * 100) for k in range(lo, hi)))
        for b in blocks:
            h = np.histogram(ms[w['at'] >> 16 == b], bins=[k * 100 for k in range(lo, hi + 1)])[0]; print('%04x0000  ' % b + ' '.join('%5d' % n if n else '    .' for n in h))
    else:
        a, b = float(sys.argv[3]) * 1000, float(sys.argv[4]) * 1000; want, mask = (int(sys.argv[5], 16), int(sys.argv[6], 16)) if len(sys.argv) > 6 else (0, 0)
        for r in w[(w['us'] >= a) & (w['us'] < b) & ((w['at'] & mask) == want)]: print(line(r, names))
