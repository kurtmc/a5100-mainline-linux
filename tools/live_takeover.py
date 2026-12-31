"""Switch to mainline Linux while the camera's live view is running, so the image sensor is already set up and sending pictures. Memory only, no flash.

live_takeover.py [SECONDS TO WAIT FOR THE CAMERA] [now] [stay]     now: the camera is on already. stay: fewer tests, then mainline goes on running for 20 minutes
Camera on with the cable in, the rest needs no hands: livesnap tells Sony's software that the cable is out (mainline/nloader/unplug.c) and presses the shutter button half way.
On the camera: mainline/initramfs/livesnap.c waits for live view, livejump.sh samples the hardware and starts mainline."""
import os, struct, subprocess, sys, time
sys.path.insert(0, 'tools')
import live_check, live_profile, live_snap as ls
OUT = 'build/live/take'; WV, SNAP = ls.WV, ls.SNAP; say = ls.say
FILES = {'livesnap': 'build/livesnap', 'regsnap': 'build/regsnap', 'livejump.sh': 'mainline/initramfs/livejump.sh', 'regs.txt': 'build/live/regs.txt', 'regs2.txt': 'build/live/regs2.txt', 'regs3.txt': 'build/live/regs3.txt',
         'develop': 'build/develop', 'unplug.ko': 'build/nloader/a5100_unplug.ko', 'payload.bin': 'build/nloader/payload.bin', 'mod.ko': 'build/nloader/a5100_nload.ko'}
if os.environ.get('GOODNIGHT'): FILES['goodnight'] = os.environ['GOODNIGHT']  # only for tests: on 31 Dec 2026 it stopped the whole camera (mainline/initramfs/goodnight.c)
DEVELOP = ['build/live/take20/1-frames-2000-m-raw-a.mem', 'build/live/take22/6-frames-10000-m-raw-a.mem']  # raw pictures taken by mainline. Sony's live view makes colour pictures from them (mainline/initramfs/develop.c)
SAMPLES = {'regs': 0x90f10000, 'regs2': 0x90f60000, 'regs3': 0x90fb0000}  # where livejump.sh keeps them
PICTURES = {'live-a': 0x93022000, 'live-b': 0x930ed800}; FRAME = 640 * 360 * 2  # found in the first recording
WATCH = [a + 0x28000 for a in PICTURES.values()] + [0x930c4000, 0x9318f800, 0x94a78000, 0x94d28000, 0x9336d000, 0x96578000]
PORTS = {'scaler a': 0xf30a1200, 'scaler b': 0xf30b1200}  # each has an input port (address +0x20, size +0x24) and an output port (+0xa0, +0xa4). The output should name a colour buffer, 0x93022000 or 0x930ed800
def build():
    """Always build what goes to the camera: run 6 lost a test because the module was older than its source."""
    subprocess.run(["gcc", "-O2", "-Wall", "-Wno-parentheses", "-Wno-unused-function", "-o", "build/check_test", 'mainline/nloader/check_test.c'], check=True)
    with open('build/check_test.bin', 'wb') as f: subprocess.run(['build/check_test'], check=True, stdout=f)
    for script in ('tools/build_helpers.sh', 'tools/build_nloader.sh'): subprocess.run(['bash', script], check=True, stdout=subprocess.DEVNULL)
    os.makedirs('build/live/pictures', mode=0o700, exist_ok=True)
    for i, f in enumerate([f for f in DEVELOP if os.path.exists(f)], 1):
        name = 'picture%d' % i; open('build/live/pictures/' + name, 'wb').write(open(f, 'rb').read(570 * 1152)); FILES[name] = 'build/live/pictures/' + name
    say('helpers and loader module built from the current sources')
def png(uyvy, to):
    """640x360 UYVY as a PNG file."""
    from PIL import Image
    y = uyvy[1::2]; half = lambda n: bytes(b for u in uyvy[n::4] for b in (u, u))
    Image.merge('YCbCr', [Image.frombytes('L', (640, 360), bytes(p)) for p in (y, half(0), half(2))]).convert('RGB').save(to)
