"""Make the lists that mainline/initramfs/still.c plays on the camera, from a recording of tools/live_still.py.

still_replay.py DIR OUT [pause]
OUT/capture.ops   a full-size raw picture at 0x97800000, without the mechanical shutter. The electronic front curtain begins the light for each line, reading the line ends it.
OUT/shutter.ops   the same with the mechanical shutter, which ends the light. Marks 200 to 205 are the places where mainline/initramfs/shutter.h talks to the power chip
OUT/follow.ops    the mechanical shutter again, for a photo that begins while the last one is still developed. Sony's second photo of a row leaves out the tables that the chip still has from the first one: no write to them was recorded beside a development
OUT/develop.ops   the raw picture at 0x97800000 to a 6000x4000 UYVY picture at 0xa9800000, in three strips
OUT/back.ops      from the end of a photo to live view, up to where liveview.h can go on. Mark 23: Sony begins with the development. From mark 21 on: what has to come before the first correction of a picture
pause             the development waits as long before its first strip as in the recording, not 23 ms less
OUT/table.bin     a table that the development reads from 0x952d3f00
An entry is four words: kind, time in us, address, value. Kinds: 4, 2, 1 write as many bytes, 8 wait until one of the bits is set, 9 wait until all are clear, 10 a mark for the log. After a wait the times count from there."""
import os, struct, sys
sys.path.insert(0, 'tools')
import numpy as np, still_log
WAIT, CLEAR, MARK = 8, 9, 10
CAPTURE = {0xf300, 0xf301, 0xf302, 0xf303, 0xf312, 0xf388, 0xf292, 0xfc01, 0xfc02, 0xfc04, 0xfc08, 0xfc09, 0xfc0a, 0xfc0b, 0xf280}
DEVELOP = {0xf310, 0xf311, 0xf389, 0xf280}
CLOCKS = {0xf3400044, 0xf3400244, 0xf3400048, 0xf3400240, 0xf3400040, 0xf3400050, 0xf3400058, 0xf3400250, 0xf3400054, 0xf3400254}  # of the two engines that write pictures to memory
LINKS = {0xf3402154, 0xf3402108, 0xf3402158, 0xf3402110}
STATUS = {  # what a handler clears first: register to read, bits
    (0xf302042c, 0x100003f): (0xf302042c, 0x1000000), (0xf302042c, 0x2003f00): (0xf302042c, 0x2000000), (0xf3000048, 0x4000000): (0xf3000048, 0x4000000), (0xf3000048, 0x8000000): (0xf3000048, 0x8000000),
    (0xf3100048, 0x1000000): (0xf3100048, 0x1000000), (0xf3100048, 0x2000000): (0xf3100048, 0x2000000), (0xf3881000, 0xf0): (0xf3881000, 0xf0), (0xf3891000, 0xf0): (0xf3891000, 0xf0),
    (0xfc0a0014, 0x80000): (0xfc0a0014, 0x80000), (0xfc0a0014, 0x1000000): (0xfc0a0014, 0x1000000), (0xfc01f01c, 0x4000000): (0xfc01f018, 0x4000000), (0xfc088904, 1): (0xfc088904, 1), (0xf3c30008, 0x40): (0xf3c30004, 0x40), (0xf3120048, 1): (0xf3120048, 1)}
SYNC = 0xf3c30008  # acknowledges the sync that comes every 20 ms
DRIVE, RUNNING, LINES = 0xfc0a1110, 0x10000, 4176  # the generator that drives the sensor
RAW, TABLE = 0x97800000, (0x952d3f00, 3 * 0x2760)
def allowed(blocks): return lambda a: a >> 16 in blocks or a in CLOCKS or a in LINKS
def ops(w, names, a, b, blocks, tasks, skip=lambda r: False):
    """The writes of these tasks from a to b ms, and those of the interrupt handlers with a wait before each."""
    ok = allowed(blocks); out = []
    for r in w[(w['us'] >= a * 1000) & (w['us'] < b * 1000)]:
        at, v = int(r['at']), int(r['value']); task = names.get(int(r['task']), '%x' % r['task'])
        if not ok(at) or skip(r) or not (r['irq'] or task in tasks): continue
        if r['irq'] and at >> 16 == 0xf388 and blocks is DEVELOP: continue
        if r['irq'] and (at, v) in STATUS: out.append((WAIT, float(r['us']), *STATUS[at, v]))
        out.append((int(r['size']), float(r['us']), at, v))
    return out
