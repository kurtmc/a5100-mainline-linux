"""Sample registers on the camera under mainline and print what moves. live_watch.py ROUNDS MS ADDR|FIRST-LAST ..  (hex). Reads only; use only for blocks whose clock is known to be on."""
import sys
sys.path.insert(0, 'tools')
import camsh, live_takeover as t, live_compare as c
def snap(cam, addrs, rounds, ms):
    cam.push((' '.join('%x' % a for a in addrs) + '\n').encode(), '/tmp/l'); cam.run('/tmp/regsnap /dev/mem /tmp/l /tmp/o %d %d' % (rounds, ms)); return t.sample(cam.pull('/tmp/o'))
def show(s):
    a, rows = s; print('%d rounds in %d ms' % (len(rows), rows[-1][0] // 1000)); steady = []
    for i, x in enumerate(a):
        v = [r[i + 1] for r in rows]
        if len(set(v)) == 1: steady.append('%x=%x' % (x, v[0]))
        else: print('%x  %s' % (x, c.brief(v)))
    print('steady:', ' '.join(steady))
if __name__ == '__main__':
    addrs = []
    for x in sys.argv[3:]: a, _, b = x.partition('-'); addrs += range(int(a, 16), int(b or a, 16) + 1, 4)
    show(snap(camsh.Camera(), addrs, int(sys.argv[1]), int(sys.argv[2])))
