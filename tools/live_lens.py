"""Record what Sony's software says to the lens while somebody moves the zoom lever. Memory only, no flash.

live_lens.py [flash]     the camera is on under Sony's software, with the cable in. It brings up live view by itself. From then on there is a minute to move the lever: lightly to T until the lens stops, let go,
                  lightly to W, let go, then the same with the lever pushed all the way.
                         flash: afterwards it takes one photo and records every write to the hardware meanwhile, like live_still.py. The flash has to be up and set to fill flash.
live_lens.py FOLDER      print the changes of a recording again
Results: build/live/lens*/ with one line per change in orders.txt. The recorder is mainline/initramfs/livelens.sh. The lens says its serial number at a start, so they stay out of the repository."""
import io, os, re, subprocess, sys
sys.path.insert(0, 'tools')
import live_still as s
from lens_frames import find
DRIVES = 0x83fe8fd8 - 0x83fe8000
FLASH = 'flash' in sys.argv[1:]

def orders(folder):
    """Prints each order (class 1, type 04) with more or other bytes than the last one, and each change of the focal length and of the drive table."""
    out, seen, last, focal, table = [], set(), None, None, None
    for n in range(1000):
        if not os.path.exists('%s/list%d' % (folder, n)): break
        found = sorted(((f[1], at, f) for at, f in find(open('%s/list%d' % (folder, n), 'rb').read()) if f[0] == 1 and f[2] in (4, 5)))
        new = [f for _, _, f in found if (f[1], f[2], f[3]) not in seen]; seen = {(f[1], f[2], f[3]) for _, _, f in found}
        start = next((i for i in range(1, len(new)) if new[i][1] - new[i - 1][1] > 1), 0)  # the number is one byte and starts again
        for _, number, kind, p in new[start:] + new[:start]:
            if kind == 4 and (len(p) > 13 or p[11] != last): out.append('copy %d number %02x order %s | %s' % (n, number, p[:13].hex(' '), p[13:].hex(' '))); last = p[11] if len(p) > 11 else None
            if kind == 5 and p[24:28] != focal: focal = p[24:28]; out.append('copy %d number %02x focal length %.1f mm, marked %.1f mm' % (n, number, (focal[0] | focal[1] << 8) / 10, (focal[2] | focal[3] << 8) / 10))
        d = open('%s/drives%d' % (folder, n), 'rb').read()[DRIVES:DRIVES + 84]; rows = [d[i:i + 12].hex() for i in range(0, 84, 12)]
        if table: out += ['copy %d drive %s: %s -> %s' % (n, a[:2], b, a) for a, b in zip(rows, table) if a != b]
        table = rows
    return out

def fetch(cam, sh):
    log = sh('cat %s/log' % s.SNAP); print(log); open(s.OUT + '/log', 'w').write(log); rounds = len(re.findall(r'round \d+ at', log))
    for n in range(rounds):
        for name in ('list', 'drives'):
            b = io.BytesIO(); cam.readFile('%s/%s%d' % (s.SNAP, name, n), b); open('%s/%s%d' % (s.OUT, name, n), 'wb').write(b.getvalue())
    if FLASH and not s.fetch_writes(cam, sh): return False
    s.copy(cam, sh, 'program.mem', *s.MEMORY['program'])
    lines = orders(s.OUT); open(s.OUT + '/orders.txt', 'w').write('\n'.join(lines) + '\n'); s.say('%d copies, %d changes' % (rounds, len(lines)))
    return 'FINISHED' in log and rounds > 0

if __name__ == '__main__':
    if len(sys.argv) > 1 and not FLASH: print('\n'.join(orders(sys.argv[1]))); raise SystemExit
    subprocess.run(['bash', 'tools/build_helpers.sh'], check=True, stdout=subprocess.DEVNULL); subprocess.run(['bash', 'tools/build_nloader.sh'], check=True, stdout=subprocess.DEVNULL)
    s.FILES = {'livesnap': 'build/livesnap', 'unplug.ko': 'build/nloader/a5100_unplug.ko', 'plug.ko': 'build/nloader/a5100_plug.ko', 'livelens.sh': 'mainline/initramfs/livelens.sh'}
    if FLASH: s.FILES |= {'trace.ko': 'build/nloader/a5100_trace.ko', 'livestill.sh': 'mainline/initramfs/livestill.sh'}
    s.SCRIPT = 'livelens.sh'
    s.OUT = next(d for d in ('build/live/lens%d' % n for n in range(1, 1000)) if not os.path.exists(d)); os.makedirs(s.OUT, mode=0o700); s.say('results go to', s.OUT)
    if '054c:08e7' not in s.h.usb(): raise SystemExit('the camera is not on')
    raise SystemExit(0 if s.record('records the lens for a minute: move the zoom lever', fetch) else 1)
