"""Compares the writes of mainline/initramfs/shutter.h with the two photos in a recording of Sony's software (tools/live_still.py), and runs its faults and the reader of flash.h.
shutter_check.py [RECORDING] [--spoil]    --spoil asks for another time and aperture: then the comparison has to fail"""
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
    print('%d steps, %s' % (len(ours), 'as in the table of the CA' if len(ours) == 10 and not wrong else 'not as in the table of the CA: %s' % wrong))
    return len(ours) != 10 or bool(wrong)

def main():
    spoil = '--spoil' in sys.argv; arg = [a for a in sys.argv[1:] if a != '--spoil']; recording = arg[0] if arg else HERE + '/build/live/still1'
    w, names, marks = still_log.load(recording)
    edges = [(r['us'] / 1000, int(r['at'])) for r in w if (int(r['at']), int(r['value'])) in PINS]
    starts = [t for t, at in edges if at == 0xf2910a44]
    with tempfile.TemporaryDirectory() as d:
        subprocess.run(['gcc', '-O2', '-g', '-fsanitize=address,undefined', '-Wall', '-Wextra', '-Wno-unused-function', '-o', d + '/test', HERE + '/mainline/initramfs/shutter_test.c', '-lm'], check=True)
        r = subprocess.run([d + '/test', 'photo'] + (['1000', '2048'] if spoil else ['6207', '1536']), capture_output=True, text=True)
        ours = [tuple(int(x, 16) for x in l.split()) for l in r.stdout.splitlines() if len(l.split()) == 2 and len(l.split()[0]) == 8]
        faults = subprocess.run([d + '/test', 'faults'], capture_output=True, text=True)
    bad = r.returncode
    if r.returncode: print('the simulated photo failed:', r.stdout[-200:])
    for k, start in enumerate(starts):
        end = max(t for t, at in edges if start < t < start + 150 and at == 0xf2910748)     # READY and READING are both in this bank, READING is the last to go low
        bad += compare('photo %d' % (k + 1), photo(w, start, end + .001), ours)
    print(faults.stdout.strip()); bad += faults.returncode
    bad += steps()
    print('GOOD' if not bad else 'BAD'); return bool(bad)
sys.exit(main())
