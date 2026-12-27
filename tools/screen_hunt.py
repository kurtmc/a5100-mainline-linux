"""One power-on, no more button presses: film the screen, switch to mainline, then find the setting that shows our picture memory.

screen_hunt.py plan   write and check every script, touch nothing
screen_hunt.py run    wait for the camera to be switched on, then do everything (RAM only, no flash writes)
screen_hunt.py resume [NAME]   mainline is already running: carry on after step NAME
Results: build/hunt/log.txt, build/hunt/frames/*.jpg (two a second, lower half of the webcam only)
"""
import glob, itertools, os, re, subprocess, sys, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(ROOT)
OUT, FRAMES = 'build/hunt', 'build/hunt/frames'
PICTURE = 0x92ec0000                       # Sony's live menu picture, 640x480, 16 bits a pixel
WHITE, BLACK = 0xffffffff, 0x000f000f
LCD, SECOND = 0xf3445538, 0xf3446538       # layer switches of the two outputs; Sony's code sets only bits 0, 1, 8 and 12
FIELDS = 0x1103
# Bits Sony's start-up sets that were 0 on the camera on 28 Dec, tried only if the layer switches are not enough
EXTRA = [(0xf3440760, 1 << 24), (0xf3440700, 1 << 16)]

def log(*a):
    line = time.strftime('%H:%M:%S ') + ' '.join(str(x) for x in a); print(line, flush=True)
    with open(OUT + '/log.txt', 'a') as f: f.write(line + '\n')

def script(name, writes, colour):
    path = '%s/%s.txt' % (OUT, name)
    with open(path, 'w') as f:
        f.write('w f2a00028 0 1000\n')     # Sony's first display clock write; the clock is already on, so it changes nothing
        for addr, keep, value in writes: f.write('w %x %x %x\nr %x\n' % (addr, keep, value, addr))
        f.write('solid %x 320 480 %x\nframe\nframe\n' % (PICTURE, colour))
    return path

def steps():
    combos = [sum(b for b, on in zip((1, 2, 0x100, 0x1000), bits) if on) for bits in itertools.product((0, 1), repeat=4)]
    for reg, tag in ((LCD, 'lcd'), (SECOND, 'second')):
        for v in [0x1001, 0x1003, 1, 3] + [c for c in combos if c not in (0x1001, 0x1003, 1, 3)]:
            other, value = (SECOND, 0x1102) if reg == LCD else (LCD, 2)  # the other output goes back to what the camera had
            yield '%s-%04x' % (tag, v), [(other, ~FIELDS & 0xffffffff, value), (reg, ~FIELDS & 0xffffffff, v)]
    for bits in ((1, 0), (0, 1), (1, 1)):
        yield 'extra-%d%d' % bits, [(SECOND, ~FIELDS & 0xffffffff, 0x1102), (LCD, ~FIELDS & 0xffffffff, 0x1001)] + [(a, ~b & 0xffffffff, b * on) for (a, b), on in zip(EXTRA, bits)]

def plan():
    files = [script(n + c, w, v) for n, w in steps() for c, v in (('-white', WHITE), ('-black', BLACK))]
    r = subprocess.run([sys.executable, '-I', 'tools/check_script.py'] + files, capture_output=True, text=True)
    print(r.stdout[-400:], r.stderr[-400:]); print(len(files), 'scripts,', 'all accepted' if r.returncode == 0 else 'REFUSED')
    return r.returncode == 0

def usb():
    ids = set()
    for d in glob.glob('/sys/bus/usb/devices/*/idVendor'):
        try: v = open(d).read().strip(); p = open(d.replace('idVendor', 'idProduct')).read().strip()
        except OSError: continue
        if v in ('054c', '0525'): ids.add(v + ':' + p)
    return ids

def wait_usb(want, seconds):
    end, last = time.time() + seconds, None
    while time.time() < end:
        now = usb()
        if now != last: log('usb', sorted(now)); last = now
        if want in now: return True
        time.sleep(0.3)
    return False

