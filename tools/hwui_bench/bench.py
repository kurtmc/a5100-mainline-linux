#!/usr/bin/env python3
"""Compares and measures libhwui.so without Android around it and without a camera.

bench.py prepare                      takes a small part of Android out of build/android/card/system.erofs and builds the programs. Again after a change of bench.cc
bench.py library OUT.so [SOURCE.cc...]  the library of the image with these of our functions. FAST=1: without the translation from NEON, for the comparison
bench.py same OLD.so NEW.so [COUNT]   do both draw the same COUNT pictures of random views, and say the same about what changed? For libraries made with FAST=1
bench.py run LIBRARY.so ARGS...       see bench.cc. "queue x 5000" tests hwui_queue.cc
bench.py count LIBRARY.so [scroll|ripple] [LINES] [FIRST LAST]  instructions and cache misses of the pictures after FIRST up to LAST, and which functions they are in

The milliseconds are worked out: 2 ns for an instruction, 43 ns for a line of memory from the big cache, 185 ns for one from the memory. Each picture begins with empty caches. They
are good for comparing two libraries, they are not the time on the camera.

LIBC=FILE: with another libc.so.
Needs build/qemu-arm, QEMU's emulator for single programs with plugins: vendor/qemu/src/configure --target-list=arm-linux-user --static --enable-plugins. What is not there is said."""
import bisect, collections, os, re, shutil, subprocess, sys, tempfile, zipfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import android_fixes, android_hooks as hooks, neon_patch_image as image, neon_translate as nt

P = nt.PROJECT
ROOT, WORK = f"{P}/build/hwui/root", f"{P}/build/hwui"
LIB, BIONIC = f"{ROOT}/system/lib", f"{ROOT}/system/apex/com.android.runtime/lib/bionic"
PATH = "/system/lib/libhwui.so"
NAMESPACES = """dir.system = /bench
[system]
additional.namespaces =
namespace.default.isolated = false
namespace.default.search.paths = /system/lib:/apex/com.android.runtime/lib/bionic:/apex/com.android.art/lib:/apex/com.android.i18n/lib
"""
COSTS = [2, 43, 185, 43, 185]  # ns: an instruction, code from the big cache and from memory, data from the big cache and from memory
JUMP = """.globl {name}
.type {name}, %function
.thumb_func
{name}:
movw ip, :lower16:(library-(1f+4))
movt ip, :upper16:(library-(1f+4))
1: add ip, pc
ldr.w ip, [ip]
push {{r0}}
ldr r0, 2f
add ip, r0
pop {{r0}}
bx ip
.balign 4
2: .word 0x{at:x}"""


def data(path):
    with open(path, "rb") as f:
        return f.read()


def call(*command, **more):
    return subprocess.run(command, check=True, **more)


