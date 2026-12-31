#!/usr/bin/env python3
"""What the camera was doing when it stopped: reads the memory of mainline/mach/recorder.c, which a restart by the watchdog leaves alone.

recorder.py DUMP [System.map] [-n EVENTS] [-l LINES] [-o]     -o: the older of the two records. Without -n and -l the last 12 events of each kind and 40 lines of the log
DUMP is a copy of the 1 MB at 0xbb800000, taken while Sony's software runs or from a later mainline kernel, before two more Android kernels have started.
Newest last. Times are seconds since that kernel's start, as in its log. "OPEN" is what was begun and never ended."""
import argparse, bisect, struct

MAGIC, CPUS, CPU_EVENTS, EVENTS, HEAD = 0x35524543, 4, 1024, 4096, 4096
IRQ, SWITCH, CHIP, CHIP_CLOCK, CARD, FRONT, I2C, END = 1, 2, 3, 4, 5, 6, 7, 0x80
NAMES = {IRQ: "interrupt", SWITCH: "switch", CHIP: "graphics chip", CHIP_CLOCK: "graphics chip's clock", CARD: "memory card", FRONT: "power chip", I2C: "touch panel"}
STEPS = {0: "fill", 1: "copy", 2: "draw"}  # sugilite_drm.h
DONE = {0: 26, 1: 30, 2: 31}  # the bit in the chip's status that ends such a step
TICK = 1024e-9  # of the events' times, 32 bits of them


def records(dump):
    half = len(dump) // 2
    found = [dump[i * half:(i + 1) * half] for i in (0, 1)]
    return sorted((r for r in found if struct.unpack_from("<I", r)[0] == MAGIC), key=lambda r: struct.unpack_from("<I", r, 4)[0], reverse=True)


def why_none(dump):
    if not any(dump):
        return "all zero: somebody cleared this memory"
    if b"] beat: " in dump:
        return "its head is damaged, but text of a record is there (strings DUMP)"
    return "other contents: the power was cut, no kernel with a recorder has run since, or this is a copy of another place"


def text_of(record, size, end):
    start = HEAD + (CPUS * CPU_EVENTS + EVENTS) * 16
    ring = record[start:start + size]
    text = ring[end % size:] + ring[:end % size] if end > size else ring[:end]
    return text.decode(errors="replace").replace("\0", "").split("\n")[1:]


def events(record, at, count):
    """In the order they came. The running number has 16 bits, and one that is missing at the end was not finished."""
    found = [struct.unpack_from("<4I", record, at + 16 * i) for i in range(count)]
    found = [(what >> 16, what >> 8 & 0xff, what & 0xff, when, a, b) for when, what, a, b in found if what]
    if not found:
        return []
    numbers = {e[0] for e in found}
    last = next(n for n in numbers if (n + 1) & 0xffff not in numbers and (n - 1) & 0xffff in numbers or len(numbers) == 1)
    return sorted(found, key=lambda e: (e[0] - last - 1) & 0xffff)


class Symbols:
    def __init__(self, path):
        lines = [l.split() for l in open(path)] if path else []
        self.at = sorted((int(a, 16), n) for a, t, n in lines if t in "tT" and not n.startswith("$"))

    def name(self, pc):
        i = bisect.bisect(self.at, (pc, "~")) - 1
        if pc < 0xb0000000 and pc < (self.at[0][0] if self.at else 0xb0000000):
            return f"{pc:08x} (program or module)"
        return f"{pc:08x}" + (f" {self.at[i][1]}+{pc - self.at[i][0]:#x}" if i >= 0 and pc - self.at[i][0] < 0x10000 else "")


def name4(word):
    return struct.pack("<I", word).split(b"\0")[0].decode(errors="replace")