def pixels(path):
    return subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-vf', 'crop=560:240:240:20,scale=56:24:flags=area', '-frames:v', '1', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], capture_output=True).stdout

def look():
    """The first frame taken at least 0.8 s from now."""
    t = time.time() + 0.8
    for _ in range(60):
        time.sleep(0.2); f = sorted(glob.glob(FRAMES + '/*.jpg'))
        if len(f) > 1 and os.path.getmtime(f[-2]) > t: return f[-2]
    raise SystemExit('the webcam stopped')

def play(name):
    r = subprocess.run(['tools/play.sh', '%s/%s.txt' % (OUT, name)], capture_output=True, text=True, timeout=90)
    if r.returncode: log(name, 'failed', (r.stdout + r.stderr)[-300:]); return False
    return True

def compare(name):
    """How much brighter the panel is for white than for black (a reflection of somebody moving can go either way), or None."""
    if not play(name + '-white'): return None
    a = look()
    if not play(name + '-black'): return None
    b = look(); x, y = pixels(a), pixels(b); d = [p - q for p, q in zip(x, y)]
    log('%-12s white-black %+.1f  any change %.1f  %s %s' % (name, sum(d) / len(d), sum(map(abs, d)) / len(d), os.path.basename(a), os.path.basename(b)))
    return sum(d) / len(d)

def sweep(after=None):
    names = [n for n, _ in steps()]
    for name in names[names.index(after) + 1 if after else 0:]:
        for _ in range(3):                  # a hit must repeat three times
            d = compare(name)
            if d is None: raise SystemExit('the camera stopped answering')
            if d < 5: break
        else:
            log('THE SCREEN FOLLOWS OUR PICTURE with', name); return [name]
    log('no setting showed our picture'); return []

def film_start():
    os.makedirs(FRAMES, exist_ok=True); n = len(glob.glob(FRAMES + '/*.jpg')) + 1
    return subprocess.Popen(['ffmpeg', '-loglevel', 'error', '-f', 'v4l2', '-input_format', 'mjpeg', '-video_size', '1920x1080', '-i', '/dev/video0',
        '-vf', 'fps=2,crop=iw*0.5:ih*0.5:iw*0.25:ih*0.5', '-q:v', '3', '-start_number', str(n), '-y', FRAMES + '/%05d.jpg'], stdin=subprocess.DEVNULL)

def resume(after):
    film = film_start()
    try: time.sleep(3); return 0 if sweep(after) else 2
    finally: film.terminate(); film.wait()

def run():
    if not plan(): return 1
    os.makedirs(FRAMES, exist_ok=True)
    if '054c:0994' not in usb() and '054c:08e7' not in usb(): log('the camera is not plugged in as expected:', usb())
    log('waiting for the camera to be switched on')
    if not wait_usb('054c:08e7', 2 * 3600): log('it was never switched on'); return 1
    film = film_start()
    try:
        time.sleep(30); log('Sony software up, photo', look())
        log('switching to mainline')
        with open(OUT + '/load.log', 'w') as f:
            subprocess.run(['.venv/bin/python', 'tools/senser.py', 'load', 'build/nloader/payload.bin', 'build/nloader/a5100_nload.ko'], stdout=f, stderr=subprocess.STDOUT, timeout=150)
        if not wait_usb('0525:a4a7', 40): log('mainline did not appear'); return 1
        time.sleep(4); log('mainline up, photo', look())
        with open(OUT + '/registers.txt', 'w') as f: subprocess.run(['.venv/bin/python', 'build/post/livecmp.py'], stdout=f, stderr=subprocess.STDOUT, timeout=120)
        log('registers saved'); hits = sweep()
    finally:
        film.terminate(); film.wait()
    return 0 if hits else 2

if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    sys.exit((0 if plan() else 1) if sys.argv[1:] == ['plan'] else run() if sys.argv[1:] == ['run'] else resume(sys.argv[2] if len(sys.argv) > 2 else None) if sys.argv[1:2] == ['resume'] else print(__doc__) or 1)