def check(name, l):
    """Addresses of pictures must be in memory that Linux does not use, or on a link or in memory inside the chip (0x4, 0x6, 0xc)."""
    n = 0  # 0xfc04, 0xfc0b and 0xfc0a1e40 are tables of numbers, 0xfc0a0110 has a field of 4 bits for each event (189e80)
    for k, t, a, v in l:
        if k > 4: continue
        port = a >> 12 in (0xf3002, 0xf3102, 0xf3020, 0xf3881, 0xf3891) and a & 0xfff >= 0x200 and a & 0x7f == 0x20 and not (a >> 12 == 0xf3020 and a & 0xfff >= 0x400)
        if port and v >> 28 not in (4, 6, 12): p = v | 0x80000000; n += 1; assert 0x90000000 <= p < 0xc0000000, '%s: %08x = %08x' % (name, a, v)
        assert not 0x80000000 <= v < 0x90000000 or v in (0x80000000,) or a >> 16 in (0xfc0b, 0xfc04) or 0xfc0a1e40 <= a < 0xfc0a1f80 or a == 0xfc0a0110, '%s: %08x = %08x may be an address in the memory of Linux' % (name, a, v)
    return n
def shift(l, by): return [(k, t + by, a, v) for k, t, a, v in l]
def sensor(l, at):
    """Where a list sets these bytes of the register block 0x0001 of the sensor, in every message: [(entry, 0 or 1)]. A message is a list of: 0x81, length, 0x81, register (2 bytes), values."""
    i = 0; found = []
    while i < len(l):
        if l[i][2] != 0xfc088340 or l[i][0] != 4: i += 1; continue
        j = i
        while j < len(l) and l[j][2] == 0xfc088340 + 4 * (j - i): j += 1
        b = [x[3] & 255 for x in l[i:j]]; p = 0
        while p + 5 <= len(b) and b[p] == 0x81:
            if b[p + 2:p + 5] == [0x81, 0, 1] and b[p + 1] > 20: found += [(i + p + 5 + k, k & 1) for k in at]
            p += 2 + b[p + 1]
            while p < len(b) and b[p] == 0: p += 1
        i = j
    return found
