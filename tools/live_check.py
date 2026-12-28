"""Print what the loader's check recorded just before the switch (mainline/nloader/check.h): live_check.py FILE [STAGE] [all]
live_check.py shots FILE: compare the register shots. Without STAGE: one line per stage, with how often each register changed. With STAGE (1 to 5): every change with its time in ms. 'all' also shows the two sync registers."""
import collections, os, re, struct, sys
NAMES = {0xfc01f000: 'front end irq', 0xfc0a0014: 'event 9 bits', 0xfc0a0020: 'event 10 bits', 0xfc0100f4: 'front end f4', 0xfc080104: 'group status', 0xfc080108: 'group enable', 0xfc0a2210: 'START', 0xfc0a2218: 'start error', 0xfc02a00c: 'sync mask', 0xfc088300: 'sensor message', 0xfc0100f0: 'frame', 0xfc0100f8: 'front end', 0xfc0100fc: 'request',
         0xfc01ff00: 'event waiting', 0xf3120038: 'sensor link', 0xf3c30004: 'sync status', 0xf3c30030: 'frame pulse', 0xf3402028: 'half', 0xf3000410: 'capture', 0xf3020610: 'output', 0xf3000048: 'capture status', 0xf3120048: 'link status', 0xf3881000: 'writer done', 0xf38812a0: 'writer to'}
STEPS = ('sync', 'arm', 'set up', 'start chain', 'message', 'disarm', 'request', 'copy settings')
STAGES = {1: 'Sony running', 2: 'my loop takes over Sony\'s picture', 3: 'rest', 4: 'my loop from rest', 5: 'my loop from rest without the sensor message', 6: 'end'}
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
def name(key): return NAMES.get(key) or {0xffffff01: 'EVENT', 0xffffff02: 'STEP', 0xffffff03: 'interrupts', 0xffffff04: 'ready for us'}.get(key) or '%x' % key
def text(key, v): return STEPS[v] if key == 0xffffff02 and v < len(STEPS) else '%x' % v
def summary(raw):
    got = load(raw)
    if not got: return 'the check did not run'
    lost, stages = got; out = ['entries lost: %d' % lost]
    for s, rows in stages.items():
        if not rows: continue
        n = collections.Counter('event %d' % v if k == 0xffffff01 else text(k, v) if k == 0xffffff02 else name(k) for _, k, v in rows); starts = sum(k == 0xfc0a2210 and v >> 16 & 1 for _, k, v in rows)
        out.append('%d %s, %.0f ms: START ran %d times | %s' % (s, STAGES.get(s), rows[-1][0], starts, ', '.join('%s %d' % x for x in sorted(n.items()))))
    return '\n'.join(out)
def shots(raw):
    """Compare the registers of my first pictures with Sony's at the same two moments: only those that were the same in Sony's two pictures."""
    if len(raw) < 16: return 'no shots'
    magic, count, words = struct.unpack_from('<3I', raw)
    if magic != 0x544f4853 or count > 8: return 'no shots'
    a = [int(x, 16) + 4 * i for x, n in re.findall(r'\{ (0x\w+), (\d+) \}', open(os.path.dirname(os.path.abspath(__file__)) + '/../mainline/nloader/shots.h').read()) for i in range(int(n))]
    if len(a) != words: return 'the shots were made with another list'
    s = [struct.unpack_from('<%dI' % (words + 3), raw, 16 + k * 4 * (words + 3)) for k in range(count)]
    out = ['shot %d: stage %d, %d to %d us after the start' % (k, *x[:3]) for k, x in enumerate(s)]
    for phase in (0, 1):
        sony, mine = [x[3:] for x in s[phase::2] if x[0] == 1], [x[3:] for x in s[phase::2] if x[0] == 2]
        if len(sony) < 2: continue
        steady = [i for i in range(words) if sony[0][i] == sony[1][i]]
        for k, m in enumerate(mine): out.append("my picture %d, moment %d: %d of %d steady registers differ: %s" % (k + 1, phase + 1, sum(m[i] != sony[0][i] for i in steady), len(steady), ' '.join('%x=%x(Sony %x)' % (a[i], m[i], sony[0][i]) for i in steady if m[i] != sony[0][i])))
        if mine: out.append('  not steady under Sony, moment %d: %s' % (phase + 1, ' '.join('%x=%s' % (a[i], '/'.join('%x' % x[i] for x in sony + mine)) for i in range(words) if i not in steady)))
    return '\n'.join(out)
if __name__ == '__main__':
    if sys.argv[1] == 'shots': print(shots(open(sys.argv[2], 'rb').read())); sys.exit()
    raw = open(sys.argv[1], 'rb').read()
    if len(sys.argv) < 3: print(summary(raw)); sys.exit()
    got = load(raw)
    if not got: sys.exit('the check did not run')
    for ms, key, v in got[1].get(int(sys.argv[2]), []):
        if 'all' in sys.argv or key not in (0xf3c30004, 0xfc01ff00): print('%9.3f  %-15s %s' % (ms, name(key), text(key, v)))
