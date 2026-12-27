"""Is the chip at the other end of a pin powered? Makes a play script that turns pins into inputs, reads them with a weak pull-up and a weak pull-down, and puts every setting back. pull_script.py LABEL:BANK:MASK[:WIFI] ... (hex)
Pull-up reads 1: powered or not connected. Pull-up reads 0: something drags the line down, such as an unpowered chip. Pull bits, from Sony's 5f3094: PUD1 clear = pull on, PUD2 set = up."""
import sys
G, P = 0xf2910000, 0xf2912000
out = []
def bits(reg, mask, on): out.append('w %x 0 %x' % (reg + (4 if on else 8), mask))
for a in sys.argv[1:]:
    label, bank, mask, *rest = a.split(':'); b, m = int(bank), int(mask, 16); g, p = G + b * 0x100, P + b * 0x100
    out.append('say %s, bank %d mask %x' % (label, b, m))
    if rest: bits(G + 0x640, 4, rest[0] == 'on'); bits(G + 0x600, 4, True); out.append('ms 50')
    was = [(g + o) for o in (0x00, 0x20, 0x30)] + [(p + o) for o in (0x10, 0x40, 0x50)]
    out += ['SAVE %x %x' % (r, m) for r in was]
    bits(g + 0x00, m, False); bits(p + 0x10, m, True); bits(g + 0x20, m, True); bits(g + 0x30, m, True)
    for name, up in (('up', True), ('down', False), ('up', True)):
        bits(p + 0x50, m, up); bits(p + 0x40, m, False); out += ['ms 20', 'say  pull %s' % name, 'r %x' % (g + 0x10)]
    out += ['BACK %x %x' % (r, m) for r in (p + 0x40, p + 0x50, g + 0x30, g + 0x20, p + 0x10, g + 0x00)]
    if rest and rest[0] == 'on': bits(G + 0x640, 4, False)
# values to put back: what the camera showed when the pins were read (21:1x), fetched again by the caller and passed on stdin as "addr value"
known = dict((int(x, 16), int(y, 16)) for x, y in (l.split() for l in sys.stdin if l.strip()))
for l in out:
    w = l.split()
    if w[0] == 'SAVE': known[int(w[1], 16)]; continue
    if w[0] == 'BACK': r, m = int(w[1], 16), int(w[2], 16); l = 'w %x %x %x' % (r, ~m & 0xffffffff, known[r] & m)
    print(l)
