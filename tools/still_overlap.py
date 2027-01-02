"""Is everything that goes on at the same time in a photo of ours also at the same time in Sony's software? Run it after each change of photo.h, liveview.h, shutter.h or still_replay.py. Ends with 1 if not.

still_overlap.py STILL1 STILL2 MEMORY [wrong] [all]
STILL1, STILL2   recordings of tools/live_still.py: three photos, each developed while live view comes back and runs
MEMORY           Sony's lists for the correction, 0x96100000 and up, as live view finds them
wrong            lets live view correct pictures while the first pass of the development runs. Sony's software never did, so this has to find it
all              prints what was compared, not only what is missing

It builds mainline/initramfs/overlap_test.c, which has the camera's real program and a camera that only exists there, and lets it take photos at every moment of live view's cycle, with short and long times and with both shutters. All writes to registers come
out with their time. In them and in the recordings it finds the same things:
 the development: the first pass over the raw picture, the three strips, and the pauses before, between and after them, when none of its units works and only the processor writes to them
 live view's units: the capture of a raw picture, the engine that writes it, the correction, the converter to the small picture. Each is busy from the write that starts it to the one that acknowledges its end
 the power chip: its messages, counted from the start of the talk, and live view's end, the light, the setup of the picture, the readout
Then each of these has to be in the recordings:
 1. each register that live view or the way back to it writes in a part of the development was written in the same part by something else than the development. The value of a register that has only a few small ones counts, too
 2. each unit that is busy in a part of the development was busy in that part, and in the moment when the first pass or a strip begins or ends
    In a pause it is enough if it was in any part: two units cannot disturb each other when one of them rests
 3. each register that both write was written by both in one development
 4. each message to the power chip was sent in the same part of the photo, or when live view had stopped, as in all photos of ours so far. The questions while a long light falls were not in the recordings, so photos over 1/16 s do not count here
 5. the development and live view never use the same link. Units send pictures to each other through numbered links inside the chip. Two pictures on one link damage both, and nothing says so
 6. only the registers in PLACES lead a unit of a photo to memory, with the places of ring.h. Two photos in a row had their own ones in the recordings, too. Which of ours were not among those is said
 7. what follow.ops leaves out because the last photo has set it is written by nothing but the lists of photos
 8. while the next photo is taken, the development of the last one writes to its units only in those parts of it in which it did in the recording: when the lines are read. In all others a strip ran and nobody touched it
Photos without a picture are among them: there one wait of the capture never ends, before the light, between light and dark, and while the lines are read. Then the program itself checks that the power chip hears all of its talk and that the next photo works.
4 and 8 do not count for these, as they have no parts to compare. Their capture ends at once, beside the development of the photo before. That was not recorded, its writes are listed.
The same for developments in the middle of live view, for raw pictures that wait (ring.h).
Without the development beside live view, and without the talk beside both (photo_together = 0), nothing of this may be at the same time.
What the hardware copied by itself for Sony's software was not recorded, so another write stands for it: 0xf3886074 for the DMA channel 0xf0103000 of the correction, and the request 0xfc0100fc for the settings of the front end, which come right before it."""
import collections, os, re, shutil, subprocess, sys
sys.path.insert(0, 'tools')
import numpy as np, still_log
BUILD = 'build/overlap' + '-wrong' * ('wrong' in sys.argv)  # both can run at once
GO, PASS_END, STRIP = 0xf3100810, (0xf3100048, 0x2000000), 0xf3891200
UNITS = {  # start, end: (address, value). The capture begins with the setup of its last unit, and Sony's software and ours acknowledge the front end's event
    'capture': ((0xf3000410, 1), (0xfc01f01c, 0x4000000)), 'raw writer': ((0xf3000410, 1), (0xf3881000, 0xf0)), 'correction': ((0xf3886074, 0x38230247), (0xf3881000, 0xf000)), 'converter': ((0xf3040110, 1), (0xf3040004, 2))}
def link(a, v):
    """The link that a unit reads from or writes to, or None if this value names none"""
    return v >> 16 if a >> 24 == 0xf3 and a & 0xfff in (0x200, 0x280, 0x400) and v & 0x800 and not v & 0xfff0d7fc else None
def stands_for(a):
    """The register that was recorded instead of this one"""
    return 0xf3886074 if a >> 12 == 0xf0103 else 0xfc0100fc if 0xfc010100 <= a < 0xfc011d00 or 0xfc09a400 <= a < 0xfc09a900 else a
