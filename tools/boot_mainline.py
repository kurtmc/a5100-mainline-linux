"""Start the mainline kernel on the camera from RAM and wait until its command prompt answers on USB (see camsh.py).

Needs a running tools/camera_session.py. Writes nothing to flash.
"""
import glob
import hashlib
import os
import pathlib
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
FILES = ['payload.bin', 'a5100_check.ko', 'a5100_boot.ko']
STAGING_PAGE = 0x84000000 // 4096  # as in mainline/loader/loader.c


def log(*text):
    print(time.strftime('%H:%M:%S'), *text, flush=True)


def cam(*args):
    r = subprocess.run([sys.executable, '-I', ROOT / 'tools/cam.py', *args], capture_output=True, text=True, timeout=40)
    return r.returncode, r.stdout + r.stderr


def usb():
    found = {}
    for path in glob.glob('/sys/bus/usb/devices/*/idVendor'):
        d = os.path.dirname(path)
        try:
            found[open(path).read().strip() + ':' + open(d + '/idProduct').read().strip()] = d
        except OSError:
            pass
    return found


def prepare():
    status, text = cam('run', 'ls /setting/updater')
    names = text.split()
    if status or 'comp' not in names or any(n.startswith('mode') for n in names):
        sys.exit('STOPPED: the next start might not be a normal one: %r' % text)
    log('next start is a normal one:', names)
    for name in FILES:
        local, remote = ROOT / 'build/loader' / name, '/tmp_updater/' + name
        cam('push', str(local), remote)
        if hashlib.md5(local.read_bytes()).hexdigest() not in cam('run', 'md5sum ' + remote)[1]:
            sys.exit('STOPPED: the copy of %s on the camera differs' % name)
    cam('run', 'cd /tmp_updater; dd if=payload.bin of=/dev/mem bs=4096 seek=%d; rm payload.bin' % STAGING_PAGE)
    cam('run', 'insmod /tmp_updater/a5100_check.ko')
    text = cam('run', 'dmesg | grep a5100-boot')[1]
    if not text.strip().endswith('dry run passed, nothing started'):
        sys.exit('STOPPED: the dry run did not pass: ' + text)
    log('the kernel is in the camera\'s spare RAM and the dry run passed')
    status, text = cam('run', 'sync; umount /setting; grep nflasha /proc/mounts; echo left')
    if text.strip() != 'left':
        sys.exit('STOPPED: a flash partition is still mounted: %r' % text)
    log('no flash partition is mounted')


def main():
    prepare()
    cam('run', '(sleep 2; insmod /tmp_updater/a5100_boot.ko) >/dev/null 2>&1 &')
    log('STARTING THE NEW KERNEL')
    begin, last = time.time(), None
    while time.time() - begin < 110:
        ids = sorted(i for i in usb() if i.startswith('054c:') or i == '0525:a4a7')
        if ids != last:
            log('+%.1fs USB: %s' % (time.time() - begin, ids or 'nothing'))
            last = ids
        if '0525:a4a7' in ids:
            r = subprocess.run([sys.executable, '-I', ROOT / 'tools/camsh.py', 'run', 'uname -a; nproc'], capture_output=True, text=True)
            if r.returncode == 0:
                return log('PROMPT READY:', r.stdout.strip())
            log('no prompt yet:', (r.stdout + r.stderr).strip()[-200:])
        elif '054c:03e2' in ids and time.time() - begin > 12:
            return log('still in update mode, loader said:', cam('run', 'dmesg | grep a5100')[1])
        elif time.time() - begin > 8 and ids and '054c:03e2' not in ids:
            return log('CAMERA WENT BACK TO NORMAL MODE without a prompt')
        time.sleep(.3)
    log('NO PROMPT after 110 s')


main()
