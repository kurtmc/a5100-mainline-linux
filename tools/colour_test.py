#!/usr/bin/env python3
"""Compare mainline/android/camera/colour.h with the plain formula for all 16.7 million colours, on an emulated ARM processor."""
import os, resource, subprocess, sys, tempfile
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEST = r"""
#include <stdio.h>
#include "colour.h"
static uint32_t clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
int main() {
    static uint32_t in[128], out[256]; unsigned bad = 0, n = 0;
    for (int u = 0; u < 256; u++) for (int v = 0; v < 256; v++) {
        for (int y = 0; y < 256; y += 2) in[y / 2] = u | y << 8 | v << 16 | uint32_t(y + 1) << 24;
        colour_line(out, in, 256);
        for (int y = 0; y < 256; y++, n++) { int a = u - 128, b = v - 128; bad += out[y] != (clamp(y + (b * 359 >> 8)) | clamp(y - (a * 88 + b * 183 >> 8)) << 8 | clamp(y + (a * 454 >> 8)) << 16 | 0xff000000u); }
    }
    printf("%u colours, %u bad\n", n, bad); return bad != 0;
}
"""
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
with tempfile.TemporaryDirectory(prefix="colour") as t:
    open(f"{t}/t.cc", "w").write(TEST)
    r = f"{PROJECT}/vendor/alpine/sysroot"
    here = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True, check=True).stdout.strip()
    subprocess.run(["clang", "--target=armv7-alpine-linux-musleabihf", f"--sysroot={r}", "-resource-dir", f"{r}/usr/lib/llvm23/lib/clang/23", "-isystem", f"{here}/include", "-fuse-ld=lld", "-static", "-O2", "-mthumb", "-mcpu=cortex-a5",
                    "-mfpu=vfpv3-d16", "-fno-exceptions", "-w", "-rtlib=compiler-rt", "-unwindlib=none", "-I", f"{PROJECT}/mainline/android/camera", "-o", f"{t}/t", f"{t}/t.cc"], check=True)
    sys.exit(subprocess.run(["qemu-arm-static", "-cpu", "cortex-a15", f"{t}/t"]).returncode)