def gains(l): return sensor(l, range(8, 16))  # the analog gain, four times two bytes
def times(l): return sensor(l, (4, 5))  # the line at which a line is cleared, so how long it gets light
GAIN, FRONT, LATER, SHUTTER = 100, 102, 103, 104  # marks for photo_light() in mainline/initramfs/still.h: the next entry is a gain byte (100 low, 101 high) or the curtain's first line, or all that follows comes later. In back.ops 104 and 105 are the two bytes of the light's time
CURTAIN, READOUT = (0xfc0a1b90, 0xfc0a1c10), 863  # the time from one line to the next of the electronic front curtain, in clocks of 54 MHz, minus one. With 864 it is a clock slower than the readout, and where its pulses meet the readout a photo has a thin bright and a thin dark line, again after 864 lines
AT_ONCE = {0xf3120208: 1, 0xf3120258: 0}  # start modes of the frame generator (181a5a): 1, 0 at once, 0, 1 with a signal from outside
FRONT_ON, FRONT_LINE = 0xfc0a1b80, 0xfc0a1b84  # the front curtain: on, and in the lower half the line of its frame at which it starts
BEGIN, LIGHT, READ, END, TALKED, DARK, STRIP, STRIP_END = range(200, 208)  # marks: shutter_begin() and so on. TALKED: the first part of the talk is over
FIRST, SECOND = (3.4, 5, 9.6, 10.57, 25.4, 26.15, 34.0, 101.0, 101.8), (303.05, 305, 309.6, 310.65, 325.4, 326.15, 331.6, 398.6, 399.4)  # ms: live view stops (from, to), the first frame (from, to), the second one, the picture's setup, the picture, its end (from, to)
def capture(w, names, mechanical=False, when=FIRST):
    """Two frames of the sensor: the electronic front curtain, which lets the lines collect light one after the other, and the picture.
    Sony's curtain is as fast as the mechanical one that ends the light, 5 ms. Without that one the light ends when a line is read, so here the curtain is as slow as the readout.
    Each line collects light for 80 ms if the curtain starts at Sony's line. It can start as late as the end of its frame, if it is not switched off before the picture, as Sony does.
    Sony starts the curtain with a signal from outside, here it starts at once. The front end takes one picture for each request, so nothing else may be read out before the picture.
    mechanical: everything as Sony has it. The talk with the power chip takes its own time. It begins before live view stops, and goes on while the picture is set up and read. Only two things wait for it: the front curtain for the end of
    the first part, and the picture's frame for the dark. Sony sets the picture up while the second curtain runs, after the message that the light's time is over (24.8 ms, the setup 26 to 33.8, the frame 33.9)."""
    own = lambda r: r['irq'] and int(r['at']) >> 16 in (0xf303, 0xf304); curtain = lambda x: x[2] >> 4 == FRONT_ON >> 4
    def part(a, b): return [x for x in ops(w, names, a, b, CAPTURE, {'liro-kliro_107'}, own) if not (x[2] >> 12 == 0xf3015 and 0x300 <= x[2] & 0xfff < 0x4c0) and x[2] not in (0xf3020b84, 0xf3020b88)]  # without the work of live view's sync
    stop, first, second, setup, picture, end = (part(when[i], when[i + 1]) for i in (0, 2, 4, 5, 6, 7))
    if not mechanical: first = [(k, t, a, READOUT << 16 | READOUT if CURTAIN[0] <= a < CURTAIN[1] else v & 0xffff0000 | LINES - 1 if a in (0xfc0a1120, 0xf3120220) else AT_ONCE.get(a, v)) for k, t, a, v in first]
    off = [x for x in setup if curtain(x)]; setup = [x for x in setup if not curtain(x)]; assert off[0][2:] == (FRONT_ON, 0), off[0]
    out = [(MARK, when[0] * 1000., 0, 1)] + stop; now = out[-1][1]
    def add(l, gap, mark=None):
        nonlocal out, now
        l = shift(l, now + gap - l[0][1]); out += [(MARK, l[0][1], 0, mark)] * bool(mark) + l; now = l[-1][1]
    call = lambda what: out.append((MARK, now, 0, what))
    if mechanical:
        assert any(x[2:] == (0xf3120210, 1) for x in setup[-4:])  # the picture's frame begins
        frame = [i for i, x in enumerate(setup) if x[2:] == (0xf3120310, 1)][-1] + 1; assert setup[frame][1] > when[6] * 1000 - 200 and DRIVE in [x[2] for x in setup[frame:]] and DRIVE not in [x[2] for x in setup[:frame]]
        out.insert(0, (MARK, out[0][1], 0, 1)); out[1] = (MARK, out[1][1], 0, BEGIN); call(TALKED); add(first, 20); call(LIGHT); add(off, 20); add(second, 20, 2); add(setup[:frame], 20); call(DARK); add(setup[frame:], 5); call(READ)
        add(picture, picture[0][1] - setup[-1][1], 3); call(END); add(end, 380, 4); add(off, 20); out.append((MARK, now, 0, 5))
        changes = {i: (0, GAIN + k) for i, k in gains(out)}; assert len(changes) == 16, changes
        return [y for i, x in enumerate(out) for y in ([(MARK, x[1], *changes[i]), x] if i in changes else [x])]
    add(first, 1000); now += 100 + LINES * 16; out += [(CLEAR, now, DRIVE, RUNNING), (MARK, now, 0, LATER)]
    add(second, 100, 2); add(setup, 20); add(picture, picture[0][1] - setup[-1][1], 3); add(off, 20); add(end, 380, 4)
    out += [(MARK, now, 0, 5)]
    changes = {i: (0, GAIN + k) for i, k in gains(out)}; changes.update({i: (x[3] & 0xffff, FRONT) for i, x in enumerate(out) if x[2] == FRONT_LINE and x[3] & 0xffff and x[1] < 20000})
    assert len(changes) == 17, changes  # two messages
    return [y for i, x in enumerate(out) for y in ([(MARK, x[1], *changes[i]), x] if i in changes else [x])]
