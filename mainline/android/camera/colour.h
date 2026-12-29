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
