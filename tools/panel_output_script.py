"""Mainline is running after a normal start and the panel is awake: load Sony's LCD output settings and show colour bars.
Only the display controller (f3440000-f3446fff) is written; clocks stay as Sony left them. panel_output_script.py [SECONDS] > FILE"""
import sys
sys.path.insert(0, 'tools')
import av_screen
PICTURE = 0x92ec0000; seconds = int(sys.argv[1]) if len(sys.argv) > 1 else 40
rows = [r for r in av_screen.table(PICTURE, False) if 0xf3440000 <= r[1] < 0xf3447000]
emit = lambda name: ['w %x %x %x' % r[1:] for r in rows if r[0] == name]
out = ['say bars into memory', 'bars %x 640 480' % PICTURE, 'w f2a00028 0 1000', 'r f2a11004', 'frame']
for name in ('clocks+init', 'mode0', 'mode2', 'layer'): out += ['say settings ' + name] + emit(name) + ['frame']
out += ['block picture', 'frame'] + emit('repeat') + ['end', 'say picture'] + emit('image0') + emit('image1')
out += ['run picture 10', 'r f3445538', 'r f3440414', 'r f34413a0', 'say look now', 'go picture %d' % seconds, 'say done']
print('\n'.join(out))
