"""Compares the writes of mainline/initramfs/shutter.h with the photos in two recordings of Sony's software (tools/live_still.py), and runs its faults and the reader of flash.h.
The first recording has two photos, the second one photo with the flash. There the signal for the pre-flash is compared, too: the same writes, but its place is for the 20 ms of live view (flash.h) instead of 10 ms.
shutter_check.py [RECORDING [WITH_FLASH]] [--spoil]    --spoil asks for another time and aperture, and another level: then the comparison has to fail"""
import re, struct, collections, os, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import still_log

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PINS = {(0xf2910a44, 8), (0xf2910a48, 8), (0xf2910744, 0x8000), (0xf2910748, 0x8000), (0xf2910744, 0x2000), (0xf2910748, 0x2000)}
READY_LOW = (0xf2910748, 0x8000)
SELECT = {0xf2910500 + k for k in (4, 0x28, 0x34, 0x44, 0x48, 0x2048, 0x2054)}

CLOCK = {(0xf2a300b4, 0x4000), (0xf2a30034, 0x8000000), (0xf2a30038, 0x8000000)}  # of the port, on for each transfer only

def mine(at, value): return (at, value) in PINS or (at, value) in CLOCK or 0xf2405600 <= at < 0xf2405780 or at in SELECT and value == 0x4000

def photo(w, start, end):
    """The writes from S2REQ high to READING low"""
    return [(int(r['at']), int(r['value'])) for r in w if start * 1000 <= r['us'] < end * 1000 and mine(int(r['at']), int(r['value']))]

def compare(name, sony, ours):
    """READY goes low while the CA already sends the picture's data, and another task does it: 0.7 ms and 1.5 ms after READING in the two photos. So its place among the port's writes is not compared."""
    bad = 0
    for what, test in (('port', lambda x: x not in PINS), ('pins', lambda x: x in PINS)):
        a, b = [x for x in sony if test(x)], [x for x in ours if test(x)]
        first = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), None if len(a) == len(b) else min(len(a), len(b)))
        print('%s, %s: %d writes of Sony, %d of ours, %s' % (name, what, len(a), len(b), 'the same' if first is None else 'different from number %d on: Sony %s, ours %s' % (
            first, *('%08x=%x' % l[first] if first < len(l) else 'nothing' for l in (a, b)))))
        bad += first is not None
    a, b = [x for x in sony if x != READY_LOW], [x for x in ours if x != READY_LOW]
    print('%s, port and pins in one order, without READY low: %s' % (name, 'the same' if a == b else 'not the same'))
    return bad + (a != b)

def steps():
    """What the CA names in its headers: kind, number, direction and size of each message, from the table in its own program. Ours have to be the same."""
    chip = open(HERE + '/vendor/sony-fw/out/firmware.tar_unpacked/0640_darwin/darwin_core.bin', 'rb').read()
    table = [struct.unpack_from('<IBBB', chip, 0x28bd8 - 0x4200 + 16 * i + 8) for i in range(14)]
    theirs = {(kind, number): (way, size) for size, kind, number, way in table}
    header = open(HERE + '/mainline/initramfs/shutter.h').read(); ways = {'GET': 1, 'SEND': 2, 'BOTH': 3}
    text = header[header.index('ca_steps[CA_STEPS] = {'):]; text = text[:text.index('};')]
    ours = [(int(k), int(n), ways[w], int(z)) for k, n, w, z in re.findall(r'\{ (\d+), (\d+), (\w+), (\d+) \}', text)]
    wrong = [x for x in ours if theirs.get(x[:2]) != x[2:]]
    print('%d steps, %s' % (len(ours), 'as in the table of the CA' if len(ours) == 14 and not wrong else 'not as in the table of the CA: %s' % wrong))
    return len(ours) != 14 or bool(wrong)

SIGNAL, PLACE = range(0xf3c04200, 0xf3c04210), {0x56ca: 0xaec5, 0x57ab: 0xafa6}

def signal(w, ours):
    sony = [(int(r['at']), PLACE.get(int(r['value']), int(r['value']))) for r in w if int(r['at']) in SIGNAL]; mine = [x for x in ours if x[0] in SIGNAL]
    good = len(sony) == 14 and mine[7:] == sony and mine[:7] == sony[7:]
    print('signal for the pre-flash: %d writes of Sony, ours %s' % (len(sony), 'the same after one "off" more, and at 19.865 instead of 9.865 ms' if good else 'different: ' + ' '.join('%x=%x' % x for x in mine)))
    return not good

def main():
    spoil = '--spoil' in sys.argv; arg = [a for a in sys.argv[1:] if a != '--spoil']; bad = 0
    recordings = arg[:1] or [HERE + '/build/live/still1']; recordings += arg[1:2] or [os.path.dirname(os.path.normpath(recordings[0])) + '/still2']
    with tempfile.TemporaryDirectory() as d:
        subprocess.run(['gcc', '-O2', '-g', '-fsanitize=address,undefined', '-Wall', '-Wextra', '-Wno-unused-function', '-o', d + '/test', HERE + '/mainline/initramfs/shutter_test.c', '-lm'], check=True)
        for recording, count, wanted in zip(recordings, (2, 1), (['1000', '2048'] if spoil else ['6207', '1536'], ['9692', '2583', '26', '23' if spoil else '22'])):
            w, names, marks = still_log.load(recording); flash = len(wanted) == 4
            edges = [(r['us'] / 1000, int(r['at'])) for r in w if (int(r['at']), int(r['value'])) in PINS]
            starts = [t for t, at in edges if at == 0xf2910a44]
            r = subprocess.run([d + '/test', 'photo'] + wanted, capture_output=True, text=True)
            all_ours = [tuple(int(x, 16) for x in l.split()) for l in r.stdout.splitlines() if len(l.split()) == 2 and len(l.split()[0]) == 8]
            ours = [x for x in all_ours if x[0] not in SIGNAL]
            bad += r.returncode + (len(starts) != count)
            if r.returncode: print('the simulated photo failed:', r.stdout[-200:])
            for k, start in enumerate(starts):
                end = max(t for t, at in edges if start < t < start + (250 if flash else 150) and at == 0xf2910748)     # READY and READING are both in this bank, READING is the last to go low
                bad += compare('photo with the flash' if flash else 'photo %d' % (k + 1), photo(w, start, end + .001), ours)
            if flash: bad += signal(w, all_ours)
        faults = subprocess.run([d + '/test', 'faults'], capture_output=True, text=True)
    print(faults.stdout.strip()); bad += faults.returncode
    bad += steps()
    print('GOOD' if not bad else 'BAD'); return bool(bad)
sys.exit(main())
