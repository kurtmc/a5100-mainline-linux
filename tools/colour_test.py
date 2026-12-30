#!/usr/bin/env python3
"""Compare mainline/android/camera/colour.h with the plain formulas on an emulated ARM processor: all 16.7 million colours, and the points that focus peaking and the zebra mark in random pictures."""
import os, resource, subprocess, sys, tempfile
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEST = r"""
#include <stdio.h>
#include "colour.h"
static uint32_t clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
int main() {
    static uint32_t in[128], out[256]; unsigned bad = 0, n = 0, near = 0; double off = 0, before = 0;
    for (int u = 0; u < 256; u++) for (int v = 0; v < 256; v++) {
        for (int y = 0; y < 256; y += 2) in[y / 2] = u | y << 8 | v << 16 | uint32_t(y + 1) << 24;
        colour_line(out, in, 256);
        for (int y = 0; y < 256; y++, n++) {
            int a = u - 128, b = v - 128, green = clamp(y - (a * 88 + b * 183 >> 8)), is = out[y] >> 8 & 255; double exact = y - (a * 88 + b * 183) / 256.;
            bad += (out[y] | 0xff00) != (clamp(y + (b * 359 >> 8)) | 0xff00 | clamp(y + (a * 454 >> 8)) << 16 | 0xff000000u) || is > green + 1 || is < green - 1; near += is != green;
            if (exact >= 0 && exact <= 255) off += is - exact, before += green - exact;
        }
    }
    printf("%u colours, %u bad, green is 1 off in %u, and on average %.3f brighter than the exact value (%.3f with one rounding at the end)\n", n, bad, near, off / n, before / n);
    static uint8_t p[34][64 * 2]; static uint32_t line[64]; unsigned marked = 0, points = 0, seed = 1, wrong = 0;
    for (int round = 0; round < 2000; round++) {
        int range = 1 + round % 256, limit = round % 7 ? 1 + round % 127 : 127;
        for (auto& r : p) for (auto& b : r) b = 255 - (seed = seed * 1103515245 + 12345, seed >> 16 & 255) * range / 256;
        for (int y = 1; y < 33; y++) {
            for (auto& o : line) o = 7;
            peak_line(line, (const uint32_t*)p[y], 64, 64, limit, 9);
            for (int x = 0; x < 64; x++, points++) {
                auto at = [&](int i, int j) { return p[y + j][(x + i < 0 ? 0 : x + i > 63 ? 63 : x + i) * 2 + 1]; };
                int a = 2 * at(0, 0) - at(-1, 0) - at(1, 0), b = 2 * at(0, 0) - at(0, -1) - at(0, 1); bool is = a > limit || a < -limit || b > limit || b < -limit;
                marked += is; wrong += line[x] != (is ? 9u : 7u);
            }
        }
    }
    printf("%u points, %u marked, %u wrong\n", points, marked, wrong);
    unsigned striped = 0, worse = 0;
    for (int limit = 1; limit < 256; limit++) for (int y = 0; y < 32; y++) {
        for (auto& b : p[0]) b = seed = seed * 1103515245 + 12345, seed >> 16;
        for (auto& o : line) o = 7;
        zebra_line(line, (const uint32_t*)p[0], 64, limit, y);
        for (int x = 0; x < 64; x++) { bool is = p[0][x * 2 + 1] >= limit && !((x & ~1) + y & 8); striped += is; worse += line[x] != (is ? 0xff202020u : 7u); }
    }
    printf("zebra: %u points with stripes, %u wrong\n", striped, worse); return bad || wrong || worse;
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
