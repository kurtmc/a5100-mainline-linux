#!/usr/bin/env python3
"""Put C++ functions into an Android library in place of its own ones: android_hooks.py IN.so SOURCE.cc... OUT.so

The source says by the names of its functions what they replace: see mainline/android/hwui_cpu.cc. The library must have a .gnu_debugdata section, where Android keeps the names of the local functions."""
import lzma, os, re, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import neon_translate as nt

NDK = os.environ.get("NDK", os.path.expanduser("~/Android/Sdk/ndk/28.2.13676358")) + "/toolchains/llvm/prebuilt/linux-x86_64/bin"
SOURCES = f"{nt.PROJECT}/vendor/android/src/lineage"
FLAGS = ["--target=armv7a-linux-androideabi33", "-mcpu=cortex-a5", "-mfpu=vfpv4-d16", "-mfloat-abi=softfp", "-mthumb", "-O2", "-fpic", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-fno-stack-protector",
         "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-fno-jump-tables", "-fno-threadsafe-statics", "-DSK_BUILD_FOR_ANDROID", "-DNDEBUG", "-mllvm", "-post-RA-scheduler=0", f"-I{SOURCES}/skia", f"-I{SOURCES}/skia/android", f"-I{SOURCES}/skia/include/config", "-Wall", "-Wno-unused-parameter", "-Wno-inconsistent-missing-override"]
# Sources that use hwui's own headers. hwui_headers/ stands in for headers whose real ones want half of Android or don't compile with the C++ library of the NDK.
HWUI = ["-std=c++20", "-DLOG_TAG=\"hwui\"", "-fvisibility=hidden", f"-I{nt.PROJECT}/mainline/android/hwui_headers", *(f"-I{SOURCES}/{x}" for x in (
    "base/libs/hwui", *(f"skia/{y}" for y in ("include/core", "include/private", "include/gpu", "include/effects", "include/utils", "include/android", "include/pathops", "src/core")),
    "native/libs/ui/include", "native/libs/math/include", "native/libs/arect/include", "native/libs/nativebase/include", "native/libs/nativewindow/include")),
    *(f"-I{nt.PROJECT}/vendor/android/src/aosp/{x}/include" for x in ("core/libutils", "core/libcutils", "core/libsystem", "libbase"))]
EXTRA = {"hwui_tree.cc": HWUI, "hwui_ripple.cc": HWUI, "hwui_queue.cc": HWUI}


