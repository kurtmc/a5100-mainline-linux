"""Scripts that repeat Sony's real per-frame writes under mainline (tools/real_frame.py). Writes build/hunt/real-*.txt"""
import sys
sys.path.insert(0, 'tools')
import real_frame
PICTURE = 0x92ec0000
fr, m = real_frame.frames(3); rows = [(a, v) for a, v, _ in fr[2]]
assert not m.fault and all(0xf3440000 <= a < 0xf3447000 for a, _ in rows)
rows = [(a, PICTURE if a == 0xf34413a0 else v) for a, v in rows]
wake = open('build/hunt/wake-1001.txt').read().split('\n'); i = next(n for n, l in enumerate(wake) if l.startswith('say 6 ')); wake = [l for l in wake[i:] if l and l != 'say done' and not l.startswith('r f3402098')]
def script(name, after=(), first=(), seconds=4):
    out = ['w f2a00028 0 1000', 'say ' + name, 'block f', 'frame'] + ['w %x 0 %x' % r for r in rows + list(after)] + ['end', 'run f 30']
    out += [('run f 2' if l == 'frame' else l) for l in first] + ['go f %d' % seconds, 'say done']
    open('build/hunt/lf-%s.txt' % name, 'w').write('\n'.join(out) + '\n')
two = [(0xf3445538, 2)]
script('real'); script('real2', two); script('real-wake', (), wake); script('real2-wake', two, wake)
print(len(rows), 'writes a frame')