OF_PHOTO = {*range(0xfc0a1b84, 0xfc0a1be4, 4), 0xfc088458, 0xfc088468, 0xf3014200, 0xf3014204, 0xf3014400, 0xf301440c, 0xf3014900, 0xf3014908, 0xf30156a8, 0xf30023a0, 0xf30317c0, 0xf30202a0}  # the curtain, the sensor, white, and places in memory
SETTLED = (0xfc0a5500, 0x1010200)  # the first photo takes it there from 1010000, the second one writes this from the start
def follow(first, second):
    """The first photo without what the second one leaves out: tables that the chip still has, and resets. What is different in each photo (OF_PHOTO) stays as in the first one: photo.h changes it, and the light was measured with it. So does the end of
    live view: there the second photo also stops a channel that Sony's live view was using just then."""
    split = lambda l: next(i for i, x in enumerate(l) if x[0] == MARK and x[3] == TALKED); a, b = split(first), split(second); by = first[a][1] - second[b][1]; values = {}; tail = []
    for k, t, at, v in first[a:]: values.setdefault(at, []).append(v)
    for k, t, at, v in second[b:]: tail.append((k, t + by, at, values[at].pop(0) if k != MARK and at in OF_PHOTO else v))
    assert not any(values[at] for at in OF_PHOTO), 'the second photo has other writes for its light'
    rest = iter([(k, at, v) for k, t, at, v in first[a:]])
    for k, t, at, v in tail: assert (at, v) == SETTLED or (k, at, v) in rest, 'only in the second photo: %08x = %x' % (at, v)
    return first[:a] + tail
DEVELOPS = 97070. + 48500  # us, where the development of this photo begins. Sony's begin 46.3 ms (still2) and 52.5 ms (still1) after the sync that is the first of back(). Then the first pass over the raw picture ends 96.5 ms after it, and live view's first correction catches the frame pulse at 101 ms
PORT = {0xf2804050, 0xf2805044, 0xf280415c, 0xf2805140}
def back(w, names):
    """Three frames of the sensor with live view's settings, then the setup of the chain, each at its time after the sync. The task 4e2adc00 is left out, it makes a small picture for the screen.
    Without arming the next start (0xfc016fd0, 0xfc080108 bit 4): it would fire before the loop of live view runs the chain, and jam. And without bit 0 of 0xf3002400, or the loop takes the writer for started.
    Last the half of the raw engine that corrects pictures. The photo resets it, and Sony switches it on again just before the first correction. The photo also stops its port to the memory (0x477 in PORT).
    In all three recorded developments that was after the first pass over the raw picture had ended, never while it ran. So photo.h plays that part when it is over."""
    tasks = {'liro-kliro_66', 'liro-kliro_101', 'liro-kliro_100'}; keep = lambda r: not r['irq'] or (int(r['at']), int(r['value'])) in ((SYNC, 0x40), (0xf3120048, 1), (0xfc088904, 1))
    l = ops(w, names, 97.0, 170.0, CAPTURE | {0xf3c3}, tasks, lambda r: not keep(r) or (r['us'] < 101800 and int(r['at']) != SYNC) or int(r['at']) >> 16 == 0xf3c3 and int(r['at']) != SYNC)
    l = [x for x in l if not (x[2] >> 12 == 0xf3015 and 0x300 <= x[2] & 0xfff < 0x4c0) and x[2] not in (0xf3020b84, 0xf3020b88) and x[2] >> 8 != 0xfc016f and x[2] != 0xfc080104 and (x[2], x[3]) not in ((0xfc080108, 0x18), (0xf3002400, 0x803))]
    first = float(w['us'][(w['at'] == 0xf3886074) & (w['us'] > 199200)][0]) - 1  # correct.h goes on from there
    fix = ops(w, names, 199.2, 200.5, {0xf388, 0xf280}, {'liro-kliro_101'}, lambda r: r['irq'] or int(r['at']) >> 16 == 0xf388 and r['us'] > first or int(r['at']) >> 16 == 0xf280 and int(r['at']) not in PORT)
    l += [(MARK, l[-1][1], 0, 21)] + shift(fix, l[-1][1] + 10 - fix[0][1])
    n = [i for i, x in enumerate(l) if x[1] > DEVELOPS][0]; l.insert(n, (MARK, DEVELOPS, 0, 23))
    l = [(MARK, l[0][1] - 5, 0, 20), (4, l[0][1] - 4, SYNC, 0x40)] + l + [(MARK, l[-1][1], 0, 22)]
    changes = {i: GAIN + k for i, k in gains(l)}; changes.update({i: SHUTTER + k for i, k in times(l) if (l[i - k][3], l[i - k + 1][3]) != (1, 0)}); assert len(changes) == 24 + 4, changes  # the first message has no time
    return [y for i, x in enumerate(l) for y in ([(MARK, x[1], 0, changes[i]), x] if i in changes else [x])]
