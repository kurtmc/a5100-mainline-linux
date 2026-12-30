#!/usr/bin/env python3
"""libjpeg.so takes its functions in C and not those for NEON, which are several times slower once they are translated. It has both, and jsimd_can_...() says for each if the NEON one is there. For three of those in C the compiler
made NEON code, too: they come from mainline/android/jpeg.cc.
Android's own system does this work, too: it saves a picture of each app that one leaves.

android_jpeg.py IN.so OUT.so
android_jpeg.py test IN.so [ROOT]   compares the bytes that come out, and counts instructions. ROOT and the other programs: see tools/hwui_bench/bench.py. The headers of libjpeg-turbo 2.1.0 have to be in build/jpeg/include"""
import os, re, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

YES, NO = bytes.fromhex("0100a0e3 1eff2fe1"), bytes.fromhex("0000a0e3 1eff2fe1")  # mov r0, #1 or #0; bx lr
PATH = "/system/lib/libjpeg.so"


def plain(data, report=print):
    elf, out, count = nt.Elf(data), bytearray(data), 0
    for name, at in android_hooks.names(elf).items():
        at = elf.offset(at & ~1) + 24
        if name.startswith("jsimd_can_") and data[at:at + 8] == YES:
            out[at:at + 8] = NO
            count += 1
    if count != 24:
        raise ValueError(f"{count} functions of libjpeg.so ask for NEON, not 24")
    report(f"{count} functions of libjpeg.so are those in C")
    return android_hooks.hooked(bytes(out), f"{nt.PROJECT}/mainline/android/jpeg.cc", report=report)


TASKS = [("save", s, q, p) for s, q, p in ((22, 80, 2), (22, 95, 1), (21, 90, 2), (11, 97, 1), (22, 80, 3), (22, 60, 4))] + \
    [("load", s, q, scale, kind, m) for s, q, scale, kind, m in ((21, 95, 8, 32, 0), (22, 90, 8, 32, 0), (12, 90, 8, 32, 0), (11, 90, 8, 32, 0), (22, 90, 8, 565, 0), (22, 90, 8, 8, 0), (21, 95, 4, 32, 0), (22, 90, 4, 32, 0), (22, 90, 2, 32, 0), (22, 90, 1, 32, 0),
                                                                 (22, 90, 8, 32, 1), (22, 90, 8, 32, 2), (21, 90, 8, 32, 2), (22, 90, 8, 565, 2))]


def test(path, root):
    p, w = nt.PROJECT, f"{nt.PROJECT}/build/jpeg"
    subprocess.run([f"{android_hooks.NDK}/clang", "--target=armv7a-linux-androideabi33", "-O1", "-w", f"-I{w}/include", f"{p}/tools/jpeg_bench.c", "-o", f"{w}/bench", os.path.abspath(path)], check=True)
    data = open(path, "rb").read()
    libraries = {"NEON": data, "C": plain(data)}
    for name, d in libraries.items():
        with open(f"{w}/{name}.so", "wb") as f:
            f.write(d)
    names = [*libraries]
    for other in os.environ.get("ALSO", "").split():
        names.append(other)
    bad = 0
    for task in TASKS:
        said = {}
        for name in names:
            so = name if "/" in name else f"{w}/{name}.so"
            translated = "/" in name
            stubs = nt.Elf(open(so, "rb").read()).loads[-1][2] if translated else 0xf000000
            linker = android_hooks.names(nt.Elf(open(f"{root}/system/apex/com.android.runtime/bin/linker", "rb").read()))["__dl_debuggerd_init"]
            r = subprocess.run(["bwrap", "--unshare-pid", "--ro-bind", root, "/", "--ro-bind", f"{root}/system/apex", "/apex", "--dev", "/dev", "--proc", "/proc", "--ro-bind", "/usr", "/usr", "--symlink", "usr/lib", "/lib",
                                "--symlink", "usr/lib64", "/lib64", "--bind", w, "/dev/shm", "--ro-bind", os.path.realpath(f"{p}/build/qemu-arm"), "/dev/qemu", "--ro-bind", os.path.realpath(f"{p}/build/count.so"), "/dev/count.so", "--ro-bind", os.path.abspath(so), PATH, "--ro-bind", f"{w}/bench", "/bench/hwui_bench", "--setenv", "LD_LIBRARY_PATH", "/system/lib",
                                "--setenv", "ANDROID_ROOT", "/system", "--unsetenv", "LD_PRELOAD", "--setenv", "DEBUGGERD", f"{linker:x}", "/dev/qemu", "-plugin", "/dev/count.so,out=/dev/shm/count,from=1",
                                "-cpu", "cortex-a15,neon=off,vfp-d32=off" if translated else "cortex-a15", "/bench/start", "/apex/com.android.runtime/bin/linker", "/bench/hwui_bench", *map(str, task), "2"], capture_output=True, text=True)
            m = re.search(r"sum (\w+) size (\d+)", r.stdout)
            if not m:
                sys.exit(f"{name} {task}: {r.stdout[-300:]} {r.stderr[-300:]}")
            count = [sum(int(l.split()[k]) for l in open(f"{w}/count")) for k in range(1, 6)]
            said[name] = m[0], count[0] / 2e6, sum(c * n for c, n in zip(count, (2, 43, 185, 43, 185))) / 2e6
        same = len({v[0] for v in said.values()}) == 1
        bad += not same
        print(f"{'same' if same else 'DIFFERENT':9} {' '.join(map(str, task)):22} " + ", ".join(f"{os.path.basename(k)}: {v[1]:.1f} million, {v[2]:.0f} ms" for k, v in said.items()))
    print(f"{len(TASKS)} tasks, {bad} BAD")
    return bad > 0


if __name__ == "__main__":
    if sys.argv[1] == "test":
        sys.exit(test(sys.argv[2], os.path.realpath(sys.argv[3] if len(sys.argv) > 3 else f"{nt.PROJECT}/build/hwui/root")))
    with open(sys.argv[1], "rb") as f:
        result = plain(f.read())
    with open(sys.argv[2], "wb") as f:
        f.write(result)