def prepare():
    for path in ("lib", "bin/linker", "bin/bootstrap", "apex/com.android.runtime", "apex/com.android.art/lib", "apex/com.android.i18n/lib", "fonts/Roboto-Regular.ttf", "framework/framework.jar", "etc"):
        to = f"{ROOT}/system/{path}"
        if not os.path.exists(to):
            os.makedirs(os.path.dirname(to), exist_ok=True)
            subprocess.run(["fsck.erofs", f"--extract={to}", "--no-preserve", "--overwrite", f"--path=/system/{path}", f"{P}/build/android/card/system.erofs"], capture_output=True)
    for folder in ("bench", "data", "linkerconfig", "usr", "vendor/lib", "dev", "proc", "apex"):
        os.makedirs(f"{ROOT}/{folder}", exist_ok=True)
    with open(f"{ROOT}/linkerconfig/ld.config.txt", "w") as f:
        f.write(NAMESPACES)
    with zipfile.ZipFile(f"{ROOT}/system/framework/framework.jar") as jar:  # the program of the ripple is a text in Android's Java part
        text = next(m[0] for x in jar.namelist() if x.endswith(".dex") for m in re.finditer(rb"uniform vec2 in_origin;[^\0]+sparkleAlpha[^\0]+", jar.read(x)))
    with open(f"{ROOT}/bench/ripple.sksl", "wb") as f:
        f.write(text)
    sysroot = f"{P}/vendor/alpine/sysroot"
    ours = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True).stdout.strip()
    call("clang", "--target=armv7-alpine-linux-musleabihf", f"--sysroot={sysroot}", f"-resource-dir={sysroot}/usr/lib/llvm23/lib/clang/23", "-isystem", f"{ours}/include", "-fuse-ld=lld", "-static", "-O1", "-marm",
         "-mcpu=cortex-a5", "-mfpu=vfpv4-d16", "-rtlib=compiler-rt", "-unwindlib=none", "-w", "-Wl,--image-base=0x100000", "-o", f"{ROOT}/bench/start", f"{HERE}/start.c")
    glib = subprocess.run(["pkg-config", "--cflags", "--libs", "glib-2.0"], capture_output=True, text=True).stdout.split()
    call("gcc", "-shared", "-fPIC", "-O2", f"-I{P}/vendor/qemu/src/include/plugins", f"-I{P}/vendor/qemu/src/include", "-o", f"{WORK}/count.so", f"{HERE}/count.c", *glib)

    libraries = [f"{LIB}/libc++.so", f"{LIB}/libutils.so", *(f"{BIONIC}/{x}.so" for x in ("libc", "libdl", "libm"))]
    flags = [x for x in hooks.FLAGS + hooks.HWUI if x not in ("-fno-exceptions", "-fvisibility=hidden", "-Wall")]
    objects = [f"{WORK}/{x}.o" for x in ("bench", "queue")]
    for x in objects:
        call(f"{hooks.NDK}/clang++", *flags, "-fno-exceptions", "-w", "-c", f"{HERE}/{os.path.basename(x)[:-2]}.cc", "-o", x)
    # The library hides most of its functions, so each has a jump to its place in there. The C++ library of the NDK gives its names another number.
    known, there = hooks.names(nt.Elf(original())), set()
    for library in libraries:
        there |= {x.split()[-1].split("@")[0] for x in subprocess.run(["llvm-nm", "-D", "--defined-only", library], capture_output=True, text=True).stdout.splitlines()}
    wanted = [x.split()[1] for x in subprocess.run(["llvm-nm", "-u", *objects], capture_output=True, text=True).stdout.splitlines() if len(x.split()) == 2]
    with open(f"{WORK}/jumps.s", "w") as f:
        f.write(".syntax unified\n.text\n")
        for name in set(wanted) - there:
            at = known.get(re.sub(r"St6__ndk1", "St3__1", name.removeprefix("library")))
            if at:
                f.write(JUMP.format(name=name, at=at) + "\n")
    call(f"{hooks.NDK}/clang", "--target=armv7a-linux-androideabi33", "-o", f"{ROOT}/bench/hwui_bench", *objects, f"{WORK}/jumps.s", *libraries, "-Wl,--allow-shlib-undefined")


def original():
    return data(f"{P}/vendor/android/tree2{PATH}")


def library(to, *sources):
    made = android_fixes.FIXES.get(PATH, lambda x: x)(original())
    made = hooks.hooked(made, *sources) if sources else made
    if os.environ.get("FAST"):
        with open(to, "wb") as f:
            f.write(made)
        return
    os.makedirs(image.CACHE, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=WORK) as t:
        with open(f"{t}/in", "wb") as f:
            f.write(made)
        _, new, said = image.work((PATH, f"{t}/in", f"{t}/new", []))
        print(said)
        shutil.move(new, to)


def translated(path):
    return len(nt.Elf(data(path)).loads) > len(nt.Elf(original()).loads) + 1  # one part more has our functions, two the translation


