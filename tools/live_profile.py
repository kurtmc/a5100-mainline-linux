"""Print what Sony's software ran at each short freeze (mainline/nloader/profile.h): live_profile.py PROFILE.BIN [FIRST LAST]
One line per held processor, in the order of the time after the start in us. Code of the camera program is shown as file offset in av-cam.bin (firmware 3.10), kernel code as k and address, module code as m and address."""
import collections, struct, sys
LINK, HEAD, ENTRY, TASKS = 0x43541000, 16 + 20 * 48, 80, 48
def load(raw):
    """Returns ({task: name}, [(us, half, processor, psr, task, pc, lr, r0, r4, calls)]), or None if nothing was recorded."""
    if len(raw) < HEAD: return None
    magic, count, lost, tasks = struct.unpack_from('<4I', raw)
    if magic != 0x464f5250 or tasks > TASKS or HEAD + count * ENTRY > len(raw): return None
    names = {struct.unpack_from('<I', raw, 16 + 20 * i)[0]: raw[20 + 20 * i:36 + 20 * i].split(b'\0')[0].decode(errors='replace') for i in range(tasks)}
    rows = []
    for i in range(count):
        at, cpu, psr, task, pc, lr, r0, r4, *calls = struct.unpack_from('<20I', raw, HEAD + ENTRY * i)
        rows.append((at & 0x7fffffff, at >> 31, cpu, psr, task, pc, lr, r0, r4, [c for c in calls if c]))
    return names, rows
def place(v):
    v &= ~1
    return '%x' % (v - LINK) if LINK <= v < LINK + 0x630000 else 'm%x' % v if 0x3f000000 <= v < 0x40000000 else 'k%x' % v if v >= 0x40000000 else 'u%x' % v
def main(path, first=0, last=1 << 30):
    got = load(open(path, 'rb').read())
    if not got: sys.exit('no profile')
    names, rows = got; print('%d records, tasks: %s' % (len(rows), ' '.join('%s x%d' % (names.get(t, '%x' % t), n) for t, n in collections.Counter(r[4] for r in rows).most_common())))
    for us, half, cpu, psr, task, pc, lr, r0, r4, calls in sorted(rows, key=lambda r: (1 - r[1], r[0])):
        if first <= us <= last: print('%5d%s cpu%d %-16s pc %-9s lr %-9s r0 %-8x r4 %-8x < %s' % (us, '' if half else ' (other half)', cpu, names.get(task, '%x' % task), place(pc), place(lr), r0, r4, ' '.join(place(c) for c in calls)))
if __name__ == '__main__': main(sys.argv[1], *map(int, sys.argv[2:4]))
