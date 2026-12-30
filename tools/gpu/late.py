#!/usr/bin/env python3
"""How many of Android's pictures miss a round of the screen, from a trace of the camera: late.py TRACE.. (text of atrace -a "*" view gfx sched hal while something moves).

The composer hands a picture to the display with the fence of the graphics chip, and the display shows it in the first round after the chip is done. A picture is late if a round goes by before
that. Traces of the same case are added up: one of 4 s has about 50 pictures, too few to compare."""
import collections, re, statistics, sys

LINE = re.compile(r'\s*(.+)-(\d+)\s+\(\s*\S+\)\s+\[\d+\]\s+(\S+)\s+([\d.]+): (\w+): (.*)')
SWITCH = re.compile(r'prev_comm=(.*?) prev_pid=(\d+) prev_prio=\d+ prev_state=(\S+)')


def pictures(path):
    """(handed over, chip done) for each picture, and the rounds of the screen, in seconds"""
    lines = [(float(m[4]), int(m[2]), 'h' in m[3], m[5], m[6]) for m in map(LINE.match, open(path, errors='replace')) if m]
    composer = collections.Counter(p for _, p, _, e, x in lines if e == 'tracing_mark_write' and 'IComposerClient::executeCommands' in x and '::server' in x)
    if not composer:
        sys.exit(f'{path}: no composer in it. Was atrace started with -a "*" and hal?')
    composer = composer.most_common(1)[0][0]
    woken = collections.defaultdict(list)      # by an interrupt: the thread that gets the rounds of the screen is the one with the steadiest pace
    handed, waits, out = {}, {}, []
    for t, pid, irq, event, x in lines:
        if event == 'sched_waking':
            who = int(re.search(r' pid=(\d+)', x)[1])
            if irq and 'comm=composer' in x: woken[who].append(t)
            if 'comm=kworker/u' in x:
                if irq and who in waits: out.append((waits.pop(who), t))           # the fence that it waited for
                if pid == composer and not irq: handed[who] = t
        elif event == 'sched_switch':
            m = SWITCH.match(x); who = int(m[2])
            if m[1].startswith('kworker/u') and m[3][0] == 'D' and who in handed: waits[who] = handed.pop(who)
    pace = {w: collections.Counter(round((b - a) * 1000) for a, b in zip(v, v[1:])).most_common(1)[0][1] for w, v in woken.items() if len(v) > 10}
    if not pace or not out:
        sys.exit(f'{path}: no rounds of the screen or no pictures in it')
    return out, woken[max(pace, key=pace.get)]


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    all = [(a, b, rounds) for out, rounds in map(pictures, sys.argv[1:]) for a, b in out]
    late = lambda sooner=0: sum(any(a < r < b - sooner / 1e3 for r in rounds) for a, b, rounds in all)
    took = sorted((b - a) * 1e3 for a, b, _ in all); n = len(all)
    print(f'{n} pictures, {late()} late ({100 * late() / n:.0f} %)')
    print(f'from handing over until the chip is done: median {statistics.median(took):.1f} ms, 90 % within {took[int(.9 * n)]:.1f}, longest {took[-1]:.1f}; {sum(t >= 12 for t in took)} take 12 ms or more')
    print('late if each were done sooner by: ' + ', '.join(f'{ms} ms: {100 * late(ms) / n:.0f} %' for ms in (1, 2, 3, 4, 5, 6, 8)))