KNOWN = {  # not in the recordings, and why it is good all the same
    (0xf3002000, 0x10): 'acknowledges an interrupt of the capture together with two others. Sony writes it only when it came',
    (0xfc0a1be0, 0x1f): 'the last number of the curtain\'s table. 1e, 1f and 20 were recorded, one for each photo',
    (0xf3441200, 3): 'the reader of the screen. The kernel restarts another layer of it during photos since the first one'}
STOP, PORT_GO, PIN = (0xfc080108, 0), (0xf2405600, 0x38000000), lambda bank, on: 0xf2910044 + (bank << 8) + (0 if on else 4)
DEVELOPS = np.array([0xf310, 0xf311, 0xf389])
PLACES = {0xf30023a0: 'raw', 0xf3102220: 'raw', 0xf38912a0: 'developed'}  # written by the capture, read and written by the development
def places():
    """{'raw', 'developed': addresses that ring.h uses}"""
    text = open('mainline/initramfs/still.h').read() + open('mainline/initramfs/ring.h').read(); number = lambda p: int(re.search(p, text)[1], 16); raw, first = number(r'define RAW_AT\s+(0x[0-9a-f]+)'), number(r'define PICTURE\s+(0x[0-9a-f]+)')
    return {'raw': [raw + i * number(r'RAW_NEXT = (0x[0-9a-f]+)') for i in range(6)], 'developed': [first, number(r'spot_at\[SPOTS\] = { PICTURE, (0x[0-9a-f]+)u }')]}

class Photo:
    """One development with all that is written meanwhile. us, at, value: arrays. own: writes of the development"""
    def __init__(self, name, us, at, value, own, begin, end):
        q = (us >= begin) & (us <= end); self.name, self.us, self.at, self.value, self.own = name, us[q], at[q], value[q], own[q]
        d = [(t, a, v) for t, a, v, o in zip(self.us, self.at, self.value, self.own) if o]
        goes = [t for t, a, v in d if a == GO and v == 1]; ends = [t for t, a, v in d if (a, v) == PASS_END and t > goes[0]]; strips = []
        for e in ends[1:4]: strips.append((min(t for t, a, v in d if a == STRIP and v & 1 and t > (strips[-1][1] if strips else ends[0])), e))
        assert len(strips) == 3, name
        self.parts = [('pause', d[0][0], goes[0]), ('first pass', goes[0], ends[0]), ('pause', ends[0], strips[0][0])] + [('strip', *s) for s in strips] + [('pause', strips[i][1], strips[i + 1][0]) for i in (0, 1)]
        self.busy = {}
        for unit, (start, stop) in UNITS.items():
            spans = []; since = None
            for t, a, v in zip(us, at, value):
                if (a, v) == start and since is None: since = t
                elif (a, v) == stop and since is not None: spans.append((since, t)); since = None
            self.busy[unit] = spans
    def part(self, t): return next((p for p, a, b in self.parts if a <= t < b), None)
    def writes(self):
        """{part: {address: values}} of everything but the development"""
        r = collections.defaultdict(lambda: collections.defaultdict(set))
        for t, a, v, o in zip(self.us, self.at, self.value, self.own):
            if not o and self.part(t): r[self.part(t)][int(a)].add(int(v))
        return r
    def states(self):
        """(part, 'during' or 'at its begin' or 'at its end', unit) for each busy unit"""
        r = set()
        for p, a, b in self.parts:
            for unit, spans in self.busy.items():
                for f, t in spans:
                    if f < b and t > a: r.add((p, 'during', unit))
                    if p in ('first pass', 'strip'):
                        if f < a < t: r.add((p, 'at its begin', unit))
                        if f < b < t: r.add((p, 'at its end', unit))
        return r
    def links(self, develops):
        """{link: where it was named} of the units that develop, or of all others meanwhile"""
        r = {}
        for t, a, v in zip(self.us, self.at, self.value):
            if link(a, v) is not None and (a >> 16 in DEVELOPS) == develops and self.part(t): r.setdefault(int(link(a, v)), (int(a), self.part(t)))
        return r
    def shared(self): return set(self.at[self.own].tolist()) & set(self.at[~self.own].tolist())

