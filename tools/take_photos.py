"""Take photos with mainline Linux and save them on the camera's memory card. The camera must run mainline already (tools/live_takeover.py now stay).

take_photos.py card            look at the card without changing it
take_photos.py memory N        take N photos into memory, for a test without the card
take_photos.py auto N          take N photos, one every 2 seconds, or 5 with full, and copy them back to build/live/photos to check them
take_photos.py button SECONDS  a photo for each press of the shutter button
Add the word full for photos of 6000x4000 with the lists of tools/still_replay.py in build/fullphoto. Without it a photo is what the screen shows, 640x360.
"""
import datetime, hashlib, os, re, sys, time
sys.path.insert(0, 'tools'); import camsh
MODULE = 'build/modules/lib/modules/7.4.0/kernel/drivers/mmc/host/sdhci_f_sdh30.ko'
FOLDER, OUT = '/mnt/DCIM/199LINUX', 'build/live/photos'
LISTS, FILES = 'build/fullphoto', ('capture.ops', 'develop.ops', 'back.ops', 'table.bin')
FULL = 'full' in sys.argv
say = lambda *a: print(time.strftime('%T'), *a, flush=True)
def shell(cam): return lambda c, t=30: cam.run(c, t)[1].decode(errors='replace').strip()
def disk(run):
    """The card's name. Its number depends on whether the Wi-Fi chip, on the other controller, was found first."""
    return next((n for n in run('ls --color=never /sys/class/block').split() if re.fullmatch(r'mmcblk\d+', n)), None)
def card(cam):
    """Start the card's controller and mount the card read only. Nothing is written."""
    run = shell(cam)
    if not disk(run):
        # single registers that Sony's card driver reads or writes: card and lock switch, pins, clock source, clock gates, divider
        say('before:', run('for a in 0xf2915010 0xf2912340 0xf2912350 0xf2a30010 0xf2a30070 0xf2a32130 0xf2a32140 0xf2a32150; do mem r $a; done | tr "\\n" " "'))
        run('date -u -s "%s"' % datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%d %H:%M:%S'))
        cam.push(open(MODULE, 'rb').read(), '/tmp/sd.ko'); say(run('dmesg -c > /dev/null; insmod /tmp/sd.ko; echo "insmod $?"; for i in 1 2 3 4 5 6 7 8 9 10; do ls /sys/class/block | grep -q mmcblk && break; sleep .5; done; sleep .5; dmesg | tail -30'))
    d = disk(run)
    if not d: return False
    say(d, run('cat /sys/block/%s/size /sys/block/%s/ro /sys/block/%s/device/type; cat /proc/mounts | grep mnt' % (d, d, d)))
    if '/mnt' in run('cat /proc/mounts'): return True
    out = run('mkdir -p /mnt; p=/dev/%sp1; [ -e $p ] || p=/dev/%s; for t in exfat vfat; do mount -t $t -o ro $p /mnt && echo "mounted $t" && break; done; df -m /mnt | tail -1; ls -la /mnt /mnt/DCIM; dmesg | tail -4' % (d, d), 40)
    say(out); return 'mounted ' in out
def writable(cam):
    out = shell(cam)('mount -o remount,rw /mnt && mkdir -p %s && echo writable; ls %s | tail -3' % (FOLDER, FOLDER)); say(out); return 'writable' in out
def photos(cam, seconds, every='0', folder=FOLDER):
    run = shell(cam); cam.push(open('build/photo', 'rb').read(), '/tmp/photo'); run('chmod 755 /tmp/photo'); run('mkdir -p ' + folder); before = run('ls --color=never ' + folder).split()
    if FULL:
        run('mkdir -p /tmp/lists')
        for f in FILES: cam.push(open('%s/%s' % (LISTS, f), 'rb').read(), '/tmp/lists/' + f)
    out = run('/tmp/photo %s %d %s %s; echo "exit $?"' % (folder, seconds, every, '/tmp/lists' * FULL), seconds + 60); say(out)
    # read them again from the card itself, not from memory
    if folder == FOLDER: say(run('cd /; sync; set -- $(grep " /mnt " /proc/mounts); umount /mnt && mount -t $3 -o ro $1 /mnt && echo "mounted again, read only"; dmesg | tail -3'))
    os.makedirs(OUT, mode=0o700, exist_ok=True); new = [f for f in run('ls --color=never ' + folder).split() if f not in before]
    from PIL import Image
    for f in new:
        d = cam.pull('%s/%s' % (folder, f)); to = '%s/%s-%s' % (OUT, time.strftime('%H%M%S'), f); open(to, 'wb').write(d)
        im = Image.open(to); im.load(); say(to, im.size, len(d), 'bytes', hashlib.md5(d).hexdigest()[:8])
    return len(new)
if __name__ == '__main__':
    what = sys.argv[1] if len(sys.argv) > 1 else 'card'; cam = camsh.Camera(); each = 5 if FULL else 2
    if what == 'memory': n = int(sys.argv[2]); say(photos(cam, each * n + 2, str(each), '/tmp/photos'), 'photos in memory'); raise SystemExit
    if not card(cam): raise SystemExit('no card')
    if what == 'card': raise SystemExit
    if not writable(cam): raise SystemExit('the card cannot be written')
    n = int(sys.argv[2]); done = photos(cam, each * n + 2, str(each)) if what == 'auto' else photos(cam, n); say(done, 'new photos on the card')
