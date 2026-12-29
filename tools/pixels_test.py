#!/usr/bin/env python3
"""Compare mainline/android/pixels.h with Skia's formulas (src/opts/SkBlitRow_opts.h, SkBlitMask_opts.h, their NEON parts), one byte at a time, on an emulated ARM processor."""
import os, resource, subprocess, sys, tempfile
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEST = r"""
#include <stdio.h>
#include <string.h>
#include "pixels.h"
typedef unsigned char u8;
static uint32_t seed = 7;
static uint32_t rnd() { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static u8 edge() { uint32_t r = rnd() >> 8; return r % 4 == 0 ? 0 : r % 4 == 1 ? 255 : r >> 8; }
static uint32_t pixel() { uint32_t a = edge(), out = a << 24; for (int k = 0; k < 3; k++) out |= (a ? (rnd() >> 8) % (a + 1) : 0) << 8 * k; return out; }
enum { N = 400 };
static uint32_t a[N], b[N], from[N]; static u8 mask[N];
static u8 *B = (u8*)b, *F = (u8*)from;
static int round255(int x, int y) { int p = x * y, q = (p + 128) >> 8; return (p + q + 128) >> 8; }
static void fresh() { for (int i = 0; i < N; i++) a[i] = b[i] = pixel(), from[i] = pixel(), mask[i] = edge(); if (rnd() & 256) for (int i = 0; i < N; i++) mask[i] = i & 32 ? 255 : 0; }
int main() {
    int bad[5] = {}, n = 0;
    for (int round = 0; round < 60000; round++, n++) {
        int len = rnd() % 70, at = rnd() % 9, off = rnd() % 5; uint32_t c = pixel();
        fresh(); fill(a + at, c, len); for (int i = 0; i < len; i++) b[at + i] = c; bad[0] += !!memcmp(a, b, sizeof a);
        fresh(); fill_rect(a + at, c, len, 75 * 4, 4); for (int y = 0; y < 4; y++) for (int i = 0; i < len; i++) b[at + 75 * y + i] = c; bad[1] += !!memcmp(a, b, sizeof a);
        fresh(); if (c >> 24) { color_over(a + at, from + off, len, c); int r = 255 - (c >> 24); r += r >> 7;
            for (int i = 0; i < 4 * len; i++) B[4 * at + i] = (F[4 * off + i] * r + ((c >> 8 * (i & 3) & 255) << 8) + 128) >> 8; bad[2] += !!memcmp(a, b, sizeof a); }
        fresh(); picture_over(a + at, from + off, len); for (int i = 0; i < 4 * len; i++) B[4 * at + i] = F[4 * off + i] + round255(255 - F[4 * (off + i / 4) + 3], B[4 * at + i]); bad[3] += !!memcmp(a, b, sizeof a);
        fresh(); uint32_t argb = round % 3 == 0 ? 0xff000000 : round % 3 == 1 ? rnd() | 0xff000000 : rnd(); int A = argb >> 24, s[4] = {round255(argb >> 16 & 255, A), round255(argb >> 8 & 255, A), round255(argb & 255, A), A};
        color_through_mask(a + at, 75 * 4, mask + off, 73, argb, len, 4);
        for (int y = 0; y < 4; y++) for (int i = 0; i < 4 * len; i++) { int m = mask[off + 73 * y + i / 4], k = i & 3; u8* d = B + 4 * (at + 75 * y) + i;
            *d = argb == 0xff000000 ? (*d * (256 - m) >> 8) + (k == 3 ? m : 0) : (s[k] * (m + 1) >> 8) + (*d * (256 - (A == 255 ? m : A * (m + 1) >> 8)) >> 8); }
        bad[4] += !!memcmp(a, b, sizeof a);
    }
    printf("%d rounds, bad: fill %d, fill_rect %d, color_over %d, picture_over %d, color_through_mask %d\n", n, bad[0], bad[1], bad[2], bad[3], bad[4]);
    return bad[0] || bad[1] || bad[2] || bad[3] || bad[4];
}
"""
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
with tempfile.TemporaryDirectory(prefix="pixels") as t:
    open(f"{t}/t.cc", "w").write(TEST)
    r = f"{PROJECT}/vendor/alpine/sysroot"
    here = subprocess.run(["clang", "-print-resource-dir"], capture_output=True, text=True, check=True).stdout.strip()
    subprocess.run(["clang", "--target=armv7-alpine-linux-musleabihf", f"--sysroot={r}", "-resource-dir", f"{r}/usr/lib/llvm23/lib/clang/23", "-isystem", f"{here}/include", "-fuse-ld=lld", "-static", "-O2", "-mthumb", "-mcpu=cortex-a5",
                    "-mfpu=vfpv3-d16", "-fno-exceptions", "-rtlib=compiler-rt", "-unwindlib=none", "-I", f"{PROJECT}/mainline/android", "-o", f"{t}/t", f"{t}/t.cc"], check=True)
    sys.exit(subprocess.run(["qemu-arm-static", "-cpu", "cortex-a15", f"{t}/t"]).returncode)
