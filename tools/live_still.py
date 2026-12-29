"""Record how Sony's software takes a full photo: every write to the picture hardware with its time, then the memory with the raw picture. Memory only, no flash. The photo is saved on the card as usual.

live_still.py [SECONDS TO WAIT FOR THE CAMERA] [now]     now: the camera is on already
live_still.py fetch                                    copy the last recording again, before the camera is switched off
Camera on with the cable in and a card, the rest needs no hands. livesnap brings up live view, mainline/initramfs/livestill.sh takes the photo with mainline/nloader/trace.c loaded and reports the cable as in again.
Results: build/live/still*/ (private: it shows what the camera sees). tools/still_log.py reads them."""
import io, os, re, struct, subprocess, sys, time
sys.path.insert(0, 'tools')
import live_snap as ls
WV, SNAP, say, h = ls.WV, ls.SNAP, ls.say, ls.h
SCRIPT = 'livestill.sh'
FILES = {'livesnap': 'build/livesnap', 'unplug.ko': 'build/nloader/a5100_unplug.ko', 'plug.ko': 'build/nloader/a5100_plug.ko', 'trace.ko': 'build/nloader/a5100_trace.ko', 'livestill.sh': 'mainline/initramfs/livestill.sh'}
KERNEL_LOG = (0x834e0000, 0x20000)
MEMORY = {'program': (0x82d90000, 0x13b1000), 'work': (0x8e680000, 0x1980000), 'picture': (0x90000000, 0xc000000), 'yuv': (0xa9800000, 0x2dd0000), 'high': (0xbb000000, 0x5000000)}
def service(work):
    for left in (3, 2, 1, 0):  # the change to service mode sometimes fails; it can be tried again without a restart
        try: return ls.service(work)
        except (SystemExit, Exception) as e:
            say('service mode failed: %s %s, tries left %d' % (type(e).__name__, e, left))
            if not left: raise
            time.sleep(5)
            if not h.usb() and not any(h.wait_usb(i, 1) for i in ('054c:08e7', '054c:0336', '054c:02a9') * 40): raise
def start(cam, sh):
    for _ in range(3):  # left over from an earlier recording
        if SNAP not in sh('cat /proc/mounts'): break
        sh('umount %s' % SNAP, 1)
    sh('mkdir -p %s; mount -t tmpfs -o size=24m tmpfs %s' % (SNAP, SNAP), 1)
    if SNAP not in sh('cat /proc/mounts'): raise SystemExit('no RAM disk, nothing started')
    for name, local in FILES.items(): cam.writeFile(WV + '/' + name, open(local, 'rb').read())
    sh('chmod 755 %s/livesnap' % WV, 1); sizes = sh('ls -l %s' % WV)
    for name, local in FILES.items():
        if not any(l.split()[-1] == name and str(os.path.getsize(local)) in l.split() for l in sizes.splitlines() if l.split()): raise SystemExit('%s did not arrive whole, nothing started\n%s' % (name, sizes))
    open(OUT + '/start.txt', 'w').write(sh('cat /proc/meminfo; cat /proc/buddyinfo; cat /proc/mounts; lsmod'))
    sh('%s/livesnap %s 21600 600 999999 %s/%s' % (WV, SNAP, WV, SCRIPT), 1); time.sleep(3); log = sh('cat %s/log' % SNAP); print(log)
    if 'round, pages changed 0' not in log: raise SystemExit('the watcher did not start')
def copy(cam, sh, name, at, size):
    """Physical memory to a file. Straight from service mode, or through the RAM disk if that is refused."""
    t = time.time(); path = '%s/%s' % (OUT, name); f = open(path, 'wb'); step = 1 << 24
    for a in range(at, at + size, step):
        n = min(step, at + size - a)
        for how in ('memory', 'file'):
            b = io.BytesIO()
            try:
                if how == 'memory': cam.readMemory(a, n, b)
                else:
                    for k in range(a, a + n, 1 << 23):
                        m = min(1 << 23, a + n - k); sh('dd if=/dev/mem of=%s/x bs=4096 skip=%d count=%d 2>/dev/null' % (SNAP, k >> 12, (m + 4095) >> 12), 2); cam.readFile(SNAP + '/x', b)
            except Exception as e: say('%s at %x by %s: %s %s' % (name, a, how, type(e).__name__, e)); continue
            if len(b.getvalue()) >= n: break
        d = b.getvalue()[:n]; f.write(d + bytes(n - len(d)))
        if len(d) < n: say('%s at %x: only %d of %d bytes' % (name, a, len(d), n))
    f.close(); say('%s: %d bytes, %.1f s' % (name, os.path.getsize(path), time.time() - t))