def develop(w, names, first=(149.0, 380.3), pause=False):
    """The three strips of the first photo. Mark 15: the first pass over the raw picture is over. STRIP and STRIP_END: live view's converter must not be at work then (photo.h).
    pause: in this photo Sony's software computed for 33 ms between that and the first strip, without a write. In the second photo of the recording the strip began 20 ms after the pass and not 43, so here it does, too."""
    strip = {names.get(int(t), '%x' % t) for t in np.unique(w['task'][(w['at'] == 0xf38912a0) & (w['us'] < first[1] * 1000)])}; skip = lambda r: int(r['at']) == 0xf3100038
    out = ops(w, names, *first, DEVELOP, {'liro-kliro_115'} | strip, skip)
    marks = [i for i, x in enumerate(out) if x[2] == 0xf38912a0 and x[0] == 4]; assert len(marks) == 3
    for n, i in reversed(list(enumerate(marks))): out.insert(i, (MARK, out[i][1], 0, 11 + n))
    passed = [i for i, x in enumerate(out) if x[0] == WAIT and x[2:] == (0xf3100048, 0x2000000)][0] + 2; assert out[passed - 1][2] == 0xf3100048 and passed < marks[0]; out.insert(passed, (MARK, out[passed - 1][1], 0, 15))
    out = [(MARK, out[0][1], 0, 10)] + out; us, i = max((y[1] - x[1], i) for i, (x, y) in enumerate(zip(out, out[1:]), 1) if passed < i < passed + 60); begun = lambda after: float(w['us'][(w['us'] > after) & (w['at'] == 0xf3891200) & (w['value'] & 1 == 1)][0]) - after
    less = begun(197600) - begun(494070); assert 32000 < us < 34000 and 23000 < less < 24000, (us, less)
    if not pause: out[i:] = shift(out[i:], -less)
    begins = [i for i, x in enumerate(out) if x[0] == 4 and x[2] == 0xf3891200 and x[3] & 1]; ends = [i + 1 for i, x in enumerate(out) if x[0] == 4 and x[2:] == (0xf3100048, 0x2000000)][1:]; assert len(begins) == len(ends) == 3 and all(b < e for b, e in zip(begins, ends))
    for b, e in reversed(list(zip(begins, ends))): out.insert(e, (MARK, out[e - 1][1], 0, STRIP_END)); out.insert(b, (MARK, out[b][1], 0, STRIP))
    return out + [(MARK, out[-1][1], 0, 14)]
def save(path, l):
    start = l[0][1]; open(path, 'wb').write(b''.join(struct.pack('<4I', k, int(t - start), a, v) for k, t, a, v in l))
    assert all(int(x[1]) <= int(y[1]) + 60 for x, y in zip(l, l[1:])), 'times go back'
if __name__ == '__main__':
    d, out = sys.argv[1:3]; os.makedirs(out, exist_ok=True); w, names, _ = still_log.load(d)
    c = capture(w, names); e = develop(w, names, pause='pause' in sys.argv[3:]); b = back(w, names); print('capture: %d entries, %d waits, %d picture addresses, %.0f ms' % (len(c), sum(x[0] in (8, 9) for x in c), check('capture', c), (c[-1][1] - c[0][1]) / 1000)); save(out + '/capture.ops', c)
    m = capture(w, names, True); print('shutter: %d entries, %d waits, %d picture addresses, %.0f ms' % (len(m), sum(x[0] in (8, 9) for x in m), check('shutter', m), (m[-1][1] - m[0][1]) / 1000)); save(out + '/shutter.ops', m)
    f = follow(m, capture(w, names, True, SECOND)); print('follow: %d entries, %d waits, %d picture addresses, %.0f ms' % (len(f), sum(x[0] in (8, 9) for x in f), check('follow', f), (f[-1][1] - f[0][1]) / 1000)); save(out + '/follow.ops', f)
    print('develop: %d entries, %d waits, %d picture addresses, %.0f ms' % (len(e), sum(x[0] in (8, 9) for x in e), check('develop', e), (e[-1][1] - e[0][1]) / 1000)); save(out + '/develop.ops', e)
    print('back: %d entries, %d waits, %d picture addresses, %.0f ms' % (len(b), sum(x[0] in (8, 9) for x in b), check('back', b), (b[-1][1] - b[0][1]) / 1000)); save(out + '/back.ops', b)
    m = np.memmap(d + '/picture.mem', np.uint8, 'r'); o = TABLE[0] - 0x90000000; open(out + '/table.bin', 'wb').write(bytes(m[o:o + TABLE[1]]))
