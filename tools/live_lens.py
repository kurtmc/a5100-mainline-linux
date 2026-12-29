"""Record what Sony's software says to the lens while somebody moves the zoom lever. Memory only, no flash.

live_lens.py [flash]     the camera is on under Sony's software, with the cable in. It brings up live view by itself, then there are ten minutes to move the lever: lightly to T until the lens stops, let go,
                         lightly to W, let go, then the same with the lever pushed all the way. It goes on 3 seconds after the second time back, or when the lever has rested for 30 seconds.
                         flash: afterwards it takes one photo and records every write to the hardware meanwhile, like live_still.py. The flash has to be up and set to fill flash.
live_lens.py FOLDER      print the changes of a recording again
Results: build/live/lens*/ with one line per change in orders.txt. The recorder is mainline/initramfs/lenslog.c. The lens says its serial number at a start, so they stay out of the repository."""
import io, os, struct, subprocess, sys
sys.path.insert(0, 'tools')
import live_still as s
from lens_frames import parse
TABLE_CHANGED = 0xffffffff
FLASH = 'flash' in sys.argv[1:]

def records(b):
    """The messages of lens.log in the order in which they were sent, as (ms, class, number, type, payload). The table of drives comes as (ms, None, None, None, table)."""
    at, polls = 0, {}
    while at + 12 <= len(b):
        t, where, n = struct.unpack_from('<3I', b, at); data = b[at + 12:at + 12 + n]; at += 12 + n
        if len(data) == n: polls.setdefault(t, []).append((None, None, None, data) if where == TABLE_CHANGED else parse(data))
    for t, found in polls.items():
        numbered = sorted((f for f in found if f[1] is not None), key=lambda f: f[1])
        start = next((i for i in range(1, len(numbered)) if numbered[i][1] - numbered[i - 1][1] > 1), 0)  # the number is one byte and starts again
        for f in numbered[start:] + numbered[:start] + [f for f in found if f[1] is None]: yield (t, *f)

def orders(b):
    """A line for each order (class 1, type 04) with more or other bytes than the last one, and for each change of the focal length and of the drive table."""
    out, last, focal, table = [], None, None, None
    for t, cls, number, kind, p in records(b):
        if cls is None:
            rows = [p[i:i + 12].hex() for i in range(0, 84, 12)]
            if table: out += ['%7d ms        drive %s: %s -> %s' % (t, old[:2], old[2:], new[2:]) for new, old in zip(rows, table) if new != old]
            table = rows
        elif cls == 1 and kind == 4 and (len(p) > 13 or p[11:12] != last): out.append('%7d ms %02x order %s | %s' % (t, number, p[:13].hex(' '), p[13:].hex(' '))); last = p[11:12]
        elif cls == 1 and kind == 5 and len(p) >= 28 and p[24:28] != focal: focal = p[24:28]; out.append('%7d ms %02x focal length %.1f mm, marked %.1f mm' % (t, number, *(v / 10 for v in struct.unpack('<2H', focal))))
    return out

def fetch(cam, sh):
    log = sh('cat %s/log' % s.SNAP); print(log); open(s.OUT + '/log', 'w').write(log); b = io.BytesIO(); cam.readFile(s.SNAP + '/lens.log', b); b = b.getvalue(); open(s.OUT + '/lens.log', 'wb').write(b)
    lines = orders(b); open(s.OUT + '/orders.txt', 'w').write('\n'.join(lines) + '\n'); s.say('%d bytes of lens messages, %d changes' % (len(b), len(lines)))
    if FLASH and not s.fetch_writes(cam, sh): return False
    s.copy(cam, sh, 'program.mem', *s.MEMORY['program'])
    return 'FINISHED' in log and 'lenslog returned 0' in log

if __name__ == '__main__':
    if len(sys.argv) > 1 and not FLASH: print('\n'.join(orders(open(sys.argv[1] + '/lens.log', 'rb').read()))); raise SystemExit
    subprocess.run(['bash', 'tools/build_helpers.sh'], check=True, stdout=subprocess.DEVNULL); subprocess.run(['bash', 'tools/build_nloader.sh'], check=True, stdout=subprocess.DEVNULL)
    s.FILES = {'livesnap': 'build/livesnap', 'lenslog': 'build/lenslog', 'unplug.ko': 'build/nloader/a5100_unplug.ko', 'plug.ko': 'build/nloader/a5100_plug.ko', 'livelens.sh': 'mainline/initramfs/livelens.sh'}
    if FLASH: s.FILES |= {'trace.ko': 'build/nloader/a5100_trace.ko', 'livestill.sh': 'mainline/initramfs/livestill.sh'}
    s.SCRIPT = 'livelens.sh'
    s.OUT = next(d for d in ('build/live/lens%d' % n for n in range(1, 1000)) if not os.path.exists(d)); os.makedirs(s.OUT, mode=0o700); s.say('results go to', s.OUT)
    if '054c:08e7' not in s.h.usb(): raise SystemExit('the camera is not on')
    raise SystemExit(0 if s.record('waits up to ten minutes for the zoom lever', fetch, 900) else 1)
