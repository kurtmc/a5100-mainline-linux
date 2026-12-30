#!/usr/bin/env python3
"""Put mainline/android/layer.c into SurfaceFlinger: android_layer.py IN OUT. android_layer.py test ORIGINAL compares it with the original (needs the Python package unicorn)."""
import os, random, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

SOURCE = f"{nt.PROJECT}/mainline/android/layer.c"
FLAGS = ["--target=armv7a-linux-androideabi33", "-mcpu=cortex-a5", "-mfpu=vfpv4-d16", "-mfloat-abi=softfp", "-mthumb", "-O2", "-Wall", "-ffreestanding", "-fno-builtin", "-fno-unroll-loops", "-fno-vectorize", "-fno-slp-vectorize", "-fno-stack-protector", "-fno-unwind-tables",
         "-fno-asynchronous-unwind-tables", "-mllvm", "-post-RA-scheduler=0"]
OLD, BEHIND = "_ZNK7android5Layer17getColorTransformEv", "_ZNK7android5Layer17hasColorTransformEv"
CALLS = {"hold": "_ZN7android7RefBase12weakref_type16attemptIncStrongEPKv", "let_go": "_ZNK7android7RefBase9decStrongEPKv"}
BEGIN = bytes.fromhex("2de9f04381b02ded108ba2b004466448")  # where these offsets in a layer are right


def patched(data, report=print):
    elf = nt.Elf(data)
    names = android_hooks.names(elf)
    if OLD not in names:
        return None
    at, end = names[OLD] & ~1, names[BEHIND] & ~1
    if data[elf.offset(at):elf.offset(at) + len(BEGIN)] != BEGIN:
        raise ValueError("another getColorTransform() than the one that layer.c is for")
    with tempfile.TemporaryDirectory(prefix="layer") as t:
        subprocess.run([f"{android_hooks.NDK}/clang", *FLAGS, "-c", SOURCE, "-o", f"{t}/l.o"], check=True)
        with open(f"{t}/names.s", "w") as f:
            f.write(".syntax unified\n" + "".join(f".globl {n}\n.type {n}, %function\n.set {n}, {names[x]:#x}\n" for n, x in CALLS.items()))
        subprocess.run([f"{android_hooks.NDK}/clang", *FLAGS[:1], "-c", f"{t}/names.s", "-o", f"{t}/n.o"], check=True)
        with open(f"{t}/link.ld", "w") as f:
            f.write(f"SECTIONS {{ . = {at:#x}; .text : {{ *(.layer) }} /DISCARD/ : {{ *(.ARM.*) *(.comment) *(.note*) }} }}")
        subprocess.run(["ld.lld", "-T", f"{t}/link.ld", "-e", "0", "-o", f"{t}/l", f"{t}/l.o", f"{t}/n.o"], check=True)
        subprocess.run(["llvm-objcopy", "-O", "binary", "-j", ".text", f"{t}/l", f"{t}/l.bin"], check=True)
        code = open(f"{t}/l.bin", "rb").read()
    if len(code) > end - at:
        raise ValueError(f"{len(code)} bytes, there is room for {end - at}")
    report(f"getColorTransform: {len(code)} bytes instead of {end - at}")
    return data[:elf.offset(at)] + code.ljust(end - at, b"\0") + data[elf.offset(end):]


