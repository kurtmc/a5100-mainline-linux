#!/usr/bin/env python3
"""Does a changed library answer as the original does, bit by bit? library_test.py ROOT BEFORE AFTER [LIBRARY ..]

Runs library_answers.c in an Android in ROOT, with libz, libpng, libcrypto and libm (or the ones named: also libopus, libharfbuzz_ng and libaudioprocessing), and compares what it prints with the files of the folder BEFORE and with those of AFTER. In both have to be the libraries,
all that they need, and linker. BEFORE holds Android's own ones, which run on a processor with NEON. ROOT is the one that tools/hwui_bench makes: it has
the program bench/start, which gives a thread the page where the translation keeps the upper registers."""
import os, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import android_hooks, neon_translate as nt

RUNTIME = "/apex/com.android.runtime"
WHERE = {**{l: f"{RUNTIME}/lib/bionic/{l}" for l in ("libm.so", "libc.so", "libdl.so", "libdl_android.so")}, "linker": f"{RUNTIME}/bin/linker",
         **{l: f"/apex/com.android.i18n/lib/{l}" for l in ("libicu.so", "libicuuc.so", "libicui18n.so")}}


def run(root, program, arguments, folder, neon):
    """With all files of the folder. neon: on a processor that has it, else bench/start does what our kernel does for the instructions that are missing."""
    with open(f"{folder}/linker", "rb") as f:
        debuggerd = android_hooks.names(nt.Elf(f.read()))["__dl_debuggerd_init"]
    command = ["bwrap", "--unshare-pid", "--ro-bind", root, "/", "--ro-bind", f"{root}/system/apex", "/apex", "--dev", "/dev", "--proc", "/proc", "--ro-bind", "/usr", "/usr", "--symlink", "usr/lib", "/lib", "--symlink", "usr/lib64", "/lib64",
               "--ro-bind", os.path.realpath(f"{nt.PROJECT}/build/qemu-arm"), "/dev/qemu", "--ro-bind", program, "/bench/hwui_bench"]
    for l in os.listdir(folder):
        command += ["--ro-bind", os.path.abspath(f"{folder}/{l}"), WHERE.get(l, f"/system/lib/{l}")]
    command += ["--setenv", "LD_LIBRARY_PATH", "/system/lib:/apex/com.android.runtime/lib/bionic", "--setenv", "ANDROID_ROOT", "/system", "--unsetenv", "LD_PRELOAD", "--setenv", "DEBUGGERD", f"{debuggerd:x}",
                "/dev/qemu", "-cpu", "cortex-a15" if neon else "cortex-a15,neon=off,vfp-d32=off", "/bench/start", "/apex/com.android.runtime/bin/linker", "/bench/hwui_bench", *arguments]
    r = subprocess.run(command, capture_output=True, text=True)
    return r.stdout.splitlines() + ([f"exit {r.returncode} {r.stderr[-300:]}"] if r.returncode else [])


def main():
    root, before, after = os.path.realpath(sys.argv[1]), *sys.argv[2:4]
    libraries, bad = sys.argv[4:] or ["libz.so", "libpng.so", "libcrypto.so", "libm.so"], 0
    with tempfile.TemporaryDirectory(prefix="library") as t:
        subprocess.run([f"{android_hooks.NDK}/clang", "--target=armv7a-linux-androideabi33", "-O1", "-fno-builtin", "-mfpu=vfpv3-d16", "-w", "-o", f"{t}/answers", f"{nt.PROJECT}/tools/library_answers.c", "-ldl"], check=True)
        for l in libraries:
            old, new = (run(root, f"{t}/answers", [l], folder, folder == before) for folder in (before, after))
            wrong = [f"{a}   {b}" for a, b in zip(old, new) if a != b or a[:3] == "NOT" or " NOT " in a]
            good = old[-1:] == new[-1:] == ["end"] and len(old) == len(new) and not wrong
            bad += not good
            print(f"{l}: {len(old) - 1} answers, {'all the same' if good else 'NOT GOOD'}")
            print("\n".join(wrong[:12] if wrong else [] if good else old[-2:] + new[-2:]), end="" if good else "\n")
    return bad


if __name__ == "__main__":
    sys.exit(main())