def fetch_writes(cam, sh):
    log = sh('cat %s/log' % SNAP); print(log); open(OUT + '/log', 'w').write(log)
    for n in ('dmesg', 'interrupts', 'mounts'):
        b = io.BytesIO()
        try: cam.readFile(SNAP + '/' + n, b)
        except Exception as e: say('no', n, type(e).__name__)
        open('%s/%s' % (OUT, n), 'wb').write(b.getvalue())
    copy(cam, sh, 'klog', *KERNEL_LOG); text = (open(OUT + '/dmesg', 'rb').read() + open(OUT + '/klog', 'rb').read()).decode(errors='replace')
    lines = sorted(set(re.findall(r'a5100-trace: [^\n\0]*', text))); open(OUT + '/trace.txt', 'w').write('\n'.join(lines) + '\n'); print('\n'.join(l for l in lines if ': chunk' not in l))
    done = re.search(r'DONE, (\d+) records of (\d+)', '\n'.join(lines)); chunks = {int(a): int(b, 16) for a, b in re.findall(r'chunk (\d+) at ([0-9a-f]+)', '\n'.join(lines))}
    if not done: say('THE RECORDER DID NOT FINISH'); return False
    n = min(int(done.group(1)), int(done.group(2))); per = (1 << 20) // 24; raw = b''
    for i in range((n + per - 1) // per): copy(cam, sh, 'chunk', chunks[i], 1 << 20); raw += open(OUT + '/chunk', 'rb').read()[:per * 24]
    open(OUT + '/writes.bin', 'wb').write(raw[:n * 24]); os.path.exists(OUT + '/chunk') and os.remove(OUT + '/chunk'); say('%d writes fetched' % n)
    return True
def fetch(cam, sh):
    if not fetch_writes(cam, sh): return False
    for name, area in MEMORY.items(): copy(cam, sh, name + '.mem', *area)
    return True
def record(what, fetch, seconds=400):
    """Start the watcher, wait until the camera has reported the cable as out and in again, and fetch."""
    service(start); h.wait_usb('054c:08e7', 30)
    say('READY: the camera reports the cable as out by itself, brings up live view and ' + what); end = time.time() + seconds; gone = None
    while time.time() < end:  # out means gone for 8 s, the camera also drops off for a second by itself
        if '054c:08e7' in h.usb():
            if gone and time.time() - gone > 8: break
            gone = None
        elif not gone: gone = time.time(); say('cable out')
        time.sleep(.5)
    else: raise SystemExit('the camera did not come back: please pull the cable and plug it in again, then run this with "fetch"')
    say('cable back'); time.sleep(6); done = service(fetch); say('RECORDED' if done else 'NOT COMPLETE'); return done
if __name__ == '__main__':
    if 'fetch' in sys.argv:
        OUT = max((d for d in ('build/live/still%d' % n for n in range(1, 1000)) if os.path.exists(d)), key=os.path.getmtime); say('results go to', OUT); raise SystemExit(0 if service(fetch) else 1)
    subprocess.run(['bash', 'tools/build_helpers.sh'], check=True, stdout=subprocess.DEVNULL); subprocess.run(['bash', 'tools/build_nloader.sh'], check=True, stdout=subprocess.DEVNULL)
    OUT = next(d for d in ('build/live/still%d' % n for n in range(1, 1000)) if not os.path.exists(d)); os.makedirs(OUT, mode=0o700); say('results go to', OUT)
    if '054c:08e7' in h.usb() and 'now' not in sys.argv:
        say('the camera is already on, waiting until it is switched off')
        while '054c:08e7' in h.usb(): time.sleep(1)
    say('waiting for the camera to be switched on')
    if not h.wait_usb('054c:08e7', int(sys.argv[1]) if len(sys.argv) > 1 else 7200): raise SystemExit('not switched on')
    if 'now' not in sys.argv: time.sleep(10)
    raise SystemExit(0 if record('takes one photo', fetch) else 1)