def describe(kind, a, b, symbols):
    end, kind = kind & END, kind & ~END
    if kind == IRQ:
        return f"interrupt {a} ended" if end else f"interrupt {a} at {symbols.name(b)}"
    if kind == SWITCH:
        return f"thread {a} ({'idle' if not a else name4(b)})"
    if kind == CHIP:
        return f"graphics chip says {a:08x}" if end else f"graphics chip: {STEPS.get(a & 0xff, a & 0xff)}, step {(a >> 16) + 1} of {a >> 8 & 0xff}, {b:08x}"
    if kind == CHIP_CLOCK:
        return "graphics chip's clock " + ("on" if a else "off")
    if kind == CARD:
        return f"{'card' if a >> 16 == 0 else 'slot %d' % (a >> 16)} command {a & 0xffff}" + (f" ended, {struct.unpack('<i', struct.pack('<I', b))[0]}" if end else f" for {b:08x}")
    if kind == FRONT and end and not a:
        return f"power chip ended, battery {b & 0xff} %" + (", flash up" if b >> 8 & 0xff else "") + {0: ", lens without power", 1: ", lens has power"}.get(b >> 16 & 0xff, "")
    if kind == FRONT and not end:
        return f"power chip: flash message {a}" + (", lens supply off" if b else "")
    return NAMES.get(kind, f"kind {kind}") + (f" ended, {struct.unpack('<i', struct.pack('<I', a))[0]}" if end else f" {a:x} {b:x}")


def report(record, symbols, count, lines):
    _, start, size, end = struct.unpack_from("<4I", record)
    traps, kernel = struct.unpack_from("<4I", record, 16), record[32:128].split(b"\0")[0].decode(errors="replace")
    log = text_of(record, size, end)
    print(f"start {start}, kernel {kernel}, {end} bytes of log")
    lists = [events(record, HEAD + cpu * CPU_EVENTS * 16, CPU_EVENTS) for cpu in range(CPUS)] + [events(record, HEAD + CPUS * CPU_EVENTS * 16, EVENTS)]
    stamps = [float(l[1:13]) for l in log if l[:1] == "[" and l[1:13].strip().replace(".", "").isdigit()]
    near = stamps[-1] if stamps else 0
    span = TICK * 2 ** 32

    def seconds(when):
        return when * TICK + round((near - when * TICK) / span) * span
    newest = max([seconds(l[-1][3]) for l in lists if l] + [near])
    print(f"last sign of life {newest:.6f}\n")
    for cpu, l in enumerate(lists[:CPUS]):
        if not l:
            print(f"processor {cpu}: nothing\n")
            continue
        open_, thread, name, last = None, None, "", seconds(l[-1][3])
        for n, kind, _, when, a, b in l:
            if kind == IRQ:
                open_ = (when, a, b)
            elif kind == IRQ | END:
                open_ = None
            elif kind == SWITCH:
                thread, name = a, name4(b)
        print(f"processor {cpu}: silent for the last {newest - last:.6f} s, thread {'?' if thread is None else thread} ({'idle' if thread == 0 else name})")
        if open_:
            print(f"  OPEN: interrupt {open_[1]} since {seconds(open_[0]):.6f}, it came at {symbols.name(open_[2])}")
        if traps[cpu]:
            print(f"  OPEN: a NEON trap of the program at {traps[cpu]:08x}")
        for n, kind, _, when, a, b in l[-count:]:
            print(f"  {seconds(when):13.6f} {describe(kind, a, b, symbols)}")
        print()
    print("devices")
    state = {}
    for n, kind, cpu, when, a, b in lists[CPUS]:
        key = (kind & ~END, a >> 16 if kind & ~END == CARD else 0)
        if kind == CHIP | END and key in state and not a >> DONE[state[key][2] & 0xff] & 1:
            continue  # the fill that runs beside a drawing
        if kind & END:
            state.pop(key, None)
        elif kind != CHIP_CLOCK:
            state[key] = (when, kind, a, b)
    for when, kind, a, b in state.values():
        print(f"  OPEN since {seconds(when):.6f}, {newest - seconds(when):.6f} s: {describe(kind, a, b, symbols)}")
    for n, kind, cpu, when, a, b in lists[CPUS][-count * 2:]:
        print(f"  {seconds(when):13.6f} {cpu} {describe(kind, a, b, symbols)}")
    print("\nlog")
    print("\n".join(l[:300] for l in log[-lines:]))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("dump"); p.add_argument("map", nargs="?"); p.add_argument("-n", type=int, default=12); p.add_argument("-l", type=int, default=40); p.add_argument("-o", action="store_true")
    args = p.parse_args()
    found = records(open(args.dump, "rb").read())
    if len(found) <= args.o:
        raise SystemExit("no record. " + why_none(open(args.dump, "rb").read()) if not found else "only one record in this memory")
    report(found[args.o], Symbols(args.map), args.n, args.l)


if __name__ == "__main__":
    main()