def film():
    """One webcam picture a second of the camera's screen (lower half only), so that a restart during the switch can be seen afterwards."""
    try: return subprocess.Popen(['ffmpeg', '-loglevel', 'error', '-f', 'v4l2', '-video_size', '1920x1080', '-input_format', 'mjpeg', '-i', '/dev/video0', '-t', '300', '-vf', 'fps=1,crop=iw:ih/2:0:ih/2', OUT + '/screen-%03d.jpg'], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError as e: say('no webcam:', e)
def start(cam, sh):
    for _ in range(3):  # left over from an earlier recording
        if SNAP not in sh('cat /proc/mounts'): break
        sh('umount %s' % SNAP, 1)
    sh('mkdir -p %s; mount -t tmpfs -o size=4m tmpfs %s' % (SNAP, SNAP), 1)
    if SNAP not in sh('cat /proc/mounts'): raise SystemExit('no RAM disk, nothing started')
    if ' %s tmpfs ' % WV not in sh('cat /proc/mounts'): raise SystemExit('%s is not a RAM disk, nothing written' % WV)
    for name, local in FILES.items():
        try: cam.writeFile(WV + '/' + name, open(local, 'rb').read())
        except Exception: say('the camera refused %s, %d bytes\n%s' % (name, os.path.getsize(local), sh('ls -la %s; cat /proc/meminfo' % WV))); raise
    sh('cd %s && chmod 755 livesnap regsnap develop; [ ! -e goodnight ] || chmod 755 goodnight' % WV, 1); sizes = sh('ls -l %s' % WV)
    for name, local in FILES.items():
        if not any(l.split()[-1] == name and str(os.path.getsize(local)) in l.split() for l in sizes.splitlines() if l.split()): raise SystemExit('%s did not arrive whole, nothing started\n%s' % (name, sizes))
    sh('%s/livesnap %s 21600 600 999999 %s/livejump.sh' % (WV, SNAP, WV), 1); time.sleep(3); log = sh('cat %s/log' % SNAP); print(log)
    if 'round, pages changed 0' not in log: raise SystemExit('the watcher did not start')
def sony_log(cam, sh): log = sh('cat %s/log' % SNAP); print(log); open(OUT + '/log', 'w').write(log)
def sample(raw):
    if len(raw) < 8: return None
    n, rounds = struct.unpack_from('<2I', raw)
    if not 0 < n <= 1200 or not 0 < rounds <= 1000: return None
    addrs = struct.unpack_from('<%dI' % n, raw, 8); rows = [struct.unpack_from('<%dI' % (n + 1), raw, 8 + 4 * n + k * 4 * (n + 1)) for k in range(rounds) if 8 + 4 * n + (k + 1) * 4 * (n + 1) <= len(raw)]
    return addrs, rows
def collect(port=None):
    """Copy what the switch left behind: samples, pictures, clock registers."""
    import camsh
    cam = camsh.Camera(port); run = lambda c, t=30: cam.run(c, t)[1].decode(errors='replace')
    for n in ('regsnap', 'grab'): cam.push(open('build/' + n, 'rb').read(), '/tmp/' + n)
    run('chmod 755 /tmp/regsnap /tmp/grab')
    def memory(name, at, size):
        said = run('/tmp/grab %x %x /tmp/x; echo $?' % (at, size)).strip(); d = cam.pull('/tmp/x')
        if said != '0' or len(d) != size: say('%s: copy failed, %s, %d of %d bytes' % (name, said, len(d), size))
        open('%s/%s' % (OUT, name), 'wb').write(d); return d
    print(run('uname -r; uptime')); got = {n: sample(memory(n + '.bin', a, 80 * 4096)) for n, a in SAMPLES.items()}
    for n, s in got.items(): say(n, 'sampled under Sony: %d registers, %d rounds, %d ms' % (len(s[0]), len(s[1]), s[1][-1][0] // 1000) if s else 'NOT KEPT')
    say('check before the switch\n' + live_check.summary(memory('check.bin', 0x90f08000, 0x8000)) + '\n' + live_check.shots(memory('shots.bin', 0x90fe0000, 0x8000)))
    p = live_profile.load(memory('profile.bin', 0x90fe8000, 0x18000)); say('profile of Sony\'s software:', '%d records of %d tasks' % (len(p[1]), len(p[0])) if p else 'NONE')
    report = struct.unpack('<16I', memory('develop.bin', 0x94ad0800, 64)); done = report[1] if report[0] == 0x4c564544 else 0
    say('developed by Sony\'s live view: %d pictures; looks and rebuilt lists %s, addresses right after it %d of 32' % (done, report[2:2 + 2 * done], report[8]))
    for i, at in enumerate((0x94bd0800, 0x94c41000, 0x94e81000, 0x94ef1800)[:2 * done]):
        n = 'developed-%d%s' % (i // 2 + 1, 'ab'[i % 2]); png(memory(n + '.uyvy', at, FRAME), '%s/%s.png' % (OUT, n))
    for n in ('raw-a', 'raw-b'):  # the loader marked both after it stopped Sony's software, so a picture without marks is from its own loop
        d = memory(n + '-check.mem', *BUFFERS[n]); left = sum(d[i:i + 4] == b'\xc3\xc3\x5a\x5a' for i in range(0, len(d) - 3, 4)); say(n, 'marks left:', left)
    def snap(name, addrs, rounds, ms): cam.push((' '.join('%x' % a for a in addrs) + '\n').encode(), '/tmp/l'); say(name, run('/tmp/regsnap /dev/mem /tmp/l /tmp/o %d %d; echo returned $?' % (rounds, ms)).strip()); d = cam.pull('/tmp/o'); open('%s/%s.bin' % (OUT, name), 'wb').write(d); return sample(d)
    a, rows = snap('memory', WATCH, 100, 10)
    for i, x in enumerate(a): say('picture memory %x changed %d times in %d ms' % (x, sum(p[i + 1] != q[i + 1] for p, q in zip(rows, rows[1:])), rows[-1][0] // 1000))
    for n, at in PICTURES.items(): memory(n + '.uyvy', at, FRAME)
    say('pictures copied')
    if not got['regs']: return
    clocks = [x for x in got['regs'][0] if x >> 16 == 0xf2a3]
    if not clocks: return say('hardware sample skipped: no clock registers to compare')
    a, rows = snap('clocks', clocks, 1, 1); before = dict(zip(got['regs'][0], got['regs'][1][-1][1:]))
    off = {'%x' % x: '%x>%x' % (before[x], v) for x, v in zip(a, rows[0][1:]) if before[x] & ~v}; say('clocks that mainline turned off:', off or 'none')
    if off: return say('hardware sample skipped: look at the clocks first')  # reading a block without its clock can stop the camera
    for n, s in got.items():
        if s: snap(n + '-mainline', s[0], 120, 2)
TESTS = ['frames 2000 m', 'frames 2000 m', 'frames 2000', 'frames 2000 mo', 'frames 2000 ms', 'frames 10000 m']  # a file from tools/live_scripts.py, or the helper mainline/initramfs/frames.c with its options
BUFFERS = {'raw-a': (0x94a28800, 0x2b0800), 'raw-b': (0x94cd9000, 0x2b0800), 'live-a': (PICTURES['live-a'], FRAME), 'live-b': (PICTURES['live-b'], FRAME)}
def colour(cam):
    """Make colour pictures under mainline with the picture units (mainline/initramfs/colour.c): the raw pictures that Sony's live view has developed in this run, to compare, then the two that mainline took last."""
    from PIL import Image, ImageChops, ImageStat
    run = lambda c, t=30: cam.run(c, t)[1].decode(errors='replace').strip(); cam.push(open('build/colour', 'rb').read(), '/tmp/colour'); run('chmod 755 /tmp/colour'); works = None
    def make(name, at, options=''):
        nonlocal works
        if works == 'none': return  # the first picture failed with every choice
        for unit in [works] if works else ['b', 'a']:  # Sony's live view uses b
            out = run('/tmp/colour %x %s %s; echo "exit $?"' % (at, unit, options), 20); say('colour picture', name, 'scaler', unit + '\n' + out)
            if 'exit 0' in out: works = unit; break
        else: works = works or 'none'; return
        run('/tmp/grab %x %x /tmp/x' % (PICTURES['live-a'], FRAME)); d = cam.pull('/tmp/x'); open('%s/linux-%s.uyvy' % (OUT, name), 'wb').write(d); png(d, '%s/linux-%s.png' % (OUT, name)); return d
    for n in ('raw-b', 'raw-a'): make(n, BUFFERS[n][0])  # first, because the next ones replace the raw pictures
    for i, f in enumerate([f for f in DEVELOP if os.path.exists(f)], 1):
        cam.push(open(f, 'rb').read(570 * 1152), '/tmp/raw'); d = make('developed-%d' % i, BUFFERS['raw-a'][0], '/tmp/raw')
        if d and os.path.exists('%s/developed-%da.png' % (OUT, i)):
            a, b = (Image.open('%s/%s-%d%s.png' % (OUT, *x)) for x in (('linux-developed', i, ''), ('developed', i, 'a'))); say('picture %d: mean difference between Linux and Sony, of 255:' % i, ' '.join('%.2f' % x for x in ImageStat.Stat(ImageChops.difference(a, b)).mean))
def tests(port=None, scripts=TESTS, back=True):
    """Run the prepared scripts one after another and look for new pictures after each. Then restart into Sony's software, so the battery is not left running."""
    import camsh
    files = [f for f in scripts if not f.startswith('frames ')]
    for f in files: subprocess.run([sys.executable, 'tools/check_script.py', f], check=True, stdout=subprocess.DEVNULL)
    cam = camsh.Camera(port); run = lambda c, t=30: cam.run(c, t)[1].decode(errors='replace').strip()
    for n in ('play', 'grab', 'frames'): cam.push(open('build/' + n, 'rb').read(), '/tmp/' + n)
    run('chmod 755 /tmp/play /tmp/grab /tmp/frames'); sums = lambda: {n: run('/tmp/grab %x %x /tmp/x && md5sum /tmp/x' % b)[:32] for n, b in BUFFERS.items()}
    old = sums(); report = open(OUT + '/tests.txt', 'w'); works = 'm'
    for i, f in enumerate(scripts, 1):
        n = '%d-%s' % (i, os.path.basename(f).replace(' ', '-')); command = '/tmp/' + f
        if f in files: cam.push(open(f, 'rb').read(), '/tmp/s'); command = '/tmp/play /tmp/s'
        out = run(command + '; echo "exit $?"', 40); new = sums(); fresh = [b for b in new if new[b] != old[b]]; old = new
        say('test', n, '| new picture data in:', ' '.join(fresh) or 'none'); print(out); report.write('== %s, new: %s\n%s\n' % (n, fresh, out)); report.flush()
        if f.startswith('frames ') and 'STARTED ' in out and 'STARTED 0' not in out: works = (f.split() + ['', ''])[2]
        for b in fresh: run('/tmp/grab %x %x /tmp/x' % BUFFERS[b]); open('%s/%s-%s.mem' % (OUT, n, b), 'wb').write(cam.pull('/tmp/x'))
    colour(cam)
    for n in SAMPLES if back else ():  # the same registers once more while the helper works, to compare with Sony's own frames (tools/live_compare.py)
        s = sample(open('%s/%s.bin' % (OUT, n), 'rb').read())
        if not s: continue
        cam.push((' '.join('%x' % a for a in s[0]) + '\n').encode(), '/tmp/l')
        said = run('/tmp/frames 4000 ' + works + ' > /tmp/f & sleep 1; /tmp/regsnap /dev/mem /tmp/l /tmp/o 120 10; echo returned $?; wait; grep STARTED /tmp/f'); open('%s/%s-frames.bin' % (OUT, n), 'wb').write(cam.pull('/tmp/o')); say(n, 'sampled with the helper:', said)
    for n, at in PORTS.items():  # last, one block at a time: nobody has read these before
        cam.push((' '.join('%x' % (at + i) for i in range(0, 0x100, 4)) + '\n').encode(), '/tmp/l'); run('/tmp/regsnap /dev/mem /tmp/l /tmp/o 1 1'); s = sample(cam.pull('/tmp/o'))
        say(n, 'memory ports:', ' '.join('%x=%x' % x for x in zip(s[0], s[1][0][1:]) if x[1]) if s else 'not read')
    print(run('dmesg | tail -4'))
    if back: run('(sleep 1; reboot -f) > /dev/null 2>&1 &', 5); say('going back to Sony software')
    else: run('(sleep 1200; reboot -f) > /dev/null 2>&1 &', 5); say('mainline stays for 20 minutes')  # so that the battery does not empty
if __name__ == '__main__':
    build(); OUT = next(d for d in ('build/live/take%d' % n for n in range(2, 1000)) if not os.path.exists(d))  # build/live/take is the snapshot that live_call.py works from
    os.makedirs(OUT, mode=0o700); h = ls.h; say('results go to', OUT)
    if '054c:08e7' in h.usb() and 'now' not in sys.argv:  # run on a fresh start only: the battery has emptied after about 20 minutes before
        say('the camera is already on, waiting until it is switched off')
        while '054c:08e7' in h.usb(): time.sleep(1)
    say('waiting for the camera to be switched on')
    if not h.wait_usb('054c:08e7', int(sys.argv[1]) if len(sys.argv) > 1 else 7200): raise SystemExit('not switched on')
    record = os.environ.get('RECORD')  # a file for what mainline/mach/recorder.c wrote before the restart. As early as possible: Sony's Linux uses that memory, too
    time.sleep(4 if record else 10)
    def begin(cam, sh):
        if record and not os.path.exists(record):
            import live_still as l
            l.OUT, name = os.path.split(os.path.abspath(record)); l.copy(cam, sh, name, 0xbb800000, 0x100000)
        return start(cam, sh)
    for left in (3, 2, 1, 0):  # the change to service mode sometimes fails; it can be tried again without a restart
        try: ls.service(begin); break
        except (SystemExit, Exception) as e:
            say('service mode failed: %s %s, tries left %d' % (type(e).__name__, e, left))
            if not left: raise
            time.sleep(5)
            if not h.usb() and not any(h.wait_usb(i, 1) for i in ('054c:08e7', '054c:0336', '054c:02a9') * 400): raise
    end = time.time() + 21600; gone = None if h.wait_usb('054c:08e7', 30) else time.time() - 30  # leaving service mode makes the camera drop off for a moment
    say('READY: the camera now reports the cable as out by itself, brings up live view and starts mainline. If it does not within two minutes: unplug, half press, wait for Linux text, plug in')
    while time.time() < end:
        now = ' '.join(h.usb())
        if '0525:a4a7' in now: say('mainline is running'); time.sleep(2); collect(); say('COLLECTED'); tests(scripts=TESTS[:1], back=False) if 'stay' in sys.argv else tests(); break
        if '054c' in now: seen = gone and time.time() - gone > 8; gone = gone if seen else None
        elif not gone: gone = time.time(); say('cable out'); film()
        if '054c:08e7' in now and gone and time.time() - gone > 8: say('Sony software came back instead'); time.sleep(6); ls.service(sony_log); break
        time.sleep(.5)
    else: say('nothing came back')
