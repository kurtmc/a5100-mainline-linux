"""Record Sony's camera software while its live view runs, to learn how the image sensor's picture reaches memory. Reads camera memory only.

live_snap.py [SECONDS TO WAIT FOR THE CAMERA]
The camera is switched on with the cable in. When told, unplug the cable, leave live view on the screen for a minute, plug it in again.
Results: build/live/. The recorder is mainline/initramfs/livesnap.c. Everything it keeps on the camera is in a RAM disk."""
import io, os, re, sys, time
sys.path.insert(0, 'tools')
import screen_hunt as h, senser
WV = '/android/mnt/wv_cache'; SNAP = WV + '/snap'; OUT = 'build/live'
def say(*a): print(time.strftime('%T'), *a, flush=True)
def service(work):
    """Enter service mode, call work(cam, shell), leave again."""
    with senser.importDriver('libusb') as driver:
        cam, auth = senser.to_senser(driver)
        try: return work(cam, lambda c, t=3: senser.run_cmd(cam, c, t).decode(errors='replace').replace('\r', ''))
        finally:
            try: auth.stop()
            except Exception: pass
def start(cam, sh):
    for f in ('meminfo', 'interrupts', 'buddyinfo', 'iomem'): open('%s/start-%s.txt' % (OUT, f), 'w').write(sh('cat /proc/' + f))
    free = int(re.search(r'MemFree:\s+(\d+)', open(OUT + '/start-meminfo.txt').read()).group(1)); reserve = max(15000, min(60000, free // 3)); say('free memory %d KB, leaving %d' % (free, reserve))
    sh('mkdir -p %s; mount -t tmpfs -o size=280m tmpfs %s' % (SNAP, SNAP), 1)
    if SNAP not in sh('cat /proc/mounts'): raise SystemExit('no RAM disk, nothing started')  # never write anywhere else
    cam.writeFile(WV + '/livesnap', open('build/livesnap', 'rb').read()); sh('chmod 755 %s/livesnap' % WV, 1)
    limit = 1000
    for _ in range(2):
        sh('%s/livesnap %s 420 %d %d' % (WV, SNAP, limit, reserve), 1); time.sleep(3); log = sh('cat %s/log' % SNAP); print(log)
        first = re.search(r'round, pages changed 0 (\d+)', log)
        if not first: raise SystemExit('the recorder did not start')
        if int(first.group(1)) * 3 < limit: return True
        limit = int(first.group(1)) * 4; sh('kill $(pidof livesnap)', 1); say('busy even without live view, limit now', limit)
    return True
def fetch(cam, sh):
    log = sh('cat %s/log' % SNAP); print(log); open(OUT + '/log', 'w').write(log)
    names = [n for n in re.findall(r'[a-z]+(?:[-.][a-z0-9]+)?', sh('ls -1 %s | cat' % SNAP)) if re.fullmatch(r'(irq.*|changed|(program|work|picture)(\.0)?)', n)]
    for n in sorted(set(names), key=lambda n: (n in ('program', 'work', 'picture'), n)):
        b = io.BytesIO(); t = time.time()
        try: cam.readFile(SNAP + '/' + n, b)
        except Exception as e: say('could not fetch', n, type(e).__name__); continue
        open('%s/%s' % (OUT, n), 'wb').write(b.getvalue()); say('fetched %s, %d bytes, %.1f s' % (n, len(b.getvalue()), time.time() - t))
    if 'DONE' in log: sh('umount %s; rm -f %s/livesnap' % (SNAP, WV), 1)
    return 'DONE' in log
if __name__ == '__main__':
    os.makedirs(OUT, mode=0o700, exist_ok=True)
    say('waiting for the camera')
    if not h.wait_usb('054c:08e7', int(sys.argv[1]) if len(sys.argv) > 1 else 7200): raise SystemExit('not switched on')
    time.sleep(10); service(start); time.sleep(4); h.wait_usb('054c:08e7', 30)
    say('RECORDER RUNNING: unplug the cable now')
    end = time.time() + 400; seen = time.time()
    while time.time() < end and time.time() - seen < 6:  # out means gone for 6 s, the camera also drops off for a second by itself
        if '054c' in ' '.join(h.usb()): seen = time.time()
        time.sleep(.5)
    say('cable out' if time.time() < end else 'cable was not unplugged')
    if not h.wait_usb('054c:08e7', 600): raise SystemExit('the camera did not come back')
    say('cable back'); time.sleep(6); say('RECORDED' if service(fetch) else 'NOT COMPLETE')
