"""Save the state that Sony's live view left behind, from mainline (after tools/live_takeover.py). Reads only. live_pull.py regs|raw|program|work|lists|screen"""
import struct, sys, time
sys.path.insert(0, 'tools')
import camsh, live_takeover as t
RANGES = {  # one block at a time, all in blocks that were seen working during live view
    'link': [(0xfc088300, 0xfc088810), (0xfc088900, 0xfc088910)], 'timing': [(0xf3000000, 0xf3000060)], 'timing2': [(0xf3120000, 0xf3120040), (0xf3122000, 0xf3122004), (0xf3122200, 0xf3122230), (0xf3122300, 0xf3122330)],
    'measure': [(0xf3030000, 0xf3030030), (0xf3030100, 0xf3030170), (0xf3030200, 0xf3030230), (0xf3030300, 0xf3030330)], 'other': [(0xf3040000, 0xf3040010), (0xf3040100, 0xf3040140)], 'engine': [(0xf3880000, 0xf3880040), (0xf3881000, 0xf3881004)]}
MEMORY = {'raw': [('raw-a', 0x94a28800, 0x2b0800), ('raw-b', 0x94cd9000, 0x2b0800)], 'program': [('program', 0x82d90000, 0x13b1000)], 'work': [('work', 0x8e680000, 0x1980000)],
          'lists': [('lists-93', 0x93300000, 0x1728000), ('lists-96', 0x96100000, 0x600000)], 'screen': [('small', 0x92ec0000, 0x440000)]}
if __name__ == '__main__':
    cam = camsh.Camera(); what = sys.argv[1]; t0 = time.time()
    if what == 'regs':
        for name, ranges in RANGES.items():
            addrs = [a for lo, hi in ranges for a in range(lo, hi, 4)]; cam.push((' '.join('%x' % a for a in addrs) + '\n').encode(), '/tmp/l')
            cam.run('/tmp/regsnap /dev/mem /tmp/l /tmp/o 1 1', 10); raw = cam.pull('/tmp/o'); open('%s/block-%s.bin' % (t.OUT, name), 'wb').write(raw); a, rows = t.sample(raw); v = dict(zip(a, rows[0][1:]))
            print('==', name)
            for x in a:
                if x % 32 == 0 or x - 4 not in v: print(('\n' if x != a[0] else '') + '%x:' % x, end='')
                print(' %x' % v[x], end='')
            print(flush=True)
    else:
        for name, at, size in MEMORY[what]:
            with open('%s/%s.mem' % (t.OUT, name), 'wb') as f:
                for o in range(0, size, 4 << 20):
                    n = min(4 << 20, size - o); said = cam.run('/tmp/grab %x %x /tmp/x; echo $?' % (at + o, n), 30)[1].strip(); d = cam.pull('/tmp/x')
                    if said != b'0' or len(d) != n: raise SystemExit('%s: copy failed at %x' % (name, at + o))
                    f.write(d)
            print(name, size, 'bytes, %.0f s' % (time.time() - t0), flush=True)
