"""Run one routine of Sony's sensor driver on this computer with the camera's own memory and print its register accesses.
sensor_call.py ADDRESS [ARG..] (hex; @ = empty 256-byte buffer). The first argument is always the live driver object."""
import sys
sys.path.insert(0, 'tools')
import sensor_power as s
m = s.machine(); args = [m.alloc(256) if a == '@' else int(a, 16) for a in sys.argv[2:]]
r, io = m.call(int(sys.argv[1], 16), s.objects()[0], *args, limit=6000000)
s.show(io); print('returned %x' % (r & 0xffffffff), 'FAULT ' + m.fault if m.fault else '', 'os calls', dict(m.calls))
