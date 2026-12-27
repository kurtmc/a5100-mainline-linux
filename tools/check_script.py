"""Refuse a play script that touches a hardware block before its clock is on. check_script.py FILE..."""
import binascii, struct, sys
def full(*pairs):
    m = bytearray(126)
    for at, value in pairs: m[at] = value
    return struct.unpack('<32I', bytes(m) + struct.pack('<H', binascii.crc_hqx(bytes(m), 0xffff)))
# quiet message (camera program); question, states 4 and 7, settings of a normal start (loader, see loader_msg.py). States 1 and 3 switch the camera off: never add them.
MESSAGES = {full((0, 0x21), (19, 1), (21, 0x1f)), full((0, 0x11), (1, 6)), full((0, 0x11), (1, 4)), full((0, 0x11), (1, 7)), full((0, 0x13), (12, 0x89), (124, 0x0a))}
SAFE = [(0x80000000, 0xc0000000), (0xf2910000, 0xf2913000), (0xf2a00000, 0xf2a40000)]  # memory, pins and pads, clock registers: read safely before
CLK3 = (0xf2900000, 0xf2900100)  # clock and reset controller 3 (Sony's platform.h). It also gates the CPU and flash, so: read only, except the one write Sony's boot makes for the first PLL
CLK3_WRITES = {(0xf29000a4, 0x100000)}
SEND = {0xf2405300: 'panel', 0xf2405700: 'front'}
def clocked(addr, on):
    if any(a <= addr < b for a, b in SAFE): return True
    if 0xf2a10000 <= addr < 0xf2a12000: return 'display' in on
    if 0xf3400000 <= addr < 0xf3447000: return 'display' in on
    if 0xf2405200 <= addr < 0xf2405400: return {'b4:1000', '34:2000000'} <= on
    if 0xf2405600 <= addr < 0xf2405800: return {'b4:4000', '34:8000000'} <= on
    return False
for name in sys.argv[1:]:
    on, bad, n, message = set(), [], 0, {}
    for number, line in enumerate(open(name), 1):
        f = line.split()
        if not f or f[0] not in ('w', 'r', 'poll', 'watch', 'crc', 'bars', 'solid', 'frame', 'pins'): continue
        addr = 0xf3402098 if f[0] == 'frame' else int(f[1], 16); n += 1
        if f[0] == 'w' and addr == 0xf2a00028: on.add('display')  # first of Sony's 37 display clock writes
        if CLK3[0] <= addr < CLK3[1]: allowed = f[0] in ('r', 'poll') or (f[0] == 'w' and int(f[2], 16) == 0 and (addr, int(f[3], 16)) in CLK3_WRITES)
        else: allowed = clocked(addr, on)
        if f[0] == 'w' and 0xf2405700 <= addr < 0xf2405780:  # power chip: only complete messages traced in Sony's code
            message[addr - 0xf2405700] = int(f[3], 16) if int(f[2], 16) == 0 else -1
            if addr == 0xf240577c:
                if tuple(message.get(k) for k in range(0, 128, 4)) not in MESSAGES: allowed = False
                message = {}
        if f[0] == 'w' and addr == 0xf2405600 and int(f[3], 16) & 0x20000000 and message: allowed = False  # start with a half-written message
        if not allowed: bad.append('line %d: %s' % (number, line.strip()))
        if f[0] == 'w' and addr & ~0xff == 0xf2a30000 and addr & 0xf == 4: on.add('%x:%x' % (addr & 0xff, int(f[3], 16)))
    print(name, n, 'accesses,', ('all clocks on first' if n else 'REFUSED: nothing in it') if not bad else 'REFUSED: ' + '; '.join(bad[:5]))
    if bad or not n: sys.exit(1)
