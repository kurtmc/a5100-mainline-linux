"""Print what the loader's check recorded just before the switch (mainline/nloader/check.h): live_check.py FILE [STAGE] [all]
Without STAGE: one line per stage, with how often each register changed. With STAGE (1 to 5): every change with its time in ms. 'all' also shows the two sync registers."""
import collections, struct, sys
NAMES = {0xfc080104: 'group status', 0xfc080108: 'group enable', 0xfc0a2210: 'START', 0xfc0a2218: 'start error', 0xfc02a00c: 'sync mask', 0xfc088300: 'sensor message', 0xfc0100f0: 'frame', 0xfc0100f8: 'front end', 0xfc0100fc: 'request',
         0xfc01ff00: 'event waiting', 0xf3120038: 'sensor link', 0xf3c30004: 'sync status', 0xf3c30030: 'frame pulse'}
STAGES = {1: 'Sony running', 2: 'all stopped, nothing written', 3: 'my loop (cg2t)', 4: 'my loop with timing (cG2t)', 5: 'my loop with the sensor message', 6: 'end'}
def load(raw):
    """Returns (entries lost, {stage: [(ms since the stage began, key, value)]}), or None if the check did not run."""
    if len(raw) < 16: return None
    magic, count, lost, _ = struct.unpack_from('<4I', raw)
    if magic != 0x4b434843 or count > (0x8000 - 16) // 12: return None
    stages, at, begin = collections.OrderedDict(), None, 0
    for t, key, v in struct.iter_unpack('<3I', raw[16:16 + 12 * count]):
        if key == 0xffffff00: at, begin = v, t; stages[at] = []; continue
        stages[at].append((((t - begin) & 0xffffffff) / 2000, key, v))
    return lost, stages
def name(key): return NAMES.get(key) or ('event' if key == 0xffffff01 else 'sync %d' % (key & 15) if key >> 4 == 0xffffff1 else '%x' % key)
def summary(raw):
    got = load(raw)
    if not got: return 'the check did not run'
    lost, stages = got; out = ['entries lost: %d' % lost]
    for s, rows in stages.items():
        if not rows: continue
        n = collections.Counter(name(k) if k != 0xffffff01 else 'event %d' % v for _, k, v in rows); starts = sum(k == 0xfc0a2210 and v >> 16 & 1 for _, k, v in rows)
        out.append('%d %s, %.0f ms: START ran %d times | %s' % (s, STAGES.get(s), rows[-1][0], starts, ', '.join('%s %d' % x for x in sorted(n.items()))))
    return '\n'.join(out)
if __name__ == '__main__':
    raw = open(sys.argv[1], 'rb').read()
    if len(sys.argv) < 3: print(summary(raw)); sys.exit()
    got = load(raw)
    if not got: sys.exit('the check did not run')
    for ms, key, v in got[1].get(int(sys.argv[2]), []):
        if 'all' in sys.argv or key not in (0xf3c30004, 0xfc01ff00): print('%9.3f  %-15s %x' % (ms, name(key), v))
