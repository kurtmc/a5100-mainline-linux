"""Scripts that keep Sony's picture going under mainline: its per-frame writes, in its order, with the values read while its picture was visible.
live_frames.py -> build/hunt/lf-*.txt. reader = only the picture reader, all = every per-frame write, +wake = panel commands first"""
import glob, json, sys
sys.path.insert(0, 'tools')
import av_screen
PICTURE = 0x92ec0000
live = {int(k, 16): v for k, v in json.load(open(sorted(glob.glob('build/hunt/sony/*.json'))[0])).items()}
def frame_rows():
    d, marks = av_screen.capture(0, PICTURE, False, 0); s = 0
    for name, e in marks:
        if name == 'repeat': return [(x[1], x[3] & 0xffffffff) for x in d.io[s:e]]
        s = e
rows = [(a, v if a >> 12 == 0xf3441 else live[a]) for a, v in frame_rows()]
reader = [r for r in rows if r[0] >> 12 == 0xf3441]
wake = open('build/hunt/wake-1001.txt').read().split('\n'); i = next(n for n, l in enumerate(wake) if l.startswith('say 6 ')); wake = [l for l in wake[i:] if l and l != 'say done' and not l.startswith('r f3402098')]
def script(name, block, first, seconds=4):
    out = ['w f2a00028 0 1000', 'say %s' % name, 'block f', 'frame'] + ['w %x 0 %x' % r for r in block] + ['end']
    out += [('run f 2' if l == 'frame' else l) for l in first] + ['go f %d' % seconds, 'say done']
    open('build/hunt/lf-%s.txt' % name, 'w').write('\n'.join(out) + '\n')
for n, b in (('reader', reader), ('all', rows)):
    script(n, b, []); script(n + '-wake', b, wake)
print(len(rows), 'writes a frame,', len(reader), 'of them for the reader')
