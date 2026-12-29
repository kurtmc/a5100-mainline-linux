"""Show button events from the camera's mainline kernel by name. buttons.py [-p PORT] SECONDS | selftest (emulator only)"""
import pathlib
import re
import struct
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import camsh  # noqa: E402

HEADER = pathlib.Path(__file__).resolve().parent.parent / 'vendor/mainline/linux-7.4/include/uapi/linux/input-event-codes.h'
NAMES = {int(v, 0): n for n, v in re.findall(r'#define (KEY_\w+)\s+(0x[0-9a-f]+|\d+)\b', HEADER.read_text())}
RECORD = 'for d in /dev/input/event*; do n=${d##*/}; (cat $d > /tmp/$n & echo $! >> /tmp/pids); done'


def start(cam):
    cam.run('rm -f /tmp/event* /tmp/pids; ' + RECORD)


def stop(cam):
    """Returns [(time, key name, pressed)], oldest first."""
    cam.run('kill $(cat /tmp/pids)')
    data = cam.run('cat /tmp/event* | base64')[1]
    import base64
    raw = base64.b64decode(data)
    out = []
    for i in range(0, len(raw) - 15, 16):
        sec, usec, kind, code, value = struct.unpack_from('<IIHHi', raw, i)
        if kind == 1:
            out.append((sec + usec / 1e6, NAMES.get(code, code), value))
    return sorted(out)


def selftest(cam):
    adc, bank = (lambda ch, v: 'mem w 0x%x %d' % (0xf2407100 + 4 * ch, v)), (lambda b, v: 'mem w 0x%x 0x%x' % (0xf2910050 + 0x100 * b, v))
    rest = lambda ch: adc(ch, 1022)
    cases = [('KEY_ENTER', adc(1, 0), rest(1)), ('KEY_UP', adc(1, 177), rest(1)), ('KEY_RIGHT', adc(1, 677), rest(1)), ('KEY_DOWN', adc(1, 506), rest(1)),
             ('KEY_LEFT', adc(1, 354), rest(1)), ('KEY_HELP', adc(0, 10), rest(0)), ('KEY_ZOOMOUT', adc(3, 481), rest(3)), ('KEY_ZOOMOUT', adc(3, 199), rest(3)),
             ('KEY_ZOOMOUT', adc(3, 249), rest(3)), ('KEY_ZOOMIN', adc(3, 410), rest(3)), ('KEY_ZOOMIN', adc(3, 317), rest(3)),
             ('KEY_CAMERA_FOCUS', bank(0, 0xe508), bank(0, 0xed0a)), ('KEY_CAMERA', bank(0, 0xcd0a), bank(0, 0xed0a)), ('KEY_RECORD', bank(10, 0), bank(10, 0x400))]
    bad = 0
    for want, press, release in cases:
        start(cam)
        cam.run('sleep .2; %s; sleep .3; %s; sleep .3' % (press, release))
        got = [(n, v) for _, n, v in stop(cam)]
        ok = got == [(want, 1), (want, 0)]
        bad += not ok
        print('ok  ' if ok else 'FAIL', want, press[6:], '' if ok else got)
    print('%d of %d correct' % (len(cases) - bad, len(cases)))
    return 1 if bad else 0


if __name__ == '__main__':
    args = sys.argv[1:]
    port = args[1] if args[:1] == ['-p'] else None
    args = args[2:] if port else args
    cam = camsh.Camera(port)
    if args[0] == 'selftest':
        sys.exit(selftest(cam))
    start(cam)
    time.sleep(float(args[0]))
    events = stop(cam)
    for t, name, value in events:
        print('%8.2f s  %-18s %s' % (t - events[0][0], name, ['released', 'pressed', 'repeat'][value]))
