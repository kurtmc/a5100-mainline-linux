"""Replay with the missing step: Sony's real frame, then start the menu picture reader (bit 0 of f3441380, Sony's 3a6700), for each layer switch value.
Writes build/hunt/lf-start-*.txt"""
import sys
sys.path.insert(0, 'tools')
import real_script as rs
START = [(0xf3441380, 3)]
for v in (0x1, 0x3, 0x2, 0x101, 0x103, 0x1001, 0x1003, 0x1103):
    for w, tag in ((rs.wake, '-wake'), ([], '')): rs.script('start-%04x%s' % (v, tag), [(0xf3445538, v)] + START, w)
    rs.script('both-%04x' % v, [(0xf3445538, v), (0xf3446538, 0x1000 | v)] + START)
