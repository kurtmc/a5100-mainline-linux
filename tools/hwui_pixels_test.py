#!/usr/bin/env python3
"""Do the functions of mainline/android/hwui_pixels.cc paint the same as Skia's NEON code? hwui_pixels_test.py LIBHWUI.so [NEW.so] [RUNS] [SEED]

LIBHWUI.so is the one of the image, with NEON, which Unicorn can run. NEW.so is made from it with hwui_pixels.cc if it is not given or is -, and can be a finished one from an image. Each run is a random chain of stages, like those that Skia makes for a colour, a
gradient or a picture, painted by SkRasterPipeline::run of both. Skia itself has two versions: real numbers, and 16 bits, which it takes when it can. Compared with the first one a colour may differ by 1, with the second one by LIMIT.
Prints how many instructions a point took, before (NEON) and now. The functions for lines and text are the ones of pixels.h, which tools/pixels_test.py compares."""
import collections, os, random, re, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt
from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM, UcError
from unicorn.arm_const import *

LIMIT = 3
HEAP, STACK, END = 0x60000000, 0x7eff0000, 0x7f000000
WIDTH, HEIGHT = 23, 3  # of what is painted. Not a multiple of 8
RUN = "_ZNK16SkRasterPipeline3runEjjjj"
SOURCE = f"{android_hooks.SOURCES}/skia/src/core/SkRasterPipeline.h"


def stages():
    text = open(SOURCE).read()
    text = text[text.index("#define SK_RASTER_PIPELINE_STAGES"):]
    return {n: k for k, n in enumerate(re.findall(r"M\( *(\w+)\)", text[:text.index("\n\n")]))}


class Machine:
    """One library at address 0, where its pointers to itself are right as they are in the file"""

    def __init__(self, data, real_numbers=False):
        elf = nt.Elf(data)
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        for l in elf.loads:
            first, last = l[2] & ~0xfff, l[2] + l[5] + 0xfff & ~0xfff
            uc.mem_map(first, last - first)
            uc.mem_write(l[2], data[elf.offset(l[2]):elf.offset(l[2]) + l[4]])
        names = android_hooks.names(elf)
        self.start = names[RUN]
        with tempfile.NamedTemporaryFile() as f:
            f.write(data)
            f.flush()
            for line in subprocess.run(["llvm-readelf", "-rW", f.name], capture_output=True, text=True).stdout.splitlines():
                m = re.match(r"([0-9a-f]+) +[0-9a-f]+ +R_ARM_(?:GLOB_DAT|ABS32) +([0-9a-f]+)", line)
                if m: uc.mem_write(int(m[1], 16), struct.pack("<I", int(m[2], 16)))
        self.clear = names["__aeabi_memclr8"] & ~1
        if real_numbers:  # Skia takes them when a stage is missing in the table for 16 bits
            low = {v for n, v in names.items() if n.startswith("_ZN4neon4lowpL")}
            for l in elf.loads[2:]:
                for at in range(l[2], l[2] + l[4] - 3, 4):
                    if struct.unpack("<I", uc.mem_read(at, 4))[0] in low:
                        uc.mem_write(at, bytes(4))
        uc.mem_map(HEAP, 0x40000)
        uc.mem_map(STACK - 0x10000, 0x20000)
        uc.mem_map(END, 0x1000)
        uc.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
        uc.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 13, 0, 0, 2, END + 0x800))  # where translated code keeps the upper registers
        self.count = 0
        uc.hook_add(UC_HOOK_CODE, self.step)

    def step(self, uc, at, size, _):
        self.count += 1
        if at == self.clear:  # the only function of another library that run() needs for a short chain
            uc.mem_write(uc.reg_read(UC_ARM_REG_R0), bytes(uc.reg_read(UC_ARM_REG_R1)))
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    def paint(self, heap, pipeline, x, y, w, h):
        uc = self.uc
        uc.mem_write(HEAP, heap)
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), (pipeline, x, y, w)):
            uc.reg_write(r, v)
        uc.reg_write(UC_ARM_REG_SP, STACK)
        uc.mem_write(STACK, struct.pack("<I", h))
        uc.reg_write(UC_ARM_REG_LR, END | 1)
        kept = (UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11, *range(UC_ARM_REG_D8, UC_ARM_REG_D8 + 8))
        for k, r in enumerate(kept):
            uc.reg_write(r, 0x1234567 * (k + 1))
        self.count = 0
        uc.emu_start(self.start, END, count=3000000)
        assert uc.reg_read(UC_ARM_REG_PC) == END, "it did not come back"
        assert uc.reg_read(UC_ARM_REG_SP) == STACK and all(uc.reg_read(r) == 0x1234567 * (k + 1) for k, r in enumerate(kept)), "a register that belongs to the caller has another value"
        return bytes(uc.mem_read(HEAP, len(heap)))


class Heap:
    def __init__(self):
        self.data = bytearray()

    def put(self, data):
        self.data += bytes(-len(self.data) % 16)
        self.data += data
        return HEAP + len(self.data) - len(data)


