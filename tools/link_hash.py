"""Hash of the sensor writes in a play script. tools/check_script.py accepts only the sequences traced in Sony's driver, unaltered."""
import hashlib
LINK_PAGES = (0xfc088, 0xfc0a3, 0xf3122)  # serial link to the sensor and its receiver
POWER_PAGES = (0xfc029, 0xf292b)  # sensor power lines and the receiver's inputs. With these the kept bits and the waits count too.
def pages(lines): return {int(f[1], 16) >> 12 for f in map(str.split, lines) if f and f[0] == 'w'}
def digest(lines):
    lines = list(lines); power = pages(lines) & set(POWER_PAGES); out = []
    for f in map(str.split, lines):
        if f and f[0] == 'w' and int(f[1], 16) >> 12 in LINK_PAGES + (POWER_PAGES if power else ()): out.append('%x=%x' % (int(f[1], 16), int(f[3], 16)) + (':%x' % int(f[2], 16) if power else ''))
        elif power and f and f[0] == 'ms': out.append('ms' + f[1])
    return hashlib.sha256(' '.join(out).encode()).hexdigest()[:16]
