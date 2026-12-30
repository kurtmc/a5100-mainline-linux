// One line of live view, U Y V Y, to red, green, blue, opacity. n is even. Two values fit into one register, red and blue here, and are limited to 0..255 together.
// tools/colour_test.py compares it with the formula for every colour.
#pragma once
#include <stdint.h>

static inline uint32_t colour_pixel(uint32_t y, uint32_t red_blue, int32_t green) {
    uint32_t out;
    int32_t g = int32_t(y) - green;
    __asm__("sadd16 %0, %1, %2\n usat16 %0, #8, %0" : "=r"(out) : "r"(y | y << 16), "r"(red_blue));
    __asm__("usat %0, #8, %0" : "+r"(g));
    return out | uint32_t(g) << 8 | 0xff000000u;
}

static void colour_line(uint32_t* out, const uint32_t* pairs, int n) {
    for (; n > 0; n -= 2, out += 2) {
        uint32_t p = *pairs++;
        int32_t u = int32_t(p & 255) - 128, v = int32_t(p >> 16 & 255) - 128, green = (u * 88 + v * 183) >> 8;
        uint32_t red_blue = (uint32_t(v * 359 >> 8) & 0xffff) | uint32_t(u * 454 >> 8) << 16;
        out[0] = colour_pixel(p >> 8 & 255, red_blue, green);
        out[1] = colour_pixel(p >> 24, red_blue, green);
        if (!(n & 14)) __builtin_prefetch(pairs + 32);
    }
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
