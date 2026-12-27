"""Talk to the running camera session: cam.py run 'cmd' | pull REMOTE LOCAL | push LOCAL REMOTE | quit"""
import json
import pathlib
import socket
import sys

op, *args = sys.argv[1:]
names = {'run': ['command'], 'pull': ['remote', 'local'], 'push': ['local', 'remote'], 'quit': []}[op]
with socket.socket(socket.AF_UNIX) as s:
    s.connect(str(pathlib.Path(__file__).resolve().parent.parent / 'build/camera.sock'))
    with s.makefile('rw') as stream:
        stream.write(json.dumps({'op': op, **dict(zip(names, args, strict=True))}) + '\n')
        stream.flush()
        answer = json.loads(stream.readline())
sys.stdout.write(answer['output'])
sys.exit(answer['status'] if answer['status'] is not None else 1)
