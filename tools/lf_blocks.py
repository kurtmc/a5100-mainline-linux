"""Wake the panel, then apply Sony's per-frame writes one register block at a time and photograph after each: lf_blocks.py [BLOCK..] (default: all, in order)"""
import sys, time; sys.path.insert(0, 'tools')
import live_frames as lf, output_groups as o
blocks = list(dict.fromkeys(a >> 8 for a, _ in lf.rows)); want = [int(x, 16) for x in sys.argv[1:]] or blocks
o.play(['solid 92ec0000 320 480 000f000f', 'solid 92f56000 320 480 000f000f'] + [('frame' if l.startswith('run ') else l) for l in lf.wake]); time.sleep(1.5); print('woken', o.avg('300:180:350:60'), flush=True)
for b in want:
    o.play(['w %x 0 %x' % r for r in lf.rows if r[0] >> 8 == b]); time.sleep(1.3); s = o.avg('300:180:350:60'); print('%x %d' % (b, sum(1 for r in lf.rows if r[0] >> 8 == b)), s, '<<< changed' if s[1][0] > 160 else '', flush=True)
