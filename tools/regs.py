"""Snapshot the camera's display, clock, pad and PWM registers, and compare snapshots. Reads only.

regs.py snap sony|mainline NAME [-p PORT] [--try BLOCK] | diff NAME NAME     (snapshots live in build/regs/NAME.txt)

Reading a block whose clock is off can freeze the whole camera until its battery is removed (this happened on 2026-12-27).
The emulator cannot show that. So a snapshot covers only blocks already read safely on the real camera, and --try adds exactly one.
"""
import pathlib
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / 'build/regs'
# (what, start, words). Serial data registers and blocks Sony's program never reads are left out.
RANGES = [('gpio%d' % b, 0xf2910000 + b * 0x100, 20) for b in range(16)] + [
    ('pads', 0xf2912000, 256), ('pwm-timers', 0xf2403000, 256), ('pwm', 0xf2404000, 256),
    ('serial1', 0xf2405200, 6), ('clk-a01', 0xf2a01000, 96), ('clk-a02', 0xf2a02000, 96), ('clk-a11', 0xf2a11000, 96),
    ('clk-a12', 0xf2a12000, 96), ('clk-a21', 0xf2a21000, 96), ('clk-a22', 0xf2a22000, 96), ('clk-a30', 0xf2a30000, 64),
    ('clk-a31', 0xf2a31000, 128), ('clk-a32', 0xf2a32000, 128), ('bus4', 0xf2804000, 128), ('bus5', 0xf2805000, 128),
    ('bus6', 0xf2806000, 64)] + [('vph%x' % p, 0xf3440000 + p * 0x1000, 1024) for p in range(7)]

SAFE = {'gpio0', 'gpio1', 'gpio6', 'gpio10'}  # read on the real camera without trouble


def snap(side, name, port, extra):
    if side == 'sony':
        tool, mem = [sys.executable, '-I', ROOT / 'tools/cam.py'], '/tmp_updater/mem'
        subprocess.run([*tool, 'push', str(ROOT / 'build/mem'), mem], capture_output=True, timeout=30)
        subprocess.run([*tool, 'run', 'chmod 755 ' + mem], capture_output=True, timeout=30)
    else:
        tool, mem = [sys.executable, '-I', ROOT / 'tools/camsh.py'] + (['-p', port] if port else []), 'mem'
    OUT.mkdir(exist_ok=True)
    good, bad, begin = 0, [], time.time()
    groups, size = [[]], 0
    for r in (r for r in RANGES if port or r[0] in SAFE or r[0] == extra):  # a port means the emulator
        if size + r[2] > 2100:
            groups.append([])
            size = 0
        groups[-1].append(r)
        size += r[2]
    with open(OUT / (name + '.txt'), 'w') as f:
        for group in groups:
            command = '; '.join('echo %s:; %s r 0x%x %d' % (what, mem, start, words) for what, start, words in group)
            try:
                r = subprocess.run([*tool, 'run', command], capture_output=True, text=True, timeout=35)
            except subprocess.TimeoutExpired:
                print('NO ANSWER while reading %s, stopped there' % ', '.join(g[0] for g in group))
                return 1
            f.write(r.stdout)
            f.flush()
            for what, start, words in group:
                n = len([x for x in r.stdout.splitlines() if x[8:10] == ': ' and start <= int(x[:8], 16) < start + 4 * words])
                good += n
                if n != words:
                    bad.append('%s %d of %d' % (what, n, words))
    print('%d registers in %.0f s, incomplete: %s' % (good, time.time() - begin, ', '.join(bad) or 'none'))
    return 0


def load(name):
    pairs, what = {}, ''
    for line in open(OUT / (name + '.txt')):
        if line[8:10] == ': ':
            pairs[int(line[:8], 16)] = what, int(line[10:], 16)
        else:
            what = line.strip(':\n')
    return pairs


def diff(a, b):
    a, b, last = load(a), load(b), None
    for addr in sorted(a):
        if addr in b and a[addr][1] != b[addr][1]:
            if a[addr][0] != last:
                last = a[addr][0]
                print(last)
            print('  %08x: %08x -> %08x' % (addr, a[addr][1], b[addr][1]))
    print('%d registers in both' % len(a.keys() & b.keys()))
    return 0


if __name__ == '__main__':
    args = sys.argv[1:]
    port = args.pop(args.index('-p') + 1) if '-p' in args else None
    args = [x for x in args if x != '-p']
    extra = args.pop(args.index('--try') + 1) if '--try' in args else None
    args = [x for x in args if x != '--try']
    sys.exit(snap(args[1], args[2], port, extra) if args[0] == 'snap' else diff(*args[1:]))
