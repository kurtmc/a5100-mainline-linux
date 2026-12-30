"""Run commands on the camera's mainline kernel over USB serial.

camsh.py [-p PORT] run COMMAND [SECONDS] | push LOCAL REMOTE | pull REMOTE LOCAL | send LOCAL REMOTE | test [KB]
send is the fast way for large files. It needs a kernel with a second serial port (tools/build_android_kernel.sh camera).
"""
import array
import base64
import fcntl
import glob
import hashlib
import itertools
import os
import select
import struct
import sys
import termios
import time
import tty

TAKE = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build', 'take')


def ports():
    """The camera's serial ports in the order of their USB interfaces. The first one is the console."""
    if os.path.exists(os.path.join(os.path.dirname(TAKE), 'NO_CAMERA')):
        sys.exit('this copy of the project must not talk to the camera')
    device = lambda p: '/sys/class/tty/%s/device/' % os.path.basename(p)
    ours = [p for p in glob.glob('/dev/ttyACM*') if 'PRODUCT=525/a4a7' in open(device(p) + 'uevent').read()]
    return sorted(ours, key=lambda p: int(open(device(p) + 'bInterfaceNumber').read(), 16))


def records(path, block=1 << 20):
    """What mainline/initramfs/take.c reads: pieces of the file, with zeros only counted. Ends with the length and checksum it will print."""
    zeros = total = 0; s1, s2 = 1, 0; nothing = bytes(block)
    with open(path, 'rb') as f:
        while d := f.read(block):
            total += len(d); k = len(d) // 4
            if d == nothing[:len(d)]:
                zeros += len(d); s2 = (s2 + k * s1) & 0xffffffff
                if zeros < 1 << 30: continue
                d = b''
            else:
                w = array.array('I', d[:4 * k])
                for x in itertools.accumulate(w, initial=s1): last = x; s2 += x
                s2 = (s2 - s1) & 0xffffffff; s1 = last & 0xffffffff
            if zeros: yield struct.pack('<I', zeros | 1 << 31); zeros = 0
            if d: yield struct.pack('<I', len(d)) + d
    if zeros: yield struct.pack('<I', zeros | 1 << 31)
    yield struct.pack('<I', 0); yield '%d %08x%08x' % (total, s1, s2)