def pixel(r, kind):
    """A random point. Colours are multiplied by the opacity already, except in kinds without one."""
    a = r.choice((0, 255, 255, r.randrange(256)))
    if kind == "8888":
        return struct.pack("<4B", *(r.randint(0, a) for _ in range(3)), a)
    if kind == "4444":
        a >>= 4
        return struct.pack("<H", a | sum(r.randint(0, a) << s for s in (4, 8, 12)))
    return struct.pack("<H", r.randrange(65536)) if kind in ("565", "rg88") else bytes([a])


MODES = "dstatop dstin dstout dstover srcatop srcin srcout srcover srcover srcover srcover clear modulate multiply plus_ screen xor_ darken difference exclusion hardlight lighten overlay colorburn colordodge softlight hue saturation color luminosity".split()
SIZE = {"8888": 4, "4444": 2, "565": 2, "a8": 1, "rg88": 2}


def chain(r, heap):
    """[(stage, context)], and what is painted on: (address, kind)"""
    f = lambda *v: heap.put(struct.pack(f"<{len(v)}f", *v))
    pictures = lambda kind, w, h: heap.put(b"".join(pixel(r, kind) for _ in range(w * h)))
    out = []
    source = r.choice(("colour", "colour", "gradient", "gradient", "picture", "picture", "picture", "load"))
    kind = r.choice(("8888", "8888", "8888", "8888", "565", "a8", "4444"))
    to = pictures(kind, WIDTH + 9, HEIGHT + 2)
    memory = heap.put(struct.pack("<II", to, WIDTH + 9))
    if source == "colour":
        a = r.choice((1.0, r.random()))
        c = [r.random() * a for _ in range(3)] + [a]
        out.append(("uniform_color", heap.put(struct.pack("<4f4H", *c, *(int(v * 255 + .5) for v in c)))) if r.random() < .8 else (r.choice(("black_color", "white_color")), 0))
    elif source == "load":
        k = r.choice(("8888", "565", "a8", "4444", "rg88"))
        out.append(("load_" + k, heap.put(struct.pack("<II", pictures(k, WIDTH + 9, HEIGHT + 2), WIDTH + 9))))
    else:
        out.append(("seed_shader", 0))
        big = r.choice((.05, .3, 1, 1.7))
        how = r.randrange(5)
        if how == 0: out.append(("matrix_translate", f(r.randint(-9, 9), r.randint(-3, 3))))
        elif how < 3: out.append(("matrix_scale_translate", f(big, big, r.uniform(-9, 9), r.uniform(-3, 3))))
        elif how == 3: out.append(("matrix_2x3", f(big, r.uniform(-1, 1), r.uniform(-9, 9), r.uniform(-1, 1), big, r.uniform(-3, 3))))
        else: out.append(("matrix_perspective", f(big, 0, 1, 0, big, 1, .001, .002, 1)))
    if source == "gradient":
        out[-1] = ("matrix_scale_translate", f(1 / WIDTH, 1 / HEIGHT, r.uniform(-.2, .2), r.uniform(-.2, .2)))
        out += [(s, 0) for s in r.choice(((), ("xy_to_radius",), ("xy_to_unit_angle",)))] + [(r.choice(("clamp_x_1", "clamp_x_1", "mirror_x_1", "repeat_x_1")), 0)]
        stops = r.choice((2, 2, 3, 5, 11))
        colours = [[r.random() for _ in range(3)] + [r.choice((1, r.random()))] for _ in range(stops + 1)]
        if stops == 2:
            out.append(("evenly_spaced_2_stop_gradient", heap.put(struct.pack("<8fI", *(b - a for a, b in zip(*colours[:2])), *colours[0], 0))))
        else:
            even = r.random() < .5
            ts = [k / (stops - 1) for k in range(stops)] if even else [0] + sorted(r.random() for _ in range(stops - 2)) + [1]
            fs = [[(colours[min(k + 1, stops - 1)][c] - colours[k][c]) / max((ts[min(k + 1, stops - 1)] - ts[k]), 1e-3) for k in range(stops)] + [0] * 8 for c in range(4)]
            bs = [[colours[k][c] - fs[c][k] * ts[k] for k in range(stops)] + [0] * 8 for c in range(4)]
            out.append(("evenly_spaced_gradient" if even else "gradient", heap.put(struct.pack("<I9II", stops, *(f(*x) for x in fs), *(f(*x) for x in bs), f(*ts), 0))))
        out.append(("premul", 0))
    if source == "picture":
        k, w, h = r.choice(("8888", "8888", "8888", "565", "a8", "4444", "rg88")), r.randint(1, 20), r.randint(1, 9)
        around = r.choice((None, None, "decal_x_and_y", "decal_x", "decal_y"))
        mask = around and heap.put(struct.pack("<16I2f", *[0] * 16, w, h))
        if around: out.append((around, mask))
        out.append(("bilerp_clamp_8888" if k == "8888" and r.random() < .4 else "gather_" + k, heap.put(struct.pack("<IIff", pictures(k, w, h), w, w, h))))
        if around: out.append(("check_decal_mask", mask))
        if k == "a8": out.append(("set_rgb", f(r.random(), r.random(), r.random()))); out.append(("premul", 0))
    if r.random() < .3: out.append((r.choice(("clamp_0", "clamp_1", "clamp_a", "clamp_gamut", "clamp_gamut", "swap_rb", "force_opaque", "alpha_to_gray", "bt709_luminance_or_luma_to_alpha")), 0))
    if r.random() < .2: out.append(("scale_1_float", f(r.random())))
    if r.random() < .2: out.append(("dither", f(r.choice((1 / 255, 1 / 63)))))
    cover = r.choice((None, None, "1_float", "u8", "u8", "565"))
    context = {None: 0, "1_float": f(r.random()), "u8": heap.put(struct.pack("<II", pictures("a8", WIDTH + 9, HEIGHT + 2), WIDTH + 9)), "565": heap.put(struct.pack("<II", pictures("565", WIDTH + 9, HEIGHT + 2), WIDTH + 9))}[cover]
    if kind == "8888" and r.random() < .3:
        if cover in ("1_float", "u8"): out.append(("scale_" + cover, context))
        out.append(("srcover_rgba_8888", memory))
    elif r.random() < .1:
        out.append(("store_" + kind, memory))
    else:
        out.append((f"load_{kind}_dst", memory))
        mode = r.choice(MODES)
        if cover and mode == "srcover" and r.random() < .5:
            out += [("scale_" + cover, context), (mode, 0)]
        else:
            out.append((mode, 0))
            if cover: out.append(("lerp_" + cover, context))
        out.append(("store_" + kind, memory))
    return out, to, kind


