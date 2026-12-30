"""Record what Sony's software and the power chip tell each other about the flash: popping up, charging, three photos. It only reads memory and presses the shutter button, no flash memory is written.

live_states.py           the camera is on under Sony's software, with the cable in, the flash DOWN and set to fill flash. It brings up live view by itself, then there are ten minutes to let the flash pop up.
                         It takes three photos by itself, and ends about 50 seconds after the flash came up.
live_states.py FOLDER    print the changes of a recording again
Results: build/live/states*/. The recorder is mainline/initramfs/statelog.c."""
import io, os, struct, subprocess, sys
sys.path.insert(0, 'tools')
import live_still as s
WATCHED, SIZE = 0x83342000, 0x3000
FRAMES = {'CA 20': 0x8334417c, 'CA 30': 0x833441fc, 'we 21': 0x833443a0, 'we 31': 0x83344420}  # the last state frame of each kind, 128 bytes
CODES = {0x21: 'CAP_START', 0x22: 'CAP_SETTING', 0x23: 'PREFIRE_START', 0x24: 'PREFIRE_ACCEPT', 0x25: 'PREFIRE_EN', 0x26: 'PREFIRE_CALC', 0x27: 'focal length'}  # in the list of messages

def entries(f):
    i, e = 4, {}
    while i + 4 <= 4 + f[2] and i < 126 and f[i + 1]: e[f[i]] = f[i + 4:i + 4 + f[i + 1]]; i += 4 + f[i + 1]
    return e

def pages(b):
    """The watched memory after each round with a change, as (ms, bytes, offsets that changed)."""
    page, at, t, changed = bytearray(SIZE), 0, None, []
    while at + 24 <= len(b):
        now, where = struct.unpack_from('<2I', b, at)
        if changed and now != t: yield t, bytes(page), changed; changed = []
        t = now; page[where:where + 16] = b[at + 8:at + 24]; changed.append(where); at += 24
    if changed: yield t, bytes(page), changed

def changes(b):
    out, last, seen = [], {}, set()
    for t, page, where in pages(b):
        for name, a in FRAMES.items():
            f = page[a - WATCHED:a - WATCHED + 128]
            if not any(o + 16 > a - WATCHED and o < a - WATCHED + 128 for o in where): continue
            parts = entries(f) if f[0] | 1 == 0x31 else {i: f[i:i + 8] for i in range(0, 120, 8)}
            for k, v in parts.items():
                if last.get((name, k)) != v: out.append('%7d ms  %s %02x: %s' % (t, name, k, v.hex(' '))); last[name, k] = v
        for i in range(0x740, 0x2100):  # packed: u32 size, u32 0x10015, u32 time in us, u32 0, code, 0x80 | length, payload
            if page[i + 4:i + 8] != b'\x15\x00\x01\x00': continue
            n = page[i + 17] & 0x7f; m = page[i + 8:i + 12] + page[i + 16:i + 18 + min(n, 18)]
            if struct.unpack_from('<I', page, i)[0] == min(n, 18) + 2 and m not in seen: seen.add(m); out.append('%7d ms  at %.3f ms %s: %s' % (t, struct.unpack_from('<I', page, i + 8)[0] / 1000, CODES.get(page[i + 16], 'code %02x' % page[i + 16]), page[i + 18:i + 18 + min(n, 18)].hex(' ')))
    return out

def fetch(cam, sh):
    log = sh('cat %s/log' % s.SNAP); print(log); open(s.OUT + '/log', 'w').write(log); b = io.BytesIO(); cam.readFile(s.SNAP + '/states.log', b); b = b.getvalue(); open(s.OUT + '/states.log', 'wb').write(b)
    lines = changes(b); open(s.OUT + '/changes.txt', 'w').write('\n'.join(lines) + '\n'); s.say('%d bytes of states, %d changes' % (len(b), len(lines)))
    return 'FINISHED' in log and 'statelog returned 0' in log

if __name__ == '__main__':
    if len(sys.argv) > 1: print('\n'.join(changes(open(sys.argv[1] + '/states.log', 'rb').read()))); raise SystemExit
    subprocess.run(['bash', 'tools/build_helpers.sh'], check=True, stdout=subprocess.DEVNULL); subprocess.run(['bash', 'tools/build_nloader.sh'], check=True, stdout=subprocess.DEVNULL)
    s.FILES = {'livesnap': 'build/livesnap', 'statelog': 'build/statelog', 'unplug.ko': 'build/nloader/a5100_unplug.ko', 'plug.ko': 'build/nloader/a5100_plug.ko', 'livestates.sh': 'mainline/initramfs/livestates.sh'}
    s.SCRIPT = 'livestates.sh'
    s.OUT = next(d for d in ('build/live/states%d' % n for n in range(1, 1000)) if not os.path.exists(d)); os.makedirs(s.OUT, mode=0o700); s.say('results go to', s.OUT)
    if '054c:08e7' not in s.h.usb(): raise SystemExit('the camera is not on')
    raise SystemExit(0 if s.record('waits up to ten minutes for the flash to pop up', fetch, 900) else 1)