def run(path, *what, plugin=None):
    """Runs hwui_bench with a library. Untranslated libraries get a processor that has NEON."""
    command = ["bwrap", "--unshare-pid", "--bind", ROOT, "/", "--bind", f"{ROOT}/system/apex", "/apex", "--dev", "/dev", "--proc", "/proc", "--ro-bind", "/usr", "/usr", "--symlink", "usr/lib", "/lib",
               "--symlink", "usr/lib64", "/lib64", "--bind", f"{P}/build", f"{P}/build", "--ro-bind", os.path.abspath(path), PATH, *(["--ro-bind", os.path.abspath(os.environ["LIBC"]), "/apex/com.android.runtime/lib/bionic/libc.so"] if "LIBC" in os.environ else []), "--setenv", "LD_LIBRARY_PATH", "/system/lib", "--setenv", "ANDROID_ROOT", "/system",
               "--setenv", "ANDROID_DATA", "/data", "--unsetenv", "LD_PRELOAD", "--setenv", "DEBUGGERD", f"{hooks.names(nt.Elf(data(f'{ROOT}/system/apex/com.android.runtime/bin/linker')))['__dl_debuggerd_init']:x}"]
    parts = nt.Elf(data(path)).loads
    command += ["--setenv", "STUBS_AT", f"{parts[-1][2] if translated(path) else 0xf000000:x}", os.path.realpath(f"{P}/build/qemu-arm"), *(["-plugin", plugin] if plugin else []),
                "-cpu", "cortex-a15,neon=off,vfp-d32=off" if translated(path) else "cortex-a15", "/bench/start", "/apex/com.android.runtime/bin/linker", "/bench/hwui_bench", *map(str, what)]
    return subprocess.run(command, capture_output=True, text=True).stdout


def same(old, new, count=2000):
    told = [[x for x in run(path, "fuzz", "raster", count).splitlines() if " damage " in x] for path in (old, new)]
    different = sum(a != b for a, b in zip(*told))
    print(f"{different} of {len(told[0])} pictures are different, and there were {len({x.split()[1] for x in told[0]})} different ones to compare")
    return 1 if different or len(told[0]) != int(count) or len(told[1]) != int(count) else 0


def count(path, work="scroll", lines=25, first=20, last=40):
    lines, first, last = int(lines), int(first), int(last)
    to = f"{WORK}/count.{os.getpid()}"
    said = run(path, work, "chip", last, plugin=f"{WORK}/count.so,out={to},from={first + 1}")
    places = re.search(r"libhwui (\w+)(.*)", said)
    if not places:
        sys.exit(said)
    tables = [(int(places[1], 16), "libhwui", 0x900000, original())]
    tables += [(int(at, 16), os.path.basename(name)[:-3], 0x100000, data(f"{BIONIC}/{os.path.basename(name)}")) for name, at in re.findall(r" (/\S+) (\w+)", places[2])]
    tables = [(base, name, size, sorted((v & ~1, n) for n, v in hooks.names(nt.Elf(d)).items() if v)) for base, name, size, d in tables]
    end = nt.Elf(original()).loads[-1]
    end = end[2] + end[5]
    found = collections.defaultdict(lambda: [0.0] * 10)
    for line in open(to):
        at, *numbers = line.split()
        at = int(at, 16)
        for base, name, size, table in tables:
            if 0 <= at - base < size:
                function = "our functions" if name == "libhwui" and at - base >= end else table[max(bisect.bisect(table, (at - base, "~")) - 1, 0)][1]
                row = found[name, function]
                for k, n in enumerate(numbers):
                    row[k] += int(n) / (last - first)
                break
    os.remove(to)
    cost = lambda row: sum(n * c for n, c in zip(row, COSTS * 2)) / 1e6
    total = [sum(row[k] + row[k + 5] for row in found.values()) for k in range(5)]
    print(f"{os.path.basename(path)}, {work}: {total[0]:.0f} instructions a picture, code {total[1]:.0f} times from the big cache and {total[2]:.0f} from memory, data {total[3]:.0f} and {total[4]:.0f}: "
          f"{sum(map(cost, found.values())):.2f} ms, of that {sum(cost([0] * 5 + row[5:]) for row in found.values()):.2f} in translated NEON code")
    plain = subprocess.run(["llvm-cxxfilt"], input="\n".join(f for _, f in found), capture_output=True, text=True).stdout.split("\n")
    for row, name, function in sorted(((row, name, f) for ((name, _), row), f in zip(found.items(), plain)), key=lambda x: -cost(x[0]))[:lines]:
        print(f"{cost(row) * 1000:6.0f} us {row[0] + row[5]:8.0f} {name:8} {function[:120]}")


if __name__ == "__main__":
    os.makedirs(WORK, exist_ok=True)
    todo = {"prepare": prepare, "library": library, "same": same, "count": count, "run": lambda *a: print(run(*a), end="")}.get((sys.argv[1:] or [""])[0])
    sys.exit(todo(*sys.argv[2:]) if todo else __doc__)