def alone(method):
    """Only one program at a time may talk on the line. Held for one command."""
    def call(self, *a, **k):
        if not self.holds:
            try: fcntl.flock(self.fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError: fcntl.flock(self.fd, fcntl.LOCK_EX)
            termios.tcflush(self.fd, termios.TCIFLUSH); self.buffer = b''
        self.holds += 1
        try: return method(self, *a, **k)
        finally:
            self.holds -= 1
            if not self.holds: fcntl.flock(self.fd, fcntl.LOCK_UN)
    return call


class Camera:
    holds = 0

    def __init__(self, port=None):
        if port is None:
            port = (ports() or sys.exit('the camera is not running the mainline kernel'))[0]
        self.fd, self.buffer, self.count = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK), b'', 0
        tty.setraw(self.fd, termios.TCSANOW)
        for _ in range(10):
            if self.fresh():
                return
        sys.exit('no answer from the camera')

    @alone
    def fresh(self):
        """Drops old output, then waits for our own answer. Alone, because it would drop another program's answer, too."""
        termios.tcflush(self.fd, termios.TCIFLUSH)
        return self.run('echo 4000 > /tmp/left', 2)[0] == 0

    def send(self, data, seconds):
        end = time.time() + seconds
        while data:
            if time.time() > end:
                raise TimeoutError('the camera stopped accepting data')
            if select.select([], [self.fd], [], 1)[1]:
                try:
                    data = data[os.write(self.fd, data[:2048]):]
                except BlockingIOError:  # the port has just appeared and is not ready yet
                    time.sleep(0.1)

    @alone
    def run(self, command, seconds=30):
        """Returns (exit status or None on timeout, output bytes)."""
        self.count += 1
        mark = '%d-%d' % (os.getpid(), self.count)
        self.send(b'echo "<<""%s"; { %s\n} 2>&1 </dev/null; echo ">>""%s $?"\n' % (mark.encode(), command if isinstance(command, bytes) else command.encode(), mark.encode()), seconds)
        begin, finish, end = b'<<%s\n' % mark.encode(), b'>>%s ' % mark.encode(), time.time() + seconds
        while time.time() < end:
            if select.select([self.fd], [], [], .2)[0]:
                try:
                    self.buffer += os.read(self.fd, 65536)
                except BlockingIOError:  # an older version of this program has dropped it
                    pass
            head, found, tail = self.buffer.partition(finish)
            if found and b'\n' in tail:
                status, _, self.buffer = tail.partition(b'\n')
                return int(status), head.partition(begin)[2]
        return None, self.buffer

    @alone
    def push(self, data, remote):
        self.run('rm -f ' + remote)
        for i in range(0, len(data), 49152):
            text = base64.encodebytes(data[i:i + 49152])
            self.run(b"base64 -d >> %s <<'E'\n%sE\n" % (remote.encode(), text))
        return hashlib.md5(data).hexdigest() == self.run('md5sum ' + remote)[1][:32].decode()

    def fast(self, local, remote, say=lambda text: None):
        """Send a large file through the second serial port. True if the camera's checksum is right."""
        if self.run('[ -x /tmp/take ]')[0]:
            self.push(open(TAKE, 'rb').read(), '/tmp/take'); self.run('chmod 755 /tmp/take')
        two = ports()[1]; fd = os.open(two, os.O_RDWR | os.O_NOCTTY); tty.setraw(fd, termios.TCSANOW)
        self.run('stty raw -echo < /dev/ttyGS1; (/tmp/take "%s" < /dev/ttyGS1 > /tmp/took 2>&1; echo "ended $?" >> /tmp/took) > /dev/null 2>&1 & sleep .3' % remote)
        sent, start, told = 0, time.time(), time.time()
        for r in records(local):
            if isinstance(r, str): expected = r; break
            view = memoryview(r)
            while view:
                if not select.select([], [fd], [], 60)[1]: raise TimeoutError('the camera takes nothing any more: ' + self.run('cat /tmp/took')[1].decode())
                n = os.write(fd, view[:65536]); view = view[n:]; sent += n
            if time.time() - told > 15: told = time.time(); say('%d MB sent, %.1f MB/s' % (sent >> 20, sent / 1e6 / (told - start)))
        took = ''
        while 'ended' not in took: time.sleep(.5); took = self.run('cat /tmp/took')[1].decode()
        os.close(fd); say('%d MB in %.0f s, %s' % (sent >> 20, time.time() - start, took.strip().replace('\n', ', ')))
        return took.split('\n')[0] == expected

    def fetch(self, remote, seconds=20):
        """Get a large file through the second serial port. The console is a poor way for that: its text gets damaged or stops when the camera is busy."""
        size, right = int(self.run('wc -c < ' + remote)[1]), self.run('md5sum ' + remote)[1][:32].decode()
        fd = os.open(ports()[1], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK); tty.setraw(fd, termios.TCSANOW); termios.tcflush(fd, termios.TCIFLUSH)
        self.run('stty raw -echo < /dev/ttyGS1; (cat "%s" > /dev/ttyGS1 2>/dev/null &) ' % remote)
        data, end = bytearray(), time.time() + seconds
        while len(data) < size and time.time() < end:
            if select.select([fd], [], [], .3)[0]: data += os.read(fd, 1 << 16)
        os.close(fd)
        if len(data) != size or hashlib.md5(data).hexdigest() != right:
            raise ValueError('%d of %d bytes arrived%s' % (len(data), size, '' if len(data) != size else ', damaged'))
        return bytes(data)

    @alone
    def pull(self, remote):
        text = self.run('md5sum %s; base64 %s' % (remote, remote), 120)[1]
        head, _, body = text.partition(b'\n')
        data = base64.b64decode(body)
        if hashlib.md5(data).hexdigest() != head[:32].decode():
            raise ValueError('the copy differs from the file on the camera')
        return data


def main(args):
    port = None
    if args[:1] == ['-p']:
        port, args = args[1], args[2:]
    cam = Camera(port)
    if args[0] == 'run':
        status, output = cam.run(args[1], float((args[2:] or [30])[0]))
        sys.stdout.buffer.write(output)
        return 1 if status is None else status
    if args[0] == 'push':
        return 0 if cam.push(open(args[1], 'rb').read(), args[2]) else 'the copy on the camera differs'
    if args[0] == 'send':
        return 0 if cam.fast(args[1], args[2], lambda text: print(text, flush=True)) else 'the copy on the camera differs'
    if args[0] == 'pull':
        open(args[2], 'wb').write(cam.pull(args[1]))
        return 0
    if args[0] == 'test':
        data = os.urandom(int(args[1]) * 1024 if args[1:] else 262144)
        t0 = time.time(); sent = cam.push(data, '/tmp/test'); t1 = time.time(); back = cam.pull('/tmp/test') == data; t2 = time.time()
        cam.run('rm /tmp/test')
        print('to camera: %s in %.1f s, from camera: %s in %.1f s, %d bytes' % ('ok' if sent else 'DIFFERS', t1 - t0, 'ok' if back else 'DIFFERS', t2 - t1, len(data)))
        return 0 if sent and back else 1
    sys.exit(__doc__)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
