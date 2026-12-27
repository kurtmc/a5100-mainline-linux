"""Which registers Sony's camera program writes for each image sensor pin, simulated. Nothing is sent to the camera."""
import sys; sys.path.insert(0, 'tools')
import avrun
OPS = {'high': 0x60e762, 'low': 0x60e792, 'direction': 0x60e802, 'mode': 0x60e7c2}
for pin in (12, 13, 14, 15, 3, 4, 16, 18, 17, 19, 20, 22, 21):
    line = []
    for name, f in OPS.items():
        m = avrun.machine(); r, io = m.call(f, pin, 1)
        line.append(name + ' ' + (' '.join('%s%x=%x' % (k, a, v) for k, a, s, v, w in io if k == 'w') or '-') + (' FAULT ' + m.fault if m.fault else ''))
    print('pin %2d | %s' % (pin, ' | '.join(line)))