def recorded(d, name, spans):
    w, _, _ = still_log.load(d); us, at, value = w['us'], w['at'].astype(np.int64), w['value'].astype(np.int64)
    own = np.isin(at >> 16, DEVELOPS) & (at != 0xf3100038)  # live view's sync writes that one, too
    # A task that develops writes to blocks that others use, too: all it does within 0.3 ms of such a write is its own
    for task in np.unique(w['task'][own]):
        t = us[own & (w['task'] == task) & (w['irq'] == 0)]; mine = (w['task'] == task) & (w['irq'] == 0)
        if len(t): i = np.clip(np.searchsorted(t, us), 1, max(len(t) - 1, 1)); near = np.minimum(abs(us - t[np.clip(i - 1, 0, len(t) - 1)]), abs(us - t[np.clip(i, 0, len(t) - 1)])) < 300; own = own | (mine & near)
    return [Photo('%s, photo %d' % (name, i + 1), us, at, value, own, a * 1000, b * 1000) for i, (a, b) in enumerate(spans)]

def talk(us, at, value):
    """{(before or after the light, number of the message): parts of the photo} for each talk without the flash"""
    r = collections.defaultdict(set); n = None; part = None; stopped = -1e9
    for t, a, v in zip(us, at, value):
        if (a, v) == STOP: stopped = t
        if a == PIN(10, True) and v == 8: n, part = 0, 'live view' if t - stopped > 20000 else 'live view has stopped'
        elif n is None: continue
        elif (a, v) == STOP and part == 'live view': part = 'live view has stopped'
        elif a == PIN(7, True) and v == 0x8000: part = 'light'
        elif a == PIN(10, False) and v == 8 and part == 'light': part = 'setup'
        elif a == PIN(7, True) and v == 0x2000: n, part = 100, 'readout'
        elif a == PIN(7, False) and v == 0x2000 and part == 'readout': n = None
        elif (a, v) == PORT_GO: n += 1; r[n].add(part)
    return r

def beside(us, at, value):
    """The parts of a photo in which the development of the photo before it writes to its units"""
    part, frames, r = None, 0, set()
    for a, v in zip(at, value):
        if (a, v) == STOP: part, frames = "the front curtain's setup", 0
        elif part and (a, v) == (0xf3120210, 1): frames += 1; part = "the light and the picture's setup" if frames == 1 else 'the start of the picture'
        elif frames == 2 and (a, v) == (0xf302042c, 0x100003f): part = 'the readout'
        elif frames == 2 and (a, v) == (0xf3881000, 0xf0): part = None
        elif part and a >> 16 in DEVELOPS and a != 0xf3100038: r.add(part)
    return r

