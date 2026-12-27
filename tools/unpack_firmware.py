"""Cut the firmware out of Sony's installer and unpack it with fwtool. Usage: installer.exe outdir"""
import mmap
import pathlib
import runpy
import struct
import sys

installer, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
fwtool = pathlib.Path(__file__).resolve().parent.parent / 'vendor/fwtool.py'
MAGIC = b'\x89UFU\r\n\x1a\n'
with installer.open('rb') as f:
    data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
start = data.find(MAGIC)
if start < 0:
    sys.exit('no firmware signature in this installer')
end = start + len(MAGIC)
while True:
    size, kind = struct.unpack_from('>I4s', data, end)
    print('chunk %s %d bytes' % (kind.decode('ascii', 'replace'), size))
    end += 8 + size
    if kind == b'DEND' or end >= len(data):
        break
out.mkdir(parents=True, exist_ok=True)
dat = out.parent / 'FirmwareData.dat'
dat.write_bytes(data[start:end])
print('firmware is %d bytes at %#x' % (end - start, start))
sys.path.insert(0, str(fwtool))
sys.argv = ['fwtool.py', 'unpack', '-f', str(dat), '-o', str(out)]
runpy.run_path(str(fwtool / 'fwtool.py'), run_name='__main__')