def parts(data, kind):
    if kind == "8888" or kind == "a8":
        return list(data)
    words = struct.unpack(f"<{len(data) // 2}H", data)
    return [w >> s & m for w in words for s, m in (((0, 31), (5, 63), (11, 31)) if kind == "565" else ((0, 15), (4, 15), (8, 15), (12, 15)))]


def main():
    old, new = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "-"
    runs, seed = int(sys.argv[3]) if len(sys.argv) > 3 else 2000, int(sys.argv[4]) if len(sys.argv) > 4 else 1
    before = open(old, "rb").read()
    after = open(new, "rb").read() if new != "-" else android_hooks.hooked(before, f"{nt.PROJECT}/mainline/android/hwui_pixels.cc")
    number = stages()
    whole, short, ours = Machine(before, True), Machine(before), Machine(after)
    bad, most, far, steps, seen = 0, [0, 0], collections.Counter(), collections.defaultdict(list), collections.Counter()
    for n in range(runs):
        r = random.Random(f"{seed} {n}")
        heap = Heap()
        what, to, kind = chain(r, heap)
        last = 0
        for stage, context in what:
            last = heap.put(struct.pack("<III", last, number[stage], context))
            seen[stage] += 1
        pipeline = heap.put(struct.pack("<IIii", 0, last, len(what), 1 + sum(2 if c else 1 for _, c in what)))
        x, y, w, h = r.randint(0, 9), r.randint(0, 2), r.randint(1, WIDTH), r.randint(1, HEIGHT)
        size = (WIDTH + 9) * (HEIGHT + 2) * SIZE[kind]
        images = []
        for m in (whole, short, ours):
            try:
                after_ = m.paint(bytes(heap.data), pipeline, x, y, w, h)
            except (UcError, AssertionError) as e:
                sys.exit(f"run {n} of seed {seed}: {what}: {e}, at {m.uc.reg_read(UC_ARM_REG_PC):x}")
            images.append(parts(after_[to - HEAP:to - HEAP + size], kind))
            steps[m].append((m.count, w * h))
        differs = [max(abs(a - b) for a, b in zip(images[k], images[2])) for k in (0, 1)]
        names = {s for s, _ in what}
        if names & {"scale_565", "lerp_565"}:  # they ask which opacity is larger. When both are the same, Skia's two versions can answer differently
            differs[1] = differs[0]
        if differs[0] > (1 if not names & {"hue", "saturation", "color", "luminosity"} else 16) or differs[1] > (LIMIT if differs[0] <= 1 else 16):  # these divide by almost nothing when all is grey
            bad += 1
            if bad <= 12: print(f"BAD run {n}: differs by {differs[0]} from real numbers, by {differs[1]} from Skia's choice; {' '.join(s for s, _ in what)}")
        most = [max(a, b) for a, b in zip(most, differs)]
        far[differs[0], differs[1]] += 1
    per = [sum(c for c, _ in steps[m]) / sum(p for _, p in steps[m]) for m in (short, ours)]
    print(f"{runs} runs, {bad} BAD; the largest difference is {most[0]} from Skia's real numbers and {most[1]} from its own choice; {len(seen)} different stages; (difference from real numbers, from its choice): runs {dict(sorted(far.items()))}")
    print(f"instructions for each point: {per[0]:.0f} with NEON, {per[1]:.0f} now")
    sys.exit(bad > 0)


if __name__ == "__main__":
    main()
