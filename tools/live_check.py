"""Print what the loader's check recorded just before the switch (mainline/nloader/check.h): live_check.py FILE [STAGE] [all]
Without STAGE: one line per stage, with how often each register changed. With STAGE (1 to 5): every change with its time in ms. 'all' also shows the two sync registers."""
import collections, struct, sys
NAMES = {0xfc01f000: 'front end irq', 0xfc0a0014: 'event 9 bits', 0xfc0a0020: 'event 10 bits', 0xfc0100f4: 'front end f4', 0xfc080104: 'group status', 0xfc080108: 'group enable', 0xfc0a2210: 'START', 0xfc0a2218: 'start error', 0xfc02a00c: 'sync mask', 0xfc088300: 'sensor message', 0xfc0100f0: 'frame', 0xfc0100f8: 'front end', 0xfc0100fc: 'request',
         0xfc01ff00: 'event waiting', 0xf3120038: 'sensor link', 0xf3c30004: 'sync status', 0xf3c30030: 'frame pulse', 0xf3402028: 'half', 0xf3000410: 'capture', 0xf3020610: 'output', 0xf3000048: 'capture status', 0xf3120048: 'link status', 0xf3881000: 'writer done', 0xf38812a0: 'writer to'}
STEPS = ('sync', 'arm', 'set up', 'start chain', 'message', 'disarm', 'request', 'copy settings')
STAGES = {1: 'Sony running', 2: 'my loop takes over Sony\'s picture', 3: 'rest', 4: 'my loop from rest', 5: 'my loop from rest without the sensor message', 6: 'end', 7: 'freeze tests', 8: 'waiting for a good moment to stop Sony'}
def load(raw):
    """Returns (entries lost, {stage: [(ms since the stage began, key, value)]}), or None if the check did not run."""
    if len(raw) < 32: return None
    magic, count, lost = struct.unpack_from('<3I', raw)
    if magic != 0x4b434843 or count > (0x8000 - 32) // 12: return None
    stages, at, begin = collections.OrderedDict(), None, 0
    for t, key, v in struct.iter_unpack('<3I', raw[32:32 + 12 * count]):
        if key == 0xffffff00: at, begin = v, t; stages[at] = []; continue
        stages[at].append((((t - begin) & 0xffffffff) / 2000, key, v))
    return lost, stages
def name(key): return NAMES.get(key) or {0xffffff01: 'EVENT', 0xffffff02: 'STEP', 0xffffff03: 'interrupts', 0xffffff04: 'ready for us', 0xffffff05: 'FREEZE at us', 0xffffff06: 'RESULT', 0xffffff07: 'interrupt line'}.get(key) or '%x' % key
def text(key, v): return STEPS[v] if key == 0xffffff02 and v < len(STEPS) else '%d' % (v - (v >> 31 << 32)) if key in (0xffffff05, 0xffffff07) else '%x' % v
def freezes(rows):
    """One line for each freeze: what the front end did and which interrupts arrived, in ms after the start of that picture."""
    out, now = [], None
    for ms, key, v in rows:
        if key == 0xffffff05: now = {'us': v - (v >> 31 << 32), 'at': ms, 'irq': [], 'bad': None, 'fe': None}; continue
        if not now: continue
        rel = ms - now['at'] + now['us'] / 1000
        if key == 0xffffff07: now['irq'].append('%d@%.2f' % (v, rel))
        if key == 0xfc0a0020 and v and now['bad'] is None: now['bad'] = '%x@%.2f' % (v, rel)
        if key == 0xfc0100f8 and now['fe'] is None: now['fe'] = '%x@%.2f' % (v, rel)
        if key == 0xffffff06:
            good = v & 0xff00 == 0x100 and v >> 16 == 2
            out.append('  from %+.1f ms: %s | event 10: %s, front end: %s, result %x | %s' % (now['us'] / 1000, 'never got the processor' if v == 0xffffffff else 'fine' if good else 'SPOILED', now['bad'], now['fe'], v, ' '.join(now['irq']))); now = None
    return out
def summary(raw):
    got = load(raw)
    if not got: return 'the check did not run'
    lost, stages = got; out = ['entries lost: %d, freezes that held 0, 1, 2, 3 other processors: %d %d %d %d, still held: %d' % (lost, *struct.unpack_from('<4I', raw, 16), *struct.unpack_from('<I', raw, 12))]
    for s, rows in stages.items():
        if s == 7: out += ['7 ' + STAGES[7]] + freezes(rows); continue
        if not rows: continue
        n = collections.Counter('event %d' % v if k == 0xffffff01 else text(k, v) if k == 0xffffff02 else name(k) for _, k, v in rows); starts = sum(k == 0xfc0a2210 and v >> 16 & 1 for _, k, v in rows)
        out.append('%d %s, %.0f ms: START ran %d times | %s' % (s, STAGES.get(s), rows[-1][0], starts, ', '.join('%s %d' % x for x in sorted(n.items()))))
    return '\n'.join(out)
if __name__ == '__main__':
    raw = open(sys.argv[1], 'rb').read()
    if len(sys.argv) < 3: print(summary(raw)); sys.exit()
    got = load(raw)
    if not got: sys.exit('the check did not run')
    for ms, key, v in got[1].get(int(sys.argv[2]), []):
        if 'all' in sys.argv or key not in (0xf3c30004, 0xfc01ff00): print('%9.3f  %-15s %s' % (ms, name(key), text(key, v)))
