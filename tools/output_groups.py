"""Find which group of output settings decides what the panel shows: put one group back to the values Sony left, draw black then white, photograph."""
import re, subprocess, sys, time, glob
G = {'A power': (0xf3440040, 0xf3440070), 'B timing': (0xf34400a8, 0xf34401c0), 'C layer': (0xf3440240, 0xf3440420), 'D mixer': (0xf3440700, 0xf3440780),
     'E out1': (0xf3445000, 0xf3445200), 'F out1b': (0xf3445500, 0xf3445540), 'G out2': (0xf3446000, 0xf3446700)}
R = [tuple(int(x, 16) for x in m) for m in re.findall(r'^(\w{8}) expected (\w{8}) live (\w{8}) mask (\w{8})', open('build/hunt/registers.txt').read(), re.M)]
def avg(crop):
    f = sorted(glob.glob('build/hunt/frames/*.jpg'))[-2]
    d = subprocess.run(['ffmpeg', '-v', 'error', '-i', f, '-vf', 'crop=%s,scale=1:1:flags=area' % crop, '-frames:v', '1', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], capture_output=True).stdout
    return f[-9:-4], tuple(d)
def play(lines):
    open('build/hunt/g.txt', 'w').write('\n'.join(['w f2a00028 0 1000'] + lines + ['frame', 'frame']) + '\n')
    r = subprocess.run(['tools/play.sh', 'build/hunt/g.txt'], capture_output=True, text=True, timeout=40)
    if r.returncode: sys.exit(r.stdout + r.stderr)
regs = lambda span, live: ['w %x %x %x' % (a, ~m & 0xffffffff, (l if live else e) & m) for a, e, l, m in R if span[0] <= a < span[1]]
if __name__ == '__main__':
    want = sys.argv[1:] or list(G)
    for name in want:
        span = next(v for k, v in G.items() if k.startswith(name)); shown = []
        for i, colour in enumerate(('ff000000', 'ffffffff')):
            play((regs(span, True) if i == 0 else []) + ['solid 92ec0000 640 480 ' + colour]); time.sleep(1.8); shown.append(avg('300:180:350:60'))
        play(regs(span, False)); print('%-9s %2d settings back: black %s white %s' % (name, len(regs(span, True)), *shown), flush=True)