def ours(memory, wrong):
    """Traces of the program itself"""
    os.makedirs(BUILD, exist_ok=True); lists = BUILD + '/lists'
    subprocess.run([sys.executable, 'tools/still_replay.py', sys.argv[1], lists], check=True, stdout=subprocess.DEVNULL)
    if wrong:  # mark 15, the end of the first pass, moves to the first entry
        o = np.fromfile(lists + '/develop.ops', '<u4').reshape(-1, 4); i = int(np.flatnonzero((o[:, 0] == 10) & (o[:, 3] == 15))[0]); m = o[i].copy(); m[1] = 0; np.concatenate([o[:1], [m], o[1:i], o[i + 1:]]).astype('<u4').tofile(lists + '/develop.ops')
    with open(BUILD + '/mem', 'wb') as f: f.truncate(1 << 32); f.seek(0x96100000); f.write(open(memory, 'rb').read()); f.seek(0x93022000); f.write(b'\x80\x60' * (640 * 360))
    subprocess.run(['gcc', '-O2', '-w', '-DSIMULATE', '-DMEM="%s/mem"' % BUILD, '-o', BUILD + '/test', 'mainline/initramfs/overlap_test.c', '-lm'], check=True)
    written = lambda name: {int(x[2]) for x in np.fromfile(lists + name, '<u4').reshape(-1, 4) if x[0] < 8}; left_out = written('/shutter.ops') - written('/follow.ops'); assert len(left_out) > 1400
    cases = [(7, 20000, 0, str(at), str(at + 700)) for at in range(1500, 1540, 3)] + [(7, light, 0, '1500', '%d' % (2300 + light // 1000)) for light in (1000, 5000, 9000, 13000, 100000, 500000)] + [(7, 20000, 400, '1500', '2300'), (7, 20000, 250, '1510', '2300')]
    cases += [(15, light, 0, 'ring', str(at), str(at + 1), str(at + 2), str(at + 3 + more)) for light in (1000, 5000, 9000, 20000, 60000) for at, more in ((1500, 0), (1507, 0), (1514, 980), (1521, 990), (1528, 1000), (1535, 1010))]
    cases += [(0, 20000, 0, '1500', '2300')] + [(7, 20000, 0, 'ring', '1500', *('d%d' % (1950 + 403 * i + at) for i in range(5)), '%d' % (4200 + at)) for at in range(0, 40, 4)]
    row = lambda ring: ('ring', '1500', '1501', '1502', '1503') if ring else ('1500', '2300', '3100')
    cases += [(15, light, 0, *row(ring), 'REFUSE=%d,%d' % (photo, wait)) for light, wait in ((10000, 1), (10000, 3), (10000, 5), (10000, 6), (10000, 8), (10000, 13), (60000, 2), (60000, 4)) for photo, ring in ((2, True), (1, False))]
    for n, c in enumerate(cases):
        trace = BUILD + '/trace'; refuse = dict(x.split('=') for x in map(str, c) if '=' in x)
        r = subprocess.run([BUILD + '/test', lists] + [str(x) for x in c if '=' not in str(x)], env={**os.environ, 'TRACE': trace, **refuse, **({'WRONG': '1'} if wrong else {})}, capture_output=True, text=True, errors='replace')
        said = [l for l in r.stdout.split('\n') if 'times:' in l]
        if r.returncode: sys.exit('photos %s: the program did something wrong\n%s%s' % (c, r.stdout[-600:], r.stderr[-300:]))
        t = np.loadtxt(trace, dtype=np.int64, converters={3: lambda x: int(x, 16), 4: lambda x: int(x, 16)}, encoding=None); us, who, at, value = t[:, 0].astype(float), t[:, 1], t[:, 3], t[:, 4]; photos = []
        # With "ring" the next photo can begin before this one is developed, and a raw picture can be developed without a photo: there each development has its own mark
        begins = us[who == (41 if 'ring' in c else 40)]; q = who < 30; u, w, a, v = us[q], who[q], at[q], value[q]; develops = u[w == 10]
        for o, e in zip(begins, [*begins[1:], 1e12]): mine = develops[(develops >= o) & (develops < e)]; photos += [Photo('ours', u, a, v, w == 10, o, mine[-1])] if len(mine) or not refuse else []
        if len(photos) != len(said) + sum(str(x)[0] == 'd' for x in c): sys.exit('photos %s: %d developments, and %d photos' % (c, len(photos), len(said)))
        k = np.isin(who, (1, 30)); yield c, said, photos, talk(us[k], at[k], value[k]), {(int(a), int(w)) for w, a in zip(who, at) if w not in (1, 30, 40, 41) and int(a) in left_out}, set() if refuse else beside(*(x[np.isin(who, (1, 10))] for x in (us, at, value)))

if __name__ == '__main__':
    wrong, everything = 'wrong' in sys.argv[4:], 'all' in sys.argv[4:]
    sony = recorded(sys.argv[1], 'still1', ((97.1, 380.3), (397.1, 654))) + recorded(sys.argv[2], 'still2', ((257, 546),)); known = collections.defaultdict(lambda: collections.defaultdict(set)); where = collections.defaultdict(set)
    for p in sony:
        for part, l in p.writes().items():
            for a, v in l.items(): known[part][a] |= v; known['pause'][a] |= v
        for s in p.states(): where[s].add(p.name); where['pause', 'during', s[2]].add(p.name)
    values = collections.defaultdict(set)
    for d in sys.argv[1:3]:
        w, _, _ = still_log.load(d)
        for a, v in set(zip(w['at'].tolist(), w['value'].tolist())): values[a].add(v)
    shared = set().union(*(p.shared() for p in sony)); talks = collections.defaultdict(set)
    for d, a, b in ((sys.argv[1], 0, 104), (sys.argv[1], 300, 404)):
        w, _, _ = still_log.load(d); w = w[(w['us'] >= a * 1000) & (w['us'] < b * 1000)]
        for n, parts in talk(w['us'], w['at'].astype(np.int64), w['value'].astype(np.int64)).items(): talks[n] |= parts
    for p in sony: assert p.links(True) and p.links(False) and not set(p.links(True)) & set(p.links(False)), p.name
    place = {k: set() for k in ('raw', 'developed')}; allowed = places()
    bad = collections.OrderedDict(); seen = collections.Counter(); took = []; registers = collections.defaultdict(list); excused, early = set(), set()
    def miss(what, c): bad.setdefault(what, c)
    w, _, _ = still_log.load(sys.argv[1]); parts_beside = beside(w['us'], w['at'].astype(np.int64), w['value'].astype(np.int64)); assert parts_beside == {'the readout'}, parts_beside
    for c, said, photos, said_to, lost, meanwhile in ours(sys.argv[3], wrong):
        took += [(c, l) for l in said]
        for part in meanwhile: seen['the development writes during %s' % part] += 1
        for part in meanwhile - parts_beside: miss("the development writes during %s of the next photo, Sony: %s" % (part, ' and '.join(sorted(parts_beside))), c)
        for a, who in lost: miss('%08x is left out by follow.ops, but %d writes it between two photos' % (a, who), c)
        for p in photos:
            for part, l in p.writes().items():
                for a, v in l.items():
                    if a < 0xf0000000: continue  # a list in memory
                    seen['registers, ' + part] += 1; new = v & values[a] - known[part][a]
                    if stands_for(a) not in known[part]: registers[part, a >> 8].append((a, 'any', c))
                    elif {(a, x) for x in new} <= set(KNOWN): excused.update((a, x) for x in new)
                    elif 'REFUSE' in str(c) and len(values[a]) < 5 and new: early.add(a)
                    elif len(values[a]) < 5 and max(values[a]) < 0x20000 and new: registers[part, a >> 8].append((a, ' '.join('%x' % x for x in sorted(new)), c))
            for s in p.states():
                seen[s] += 1
                if s not in where: miss('%s: the %s is busy %s' % (s[0], s[2], s[1]), c)
            for a in p.shared() - shared: miss('%08x is written by both' % a, c)
            for t, a, v in zip(p.us, p.at, p.value):
                if int(a) in PLACES:
                    k = PLACES[int(a)]; to = int(v) + (0x80000000 if k == 'developed' else 0); base = max((x for x in allowed[k] if x <= to), default=0); place[k].add(base)
                    if to - base >= 0x3000: miss('%08x leads to %08x, which is no place for a %s picture' % (a, to, k), c)
            own, others = p.links(True), p.links(False)
            for n in set(own) & set(others): miss('link %d is used by the development (%08x) and by live view (%08x) in a %s' % (n, own[n][0], *others[n]), c)
        for n, parts in said_to.items():
            for part in parts if c[1] <= 62500 and 'REFUSE' not in str(c) else ():
                seen['message %d, %s' % (n, part)] += 1
                if part not in talks[n] and part != 'live view has stopped': miss('message %d to the power chip: %s, Sony: %s' % (n, part, ' or '.join(sorted(talks[n]))), c)
    if everything:
        for s, n in sorted(((str(k), v) for k, v in seen.items())): print('%6d  %s' % (n, s))
        for c, l in took: print(c, l)
    for (part, block), l in registers.items(): miss('%s: %s' % (part, ', '.join(sorted({'%08x = %s' % (a, v) for a, v, _ in l})[:6]) + (' and more' if len({x[:2] for x in l}) > 6 else '')), l[0][2])
    for s in sorted(where, key=str): print('%-10s %-13s %-10s busy: %s' % (*s, ', '.join(sorted(where[s])) + ('' if seen[s] else ' (not in ours)')))
    for a, k in PLACES.items():  # what Sony's software had there
        for d in sys.argv[1:3]:
            w, _, _ = still_log.load(d); place[k] -= {int(v) + (0x80000000 if k == 'developed' else 0) for v in w['value'][w['at'] == a]}
    for k, l in place.items(): print('places of %s pictures that were not recorded: %s' % (k, ' '.join('%08x' % x for x in sorted(l)) or 'none'))
    if early: print('the capture of a photo without a picture ends beside the development: %d registers in %s' % (len(early), ' '.join(sorted({'%05xxxx' % (a >> 12) for a in early}))))
    for a, v in sorted(excused): print('%08x = %x: %s' % (a, v, KNOWN[a, v]))
    for what, c in bad.items(): print('NOT IN THE RECORDINGS: %s   (first with %s)' % (what, ' '.join(map(str, c))))
    print('%d overlaps that Sony\'s software did not have' % len(bad) if bad else 'GOOD: %d photos, each overlap was recorded' % len(took)); sys.exit(bool(bad))
