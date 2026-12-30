// One line of live view, U Y V Y, to red, green, blue, opacity. n is even.
// Two values fit into one register, and there they are added and limited to 0..255 together: the two pixels of a pair, which have the same colour. The tables have what that colour adds to them.
// tools/colour_test.py compares it with the formula for every colour. Green is rounded in the tables, so it can be 1 off.
#pragma once
#include <stdint.h>

static struct colour_tables {
    struct { uint32_t add, green; } u[256], v[256];  // add: to blue for u, to red for v. green: takes away
    colour_tables() {
        for (int i = 0; i < 256; i++) {
            u[i] = {twice((i - 128) * 454 >> 8), twice(((i - 128) * 88 + 128) >> 8)};
            v[i] = {twice((i - 128) * 359 >> 8), twice(((i - 128) * 183 + 128) >> 8)};
        }
    }
    static uint32_t twice(int n) { return (uint32_t(n) & 0xffff) | uint32_t(n) << 16; }
} colours;

static inline void colour_pair(uint32_t* out, uint32_t p, const colour_tables& t) {
    const auto &u = t.u[p & 255], &v = t.v[p >> 16 & 255];
    uint32_t red, green, blue;
    __asm__("uxtb16 %1, %3, ror #8\n sadd16 %0, %1, %4\n sadd16 %2, %1, %5\n ssub16 %1, %1, %6\n ssub16 %1, %1, %7\n usat16 %0, #8, %0\n usat16 %1, #8, %1\n usat16 %2, #8, %2"
            : "=&r"(red), "=&r"(green), "=&r"(blue) : "r"(p), "r"(v.add), "r"(u.add), "r"(u.green), "r"(v.green));
    red |= green << 8;
    blue |= 0xff00ff00u;
    out[0] = (red & 0xffff) | blue << 16;
    out[1] = red >> 16 | (blue & 0xffff0000u);
}

static void colour_line(uint32_t* out, const uint32_t* pairs, int n) {
    const colour_tables& t = colours;
    for (; n >= 16; n -= 16, out += 16, pairs += 8) {  // a line of the cache
        __builtin_prefetch(pairs + 32);
#pragma clang loop unroll(full)
        for (int i = 0; i < 8; i++) colour_pair(out + 2 * i, pairs[i], t);
    }
    for (; n > 0; n -= 2, out += 2) colour_pair(out, *pairs++, t);
}

// Two neighbours in one register: is twice - a - b further from 0 than the limit? middle holds the limit for both, most twice as much. 0 in a half: no.
static inline uint32_t peak_beyond(uint32_t twice, uint32_t a, uint32_t b, uint32_t middle, uint32_t most) {
    uint32_t s;
    __asm__("ssub16 %0, %1, %2\n ssub16 %0, %0, %3\n sadd16 %0, %0, %4\n uqsub16 %0, %0, %5" : "=&r"(s) : "r"(twice), "r"(a), "r"(b), "r"(middle), "r"(most));
    return s;
}

// Focus peaking. Paints the points of a line that differ from the average of their neighbours, at the sides or above and below, by more than half the limit. Only sharp edges do.
// row: the same line as for colour_line(), with a line of "width" points above and below it.
static void peak_line(uint32_t* out, const uint32_t* row, int width, int n, uint32_t limit, uint32_t colour) {
    const uint32_t middle = limit | limit << 16, most = middle * 2, *above = row - width / 2, *below = row + width / 2;
    uint32_t before = row[0] >> 8 & 0xff;  // the point to the left
    for (int i = 0; i < n / 2; i++, out += 2) {
        uint32_t here = row[i] >> 8 & 0xff00ff, next = i + 1 < n / 2 ? row[i + 1] >> 8 & 0xff : here >> 16, twice = here * 2;
        uint32_t found = peak_beyond(twice, before | here << 16, here >> 16 | next << 16, middle, most) | peak_beyond(twice, above[i] >> 8 & 0xff00ff, below[i] >> 8 & 0xff00ff, middle, most);
        before = here >> 16;
        if (!found) continue;
        if (found & 0xffff) out[0] = colour;
        if (found >> 16) out[1] = colour;
    }
}

// Zebra: dark stripes over the points of a line that are at least as bright as the limit, 1 to 255. y: the number of the line, for stripes that lean. The two values of the brightness in a pair are compared at once,
// and the bytes of its colour with 255, so nothing is left of them.
static void zebra_line(uint32_t* out, const uint32_t* pairs, int n, uint32_t limit, int y) {
    const uint32_t below = (limit - 1) << 8 | (limit - 1) << 24 | 0x00ff00ff;
    for (int x = y; n > 0; n -= 2, out += 2, x += 2) {
        uint32_t found;
        __asm__("uqsub8 %0, %1, %2" : "=r"(found) : "r"(*pairs++), "r"(below));
        if (!found || x & 8) continue;
        if (found & 0xff00) out[0] = 0xff202020u;
        if (found >> 24) out[1] = 0xff202020u;
    }
}
