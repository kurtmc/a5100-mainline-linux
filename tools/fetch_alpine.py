"""Fetch ARM packages from Alpine and unpack them. fetch_alpine.py OUTDIR PACKAGE... Each package's control part must match the checksum in the saved index."""
import base64
import hashlib
import io
import pathlib
import sys
import tarfile
import urllib.request
import zlib

BASE = 'https://dl-cdn.alpinelinux.org/alpine/latest-stable/main/armv7/'
ROOT = pathlib.Path(__file__).resolve().parent.parent
index = {}
for rec in tarfile.open(ROOT / 'vendor/alpine/dl/APKINDEX.tar.gz').extractfile('APKINDEX').read().decode().split('\n\n'):
    f = dict(line.split(':', 1) for line in rec.splitlines() if ':' in line)
    if 'P' in f:
        index[f['P']] = f


def streams(blob):
    """An apk is three gzip streams: signature, control, data."""
    out = []
    while blob:
        d = zlib.decompressobj(31)
        raw = d.decompress(blob)
        out.append((blob[:len(blob) - len(d.unused_data)], raw))
        blob = d.unused_data
    return out


out = pathlib.Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
for name in sys.argv[2:]:
    f = index[name]
    blob = urllib.request.urlopen(BASE + '%s-%s.apk' % (name, f['V']), timeout=60).read()
    sig, control, data = streams(blob)
    assert len(blob) == int(f['S']), name + ': wrong size'
    assert 'Q1' + base64.b64encode(hashlib.sha1(control[0]).digest()).decode() == f['C'], name + ': control part does not match the index'
    info = dict(line.split(' = ', 1) for line in tarfile.open(fileobj=io.BytesIO(control[1])).extractfile('.PKGINFO').read().decode().splitlines() if ' = ' in line)
    assert hashlib.sha256(data[0]).hexdigest() == info['datahash'], name + ': files do not match the control part'
    tarfile.open(fileobj=io.BytesIO(data[1])).extractall(out, filter='data')
    print('ok', name, f['V'])
