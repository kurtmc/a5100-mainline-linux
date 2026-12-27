"""Open one root shell on the camera, back up its flash, then serve commands from tools/cam.py.

Everything here reads the camera except what cam.py is explicitly told to run or push.
"""
import hashlib
import io
import json
import os
import pathlib
import socket
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'vendor/Sony-PMCA-RE'))
from pmca.commands import usb as pmca  # noqa: E402

MODEL = 'ILCE-5100'
SOCKET = ROOT / 'build/camera.sock'
BACKUP = ROOT / 'backup' / time.strftime('%Y-%m-%d-%H%M%S')
FACTS = ['/proc/version', '/proc/cmdline', '/proc/cpuinfo', '/proc/meminfo', '/proc/iomem', '/proc/interrupts',
         '/proc/modules', '/proc/mounts', '/proc/partitions', '/proc/devices', '/proc/bus/input/devices', '/proc/kallsyms']


def log(*text):
    print(time.strftime('%H:%M:%S'), *text, flush=True)


def run(backend, command):
    """Run one shell command on the camera. Returns (exit status or None, output)."""
    ours, theirs = socket.socketpair()
    received = []

    def talk():
        ours.sendall(b'echo __BEG""IN__; { %s\n} 2>&1; echo "__E""ND__$?"; exit\n' % command.encode())
        while data := ours.recv(65536):
            received.append(data)

    thread = threading.Thread(target=talk, daemon=True)
    thread.start()
    backend.interactiveShell(theirs)
    thread.join(5)
    ours.close()
    text = b''.join(received).decode('utf-8', 'replace').replace('\r', '')
    body = text.partition('__BEGIN__\n')[2]
    output, _, tail = body.rpartition('__END__')
    status = tail.split('\n')[0]
    return (int(status) if status.isdigit() else None), output if status else text


class Hashing(io.RawIOBase):
    def __init__(self, path):
        self.file, self.md5, self.size, self.step = path.open('wb'), hashlib.md5(), 0, 0

    def write(self, data):
        self.file.write(data)
        self.md5.update(data)
        self.size += len(data)
        if self.size >> 25 != self.step:
            self.step = self.size >> 25
            log('  copied %d MB' % (self.size >> 20))
        return len(data)

    def finish(self):
        self.file.close()
        return self.md5.hexdigest()


def pull(backend, remote, local):
    out = Hashing(pathlib.Path(local))
    sizes = []
    backend.readFile(remote, out, sizes.append)
    digest = out.finish()
    if sizes and sizes[0] != out.size:
        raise Exception('%s: expected %d bytes, got %d' % (remote, sizes[0], out.size))
    return out.size, digest


def back_up(backend):
    BACKUP.mkdir(parents=True)
    log('backup folder', BACKUP)
    for path in FACTS:
        status, text = run(backend, 'cat ' + path)
        (BACKUP / (path.strip('/').replace('/', '_') + '.txt')).write_text(text)
        log('read', path, '%d bytes' % len(text), '' if status == 0 else 'status %s' % status)
    for i, data in enumerate(backend.readBootloader(), 1):
        (BACKUP / ('boot%d.bin' % i)).write_bytes(data)
        log('bootloader part %d, %d bytes' % (i, len(data)))
    size, digest = pull(backend, '/dev/nflasha', BACKUP / 'nflasha.img')
    log('flash image %d bytes, md5 %s' % (size, digest))
    status, text = run(backend, 'md5sum /dev/nflasha')
    log('camera md5:', text.strip()[:120])
    log('BACKUP VERIFIED' if digest in text else 'BACKUP NOT VERIFIED')


def serve(backend):
    SOCKET.unlink(missing_ok=True)
    with socket.socket(socket.AF_UNIX) as server:
        server.bind(str(SOCKET))
        os.chmod(SOCKET, 0o600)
        server.listen()
        log('SESSION READY')
        while True:
            conn, _ = server.accept()
            with conn, conn.makefile('rw') as stream:
                request = json.loads(stream.readline())
                op = request['op']
                try:
                    if op == 'run':
                        status, output = run(backend, request['command'])
                        answer = {'status': status, 'output': output}
                    elif op == 'pull':
                        answer = {'status': 0, 'output': '%d bytes, md5 %s\n' % pull(backend, request['remote'], request['local'])}
                    elif op == 'push':
                        with open(request['local'], 'rb') as f:
                            backend.writeFile(request['remote'], f)
                        answer = {'status': 0, 'output': ''}
                    elif op == 'quit':
                        answer = {'status': 0, 'output': 'closing\n'}
                    else:
                        answer = {'status': 2, 'output': 'unknown request\n'}
                except Exception as e:
                    answer = {'status': 1, 'output': 'error: %r\n' % e}
                stream.write(json.dumps(answer) + '\n')
            if op == 'quit':
                return


started = False


def on_shell(device):
    global started
    started = True
    log('ROOT SHELL OPEN')
    backend = pmca.UsbPlatformBackend(device)
    backend.start()
    if '--no-backup' not in sys.argv:  # a verified copy already exists
        try:
            back_up(backend)
        except Exception as e:
            log('BACKUP FAILED %r' % e)
    serve(backend)
    backend.stop()
    SOCKET.unlink(missing_ok=True)


def updater_connected():
    try:
        with pmca.importDriver() as driver:
            return any(isinstance(d, pmca.SonyUpdaterDevice) for d in pmca.listDevices(driver, True))
    except Exception as e:  # the camera is still restarting, or access is not granted yet
        log('not ready: %r' % e)
        return False


os.umask(0o077)
log('asking the camera to enter update mode')
pmca.updaterShellCommand(model=MODEL, complete=on_shell)
deadline = time.time() + 180
while not started and time.time() < deadline:
    time.sleep(3)
    if updater_connected():
        log('camera is in update mode, connecting')
        pmca.updaterShellCommand(model=MODEL, complete=on_shell)
log('SESSION ENDED' if started else 'GAVE UP: camera never reached update mode')
