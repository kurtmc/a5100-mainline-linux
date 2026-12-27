"""Run commands on the camera's mainline kernel over USB serial.

camsh.py [-p PORT] run COMMAND | push LOCAL REMOTE | pull REMOTE LOCAL | test [KB]
"""
import base64
import glob
import hashlib
import os
import select
import sys
import termios
import time
import tty


class Camera:
    def __init__(self, port=None):
        if port is None:
            ports = [p for p in glob.glob('/dev/ttyACM*') if 'PRODUCT=525/a4a7' in open('/sys/class/tty/%s/device/uevent' % os.path.basename(p)).read()]
            if not ports:
                sys.exit('the camera is not running the mainline kernel')
            port = ports[0]
        self.fd, self.buffer, self.count = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK), b'', 0
        tty.setraw(self.fd, termios.TCSANOW)
        for _ in range(10):  # drop old output, then wait for our own answer
            termios.tcflush(self.fd, termios.TCIFLUSH)
            if self.run('echo 4000 > /tmp/left', 2)[0] == 0:
                return
        sys.exit('no answer from the camera')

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

    def run(self, command, seconds=30):
        """Returns (exit status or None on timeout, output bytes)."""
        self.count += 1
        mark = '%d-%d' % (os.getpid(), self.count)
        self.send(b'echo "<<""%s"; { %s\n} 2>&1 </dev/null; echo ">>""%s $?"\n' % (mark.encode(), command if isinstance(command, bytes) else command.encode(), mark.encode()), seconds)
        begin, finish, end = b'<<%s\n' % mark.encode(), b'>>%s ' % mark.encode(), time.time() + seconds
        while time.time() < end:
            if select.select([self.fd], [], [], .2)[0]:
                self.buffer += os.read(self.fd, 65536)
            head, found, tail = self.buffer.partition(finish)
            if found and b'\n' in tail:
                status, _, self.buffer = tail.partition(b'\n')
                return int(status), head.partition(begin)[2]
        return None, self.buffer

    def push(self, data, remote):
        self.run('rm -f ' + remote)
        for i in range(0, len(data), 49152):
            text = base64.encodebytes(data[i:i + 49152])
            self.run(b"base64 -d >> %s <<'E'\n%sE\n" % (remote.encode(), text))
        return hashlib.md5(data).hexdigest() == self.run('md5sum ' + remote)[1][:32].decode()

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
        status, output = cam.run(args[1])
        sys.stdout.buffer.write(output)
        return 1 if status is None else status
    if args[0] == 'push':
        return 0 if cam.push(open(args[1], 'rb').read(), args[2]) else 'the copy on the camera differs'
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