def test(path, runs=3000, usual=0.5):
    """Layers in layers with random matrices, in the original and here. usual: how many have the matrix that changes nothing."""
    from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM, Uc
    from unicorn.arm_const import UC_ARM_REG_CP_REG, UC_ARM_REG_FPEXC, UC_ARM_REG_FPSCR, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R11, UC_ARM_REG_SP
    data = open(path, "rb").read()
    elf = nt.Elf(data)
    names, machines, rng = android_hooks.names(elf), [], random.Random(3)
    base, layers, stack, end = 0x10000000, 0x40000000, 0x50000000, 0x60000000
    for code in (data, patched(data)):
        uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        uc.ctl_set_cpu_model(17)  # Cortex-A15
        for p in nt.Elf(code).loads:
            uc.mem_map(base + (p[2] & ~0xfff), (p[2] + p[5] + 0xfff & ~0xfff) - (p[2] & ~0xfff))
            uc.mem_write(base + p[2], code[p[1]:p[1] + p[4]])
        for at in (layers, stack, end):
            uc.mem_map(at, 0x10000)
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 1, 0, 0, 2, 0xf << 20))
        uc.reg_write(UC_ARM_REG_CP_REG, (15, 0, 0, 13, 0, 0, 2, stack))  # where translated code keeps d16 to d31
        uc.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
        said, count, refuse = [], [0], set()

        def step(uc, at, size, _, said=said, count=count, refuse=refuse):
            count[0] += 1
            if at - base in (names[CALLS["hold"]], names[CALLS["let_go"]]):
                held, what = at - base == names[CALLS["hold"]], uc.reg_read(UC_ARM_REG_R0)
                said.append((held, what))
                for r in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3):
                    uc.reg_write(r, 0x55555555)
                uc.reg_write(UC_ARM_REG_R0, int(what not in refuse) if held else 0x55555555)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        uc.hook_add(UC_HOOK_CODE, step)
        # The table of virtual functions of the layers here, and the distance to their part that counts who uses them
        uc.mem_write(layers + 0xf000, struct.pack("<3i", 0x2000, 0, 0) + bytes(0x88) + struct.pack("<I", base + names[OLD]))
        for at in elf.pointers() or ():
            uc.mem_write(base + at, struct.pack("<I", int.from_bytes(uc.mem_read(base + at, 4), "little") + base & 0xffffffff))
        for at, size in elf.got:
            for k in range(at, at + size, 4):
                if not any(uc.mem_read(base + k, 4)):
                    uc.mem_write(base + k, struct.pack("<I", layers + 0xf800))
        machines.append((uc, said, count, refuse))
    one, wrong, sums, special = [float(k % 5 == 0) for k in range(16)], 0, [0, 0], [0.0, -0.0, 1.0, -1.0, 1e10, -1e10, 1e-10]
    for n in range(runs):
        depth, results = rng.randrange(1, 4), []
        matrices = [one if rng.random() < usual else [rng.choice(special) if rng.random() < 0.3 else rng.uniform(-2, 2) for _ in range(16)] for _ in range(depth)]
        gone = {layers + 0xe000 + 16 * k for k in range(depth) if rng.random() < 0.1}
        for uc, said, count, refuse in machines:
            said.clear(); refuse.clear(); refuse.update(gone); count[0] = 0
            for k, m in enumerate(matrices):
                at = layers + 0x3000 * k
                uc.mem_write(at, struct.pack("<I", layers + 0xf00c))
                uc.mem_write(at + 0x490, struct.pack("<16f", *m))
                uc.mem_write(at + 0x1a84, struct.pack("<II", at + 0x3000 if k + 1 < depth else 0, layers + 0xe000 + 16 * k))
            kept = [rng.getrandbits(32) for _ in range(8)] if uc is machines[0][0] else kept
            for r, v in zip(range(UC_ARM_REG_R4, UC_ARM_REG_R4 + 8), kept):
                uc.reg_write(r, v)
            uc.mem_write(stack, b"\x77" * 0x10000)
            uc.reg_write(UC_ARM_REG_SP, stack + 0x8000); uc.reg_write(UC_ARM_REG_LR, end); uc.reg_write(UC_ARM_REG_R0, stack + 0x9000); uc.reg_write(UC_ARM_REG_R1, layers); uc.reg_write(UC_ARM_REG_FPSCR, 0)
            uc.emu_start(base + names[OLD], end, 0, 100000)
            same = [uc.reg_read(r) for r in range(UC_ARM_REG_R4, UC_ARM_REG_R4 + 8)] == kept and uc.reg_read(UC_ARM_REG_SP) == stack + 0x8000 and uc.reg_read(UC_ARM_REG_PC) == end
            results.append((struct.unpack("<16f", uc.mem_read(stack + 0x9000, 64)), bytes(uc.mem_read(stack + 0x8000, 0x1000)), bytes(uc.mem_read(stack + 0x9040, 0x100)), list(said), same))
            sums[uc is machines[1][0]] += count[0]
        (a, *x), (b, *y) = results
        if x != y or not x[-1] or any(p != q and (p == p or q == q) for p, q in zip(a, b)):
            wrong += 1
            if wrong < 4:
                print("BAD", depth, matrices, results)
    print(f"{runs} runs, {wrong} BAD, {sums[0] / runs:.0f} instructions with NEON, now {sums[1] / runs:.0f}")
    return wrong


if __name__ == "__main__":
    if sys.argv[1] == "test":
        sys.exit(test(sys.argv[2]) != 0)
    with open(sys.argv[1], "rb") as f:
        new = patched(f.read())
    if new is None:
        sys.exit("no getColorTransform() in it")
    with open(sys.argv[2], "wb") as f:
        f.write(new)
    os.chmod(sys.argv[2], os.stat(sys.argv[1]).st_mode)