def names(elf):
    """Name -> address of every function, bit 0 says that it is Thumb. Functions of other libraries have the address of their jump in .plt."""
    d, found = elf.data, {}

    def table(data, off, size, strings):
        for at, value, _, info, _, section in struct.iter_unpack("<IIIBBH", data[off:off + size]):
            if info & 15 == 2 and section:
                found[data[strings + at:data.index(b"\0", strings + at)].decode()] = value

    def sections(data, elf):
        first = struct.unpack_from("<10I", data, elf.shoff + 40 * struct.unpack_from("<H", data, 50)[0])
        for k in range(elf.shnum):
            h = struct.unpack_from("<10I", data, elf.shoff + 40 * k)
            if h[1] in (2, 11):
                table(data, h[4], h[5] - h[5] % 16, struct.unpack_from("<10I", data, elf.shoff + 40 * h[6])[4])
            if data[first[4] + h[0]:].startswith(b".gnu_debugdata\0"):
                inner = lzma.decompress(data[h[4]:h[4] + h[5]])
                sections(inner, nt.Elf(inner))
    sections(d, elf)
    dynamic = elf.dynamic
    for k in range(dynamic.get(2, 0) // 8):
        _, info = struct.unpack_from("<II", d, elf.offset(dynamic[23]) + 8 * k)
        name = elf.offset(dynamic[5]) + struct.unpack_from("<I", d, elf.offset(dynamic[6]) + 16 * (info >> 8))[0]
        found.setdefault(d[name:d.index(b"\0", name)].decode(), elf.plt + 32 + 16 * k)
    return found


def hooked(data, *sources, report=print):
    elf = nt.Elf(data)
    known = names(elf)
    loads = [k for k, h in enumerate(elf.ph) if h[0] == 1]
    writable = elf.ph[loads[-1]]
    variables = writable[2] + writable[5] + 15 & ~15  # behind the variables of the library
    with tempfile.TemporaryDirectory(prefix="hooks") as folder:
        objects = [f"{folder}/{k}.o" for k in range(len(sources))]
        for source, to in zip(sources, objects):
            subprocess.run([f"{NDK}/clang++", *FLAGS, *EXTRA.get(os.path.basename(source), ()), *os.environ.get("HOOK_FLAGS", "").split(), "-c", source, "-o", to], check=True)
        said = [x.split() for x in subprocess.run(["llvm-nm", *objects], capture_output=True, text=True, check=True).stdout.splitlines()]
        missing = sorted({x[1] for x in said if x and x[0] == "U"})
        ours = [x[2] for x in said if len(x) == 3 and re.match("(hook|virtual|calls)__", x[2])]
        base = max(variables + 4096, len(data)) + 0xfff & ~0xfff
        header = 32 * (elf.phnum + 1)
        builtins = f"{nt.PROJECT}/vendor/alpine/sysroot/usr/lib/llvm23/lib/clang/23/lib/armv7-alpine-linux-musleabihf/libclang_rt.builtins-armhf.a"

        def link(moved):
            """Links the functions as if the library was loaded at the address moved."""
            with open(f"{folder}/names.s", "w") as f:
                f.write(".syntax unified\n" + "".join(f".globl {n}\n.type {n}, %function\n.set {n}, 0x{known[n] + moved:x}\n" for n in missing if n in known))
            subprocess.run([f"{NDK}/clang", "--target=armv7a-linux-androideabi33", "-c", f"{folder}/names.s", "-o", f"{folder}/names.o"], check=True)
            with open(f"{folder}/link.ld", "w") as f:
                f.write(f"SECTIONS {{ . = 0x{base + header + moved:x}; .text : {{ *(.text .text.*) *(.rodata .rodata.*) *(.got .got.*) }} . = 0x{variables + moved:x}; .bss (NOLOAD) : {{ *(.bss .bss.*) }} /DISCARD/ : {{ *(.ARM.*) *(.comment) *(.note*) }} }}")
            subprocess.run(["ld.lld", "--pic-veneer", "-T", f"{folder}/link.ld", "-e", "0", "--no-warn-mismatch", "-o", f"{folder}/all.elf", *objects, f"{folder}/names.o", builtins], check=True)
            subprocess.run(["llvm-objcopy", "-O", "binary", "-j", ".text", f"{folder}/all.elf", f"{folder}/all.bin"], check=True)
            with open(f"{folder}/all.bin", "rb") as f:
                return f.read()
        if link(0x10000000) != link(0):
            sys.exit("the code only works at one address")
        sections, places = {}, {}
        for line in subprocess.run(["llvm-readelf", "-SW", f"{folder}/all.elf"], capture_output=True, text=True, check=True).stdout.splitlines():
            m = re.match(r"\s*\[ *\d+\] (\S+)\s+\S+\s+([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) \S+\s+(\S*)", line)
            if m:
                sections[m[1]] = int(m[2], 16), int(m[3], 16), int(m[4], 16)
        if set(sections) - {".text", ".bss", ".symtab", ".shstrtab", ".strtab", ".ARM.attributes"}:
            sys.exit(f"unexpected sections {sections}")
        for line in subprocess.run(["llvm-nm", f"{folder}/all.elf"], capture_output=True, text=True, check=True).stdout.splitlines():
            f = line.split()
            if len(f) == 3:
                places[f[2]] = int(f[0], 16) & ~1
        linked = open(f"{folder}/all.elf", "rb").read()
    va, off, size = sections[".text"]
    assert va == base + header
    out = bytearray(data)
    code = tables = None
    for full in ours:
        kind, name = full.split("__", 1)
        old, new = known[name], places[full]
        if kind == "hook":
            at = old & ~1
            if old & 1:
                out[elf.offset(at):elf.offset(at) + 4] = nt.thumb_branch(at, new)
            else:  # movw ip; movt ip; add ip, ip, pc; bx ip: our functions are in Thumb code
                far = (new | 1) - (at + 16)
                out[elf.offset(at):elf.offset(at) + 16] = struct.pack("<4I", *(op | (far >> k + 12 & 15) << 16 | far >> k & 0xfff for op, k in ((0xe300c000, 0), (0xe340c000, 16))), 0xe08cc00f, 0xe12fff1c)
        elif kind == "virtual":
            if tables is None:
                tables = {}
                for l in elf.loads[2:]:
                    for k, (word,) in enumerate(struct.iter_unpack("<I", data[elf.offset(l[2]):elf.offset(l[2]) + l[4] // 4 * 4])):
                        tables.setdefault(word, []).append(elf.offset(l[2]) + 4 * k)
            words = tables.get(old, [])
            if len(words) != 1:
                sys.exit(f"{len(words)} places in the tables for {name}")
            struct.pack_into("<I", out, words[0], new | 1)
        else:
            if code is None:
                code = nt.Code(elf)
                code.follow(elf.seeds())
            n = 0
            for pc, (thumb, word, _) in code.insns.items():
                if thumb and word is not None and bytes(data[elf.offset(pc):elf.offset(pc) + 4]) == call(pc, old):
                    out[elf.offset(pc):elf.offset(pc) + 4] = nt.thumb_branch(pc, new, link=True)
                    n += 1
            if not n:
                sys.exit(f"nobody calls {name}")
            report(f"{n} calls of {name}")
    end = variables + (sections[".bss"][0] + sections[".bss"][2] - variables if ".bss" in sections else 0)
    headers = [list(h) for h in elf.ph]
    headers[loads[-1]][5] = end - writable[2]
    out = nt.extended(out, headers, base, bytes(header) + linked[off:off + size])
    report(f"{len(ours)} functions replaced, {size} bytes of code, {end - variables} bytes of variables")
    return bytes(out)


def call(at, to):
    """The instruction at the address at that calls the function to: bl for Thumb, blx for ARM, as in .plt."""
    try:
        if to & 1:
            return nt.thumb_branch(at, to & ~1, link=True)
        a, b = struct.unpack("<HH", nt.thumb_branch(at & ~3, to, link=True))
        return struct.pack("<HH", a, b & ~0x1000)
    except ValueError:
        return None


if __name__ == "__main__":
    result = hooked(open(sys.argv[1], "rb").read(), *sys.argv[2:-1])
    with open(sys.argv[-1], "wb") as f:
        f.write(result)
