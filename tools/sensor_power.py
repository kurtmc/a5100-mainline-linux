"""Run Sony's IMX210 power-on and power-off on this computer with the camera's own memory (build/ram). Prints each register access and wait in order.
sensor_power.py [on|off]"""
import struct, sys
sys.path.insert(0, 'tools')
import avrun, real_frame
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
VTABLE = 0xa61ab8
def objects():
    """Addresses of live sensor driver objects in Sony's memory."""
    want, at, out = struct.pack('<I', avrun.LINK + VTABLE), 0, []
    while (at := real_frame.RAM.find(want, at)) >= 0:
        if at % 4 == 0: out.append(0x40000000 + at)
        at += 4
    return out
def machine():
    m = real_frame.Real()
    def wait(m):
        m.io.append(('wait', 0, 0, m.uc.reg_read(UC_ARM_REG_R2), m.where())); return 0
    m.stub(0x191488, wait)
    return m
def show(io):
    for k, a, s, v, pc in io:
        print('%6x  %s' % (pc, 'wait %d' % v if k == 'wait' else '%s%d %x %s %x' % (k, s * 8, a, '=' if k == 'w' else '->', v & 0xffffffff)))
if __name__ == '__main__':
    obj = objects(); print('sensor objects:', ' '.join('%x' % o for o in obj))
    m = machine(); r, io = m.call({'on': 0x18f994, 'off': 0x19038c}[sys.argv[1] if len(sys.argv) > 1 else 'on'], obj[0] if obj else 0, limit=6000000)
    show(io); print('returned %x' % r, 'FAULT ' + m.fault if m.fault else '', 'os calls', dict(m.calls))
