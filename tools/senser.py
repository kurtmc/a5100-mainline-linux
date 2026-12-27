#!/usr/bin/env python3
"""Drive the camera's Sony service ("senser") mode over USB, for the mainline takeover.
Path: MTP -> mass storage (transient reconnect) -> senser (auth). Then a shell + memory read/write.
Nothing here writes flash except what entering senser mode does (the approved smode flag).

  senser.py probe                  enter senser, run read-only shell commands, print, leave in senser
  senser.py sh 'CMD' [SETTLE]      run one shell command, print its output
  senser.py readmem ADDR LEN OUT   read physical memory to a local file
  senser.py back                   ask the camera to reconnect (leave senser)

Run from the repo root with the project venv.
"""
import os, re, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'vendor', 'Sony-PMCA-RE'))
from pmca.commands.usb import importDriver, listDevices
from pmca.usb.sony import (SonyMtpExtCmdDevice, SonyMscExtCmdDevice, SonySenserDevice,
                           SonySenserAuthDevice, SonySenserCamera)


problem = None  # why the last scan failed: a device that is just appearing cannot be opened yet


def scan(driver):
    global problem
    try:
        found = list(listDevices(driver, True))
        problem = None
        return found
    except Exception as e:
        problem = '%s: %s' % (type(e).__name__, e)
        return []


def wait_for(driver, cls, timeout=15):
    end = time.time() + timeout
    while time.time() < end:
        for d in scan(driver):
            if isinstance(d, cls):
                return d
        time.sleep(0.5)
    return None


def to_senser(driver):
    """Return a SonySenserCamera, switching modes as needed."""
    dev = None
    for d in scan(driver):
        dev = d
    if dev is None:
        raise SystemExit('no camera found')
    if isinstance(dev, SonySenserDevice):
        pass
    elif isinstance(dev, SonyMtpExtCmdDevice):
        print('MTP -> mass storage', flush=True)
        try:
            dev.switchToMsc()
        except Exception as e:
            print('  (reconnecting: %s)' % type(e).__name__, flush=True)  # the device drops as it switches; expected
        dev = wait_for(driver, SonyMscExtCmdDevice, 25)
        if not dev:
            raise SystemExit('camera did not reach mass storage mode')
    if isinstance(dev, SonyMscExtCmdDevice):
        print('mass storage -> service mode', flush=True)
        auth = SonySenserAuthDevice(dev.driver)
        auth.start()
        auth.authenticate()
        dev = wait_for(driver, SonySenserDevice, 45)
        if not dev:
            raise SystemExit('camera did not reach service mode, last scan: %s' % (problem or 'no service device'))
    print('authenticating service mode', flush=True)
    auth = SonySenserAuthDevice(dev.driver)
    auth.start()
    auth.authenticate()
    return SonySenserCamera(dev), auth


def run_cmd(cam, cmd, settle=2.0):
    cam.setTerminalEnable(True)
    out = b''
    # drain anything already queued
    for _ in range(5):
        cam.dev.readTerminal()
    cam.dev.writeTerminal(cmd.encode() + b'\n')
    end = time.time() + settle
    idle = 0
    while time.time() < end:
        d = cam.dev.readTerminal()
        if d:
            out += d
            idle = 0
        else:
            idle += 1
            if idle > 8 and out:
                break
            time.sleep(0.05)
    return out


def main():
    action = sys.argv[1] if len(sys.argv) > 1 else 'probe'
    with importDriver('libusb') as driver:
        if action == 'back':
            for d in scan(driver):
                if hasattr(d, 'switchToMsc'):
                    d.switchToMsc()
                    print('asked camera to reconnect')
                    return
            print('nothing to switch')
            return
        cam, auth = to_senser(driver)
        try:
            if action == 'probe':
                for c in ('id', 'uname -a', 'cat /proc/cmdline', 'cat /proc/iomem', 'cat /proc/mounts', 'ls -la /tmp'):
                    print('\n$ ' + c, flush=True)
                    sys.stdout.buffer.write(run_cmd(cam, c, 3.0))
                    sys.stdout.flush()
            elif action == 'sh':
                settle = float(sys.argv[3]) if len(sys.argv) > 3 else 3.0
                sys.stdout.buffer.write(run_cmd(cam, sys.argv[2], settle))
                sys.stdout.flush()
            elif action == 'readmem':
                addr, length, out = int(sys.argv[2], 0), int(sys.argv[3], 0), sys.argv[4]
                with open(out, 'wb') as f:
                    cam.readMemory(addr, length, f)
                print('wrote %d bytes from %#x to %s' % (length, addr, out))
            elif action == 'readregs':
                # Read small register windows (addr:len pairs) and print as hex words. Only for clocked blocks.
                import io
                for spec in sys.argv[2:]:
                    addr, length = (int(x, 0) for x in spec.split(':'))
                    buf = io.BytesIO(); cam.readMemory(addr, length, buf); b = buf.getvalue()
                    words = ' '.join('%08x' % int.from_bytes(b[i:i+4], 'little') for i in range(0, len(b) - 3, 4))
                    print('%08x: %s' % (addr, words))
            elif action == 'writemem':
                addr, local = int(sys.argv[2], 0), sys.argv[3]
                data = open(local, 'rb').read()
                cam.writeMemory(addr, data)
                print('wrote %d bytes of %s to %#x' % (len(data), local, addr))
            elif action in ('drycheck', 'load'):
                # Stage the kernel image at phys 0x91000000 via /dev/mem (sourced from a tmpfs file, no flash),
                # then insmod the module. 'drycheck' loads ncheck.ko (validates, returns, never jumps);
                # 'load' loads nload.ko (jumps to mainline).
                payload, module = sys.argv[2], sys.argv[3]
                wv = '/android/mnt/wv_cache'
                print('pushing payload (%d bytes) and module to tmpfs ...' % os.path.getsize(payload), flush=True)
                cam.writeFile(wv + '/payload.bin', open(payload, 'rb').read())
                cam.writeFile(wv + '/mod.ko', open(module, 'rb').read())
                print('staging to 0x91000000 via /dev/mem ...', flush=True)
                sys.stdout.buffer.write(run_cmd(cam, 'dd if=%s/payload.bin of=/dev/mem bs=1048576 seek=2320 2>&1; echo DDRC=$?' % wv, 8.0))
                for _ in range(20):
                    state = run_cmd(cam, 'cat /sys/devices/system/cpu/online; grep -E "^(Dirty|Writeback):" /proc/meminfo', 3.0).decode(errors='replace')
                    ready = re.search(r'^0-3\s*$', state, re.M) and len(re.findall(r'^(?:Dirty|Writeback):\s+0 kB', state, re.M)) == 2
                    if ready:
                        break
                    time.sleep(1)
                print(state, flush=True)
                if not ready:
                    raise SystemExit('not started: needs cores 0-3 online and no pending flash writes')
                print('\ninsmod %s ...' % os.path.basename(module), flush=True)
                try:
                    sys.stdout.buffer.write(run_cmd(cam, 'insmod %s/mod.ko 2>&1; echo INSRC=$?' % wv, 8.0))
                    sys.stdout.buffer.write(run_cmd(cam, 'dmesg 2>&1 | grep nload', 4.0))
                except Exception as e:
                    print('camera left service mode (%s)' % type(e).__name__)
                sys.stdout.flush()
            else:
                print('unknown action', action)
        finally:
            try:
                auth.stop()
            except Exception:
                pass


if __name__ == '__main__':
    main()
