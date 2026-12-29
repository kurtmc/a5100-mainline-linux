// The five functions in which Skia spends most of its time, for a Cortex-A5 without NEON. Pixels are red, green, blue, opacity from the lowest byte up, with the colours already multiplied by the opacity.
// Two bytes are worked on at once, in the halves of a register. The results are the same as those of Skia's NEON code: tools/pixels_test.py
#pragma once
#include <stddef.h>
#include <stdint.h>

static const uint32_t PAIR = 0x00ff00ff;

static inline __attribute__((always_inline)) void fill(uint32_t* to, uint32_t color, int n) {
    register uint32_t a __asm__("r2") = color, b __asm__("r3") = color, c __asm__("r4") = color, d __asm__("r5") = color, e __asm__("r6") = color, f __asm__("r8") = color, g __asm__("r10") = color, h __asm__("r12") = color;
    for (; n >= 16; n -= 16)
        __asm__("stmia %0!, {%1, %2, %3, %4, %5, %6, %7, %8}\n stmia %0!, {%1, %2, %3, %4, %5, %6, %7, %8}" : "+r"(to) : "r"(a), "r"(b), "r"(c), "r"(d), "r"(e), "r"(f), "r"(g), "r"(h) : "memory");
    for (; n >= 4; n -= 4) __asm__("stmia %0!, {%1, %2, %3, %4}" : "+r"(to) : "r"(a), "r"(b), "r"(c), "r"(d) : "memory");
    for (; n > 0; n--) *to++ = color;
}

static inline void fill_rect(uint32_t* to, uint32_t color, int width, size_t pitch, int height) {
    for (; height > 0; height--, to = (uint32_t*)((char*)to + pitch)) fill(to, color, width);
}

// The color over every pixel
static inline void color_over(uint32_t* to, const uint32_t* from, int n, uint32_t color) {
    uint32_t rest = 255 - (color >> 24);
    rest = (rest + (rest >> 7)) & 255;
    const uint32_t low = ((color & PAIR) << 8) + 0x00800080, high = (color & ~PAIR) + 0x00800080;
    for (; n > 0; n--) {
        uint32_t p = *from++;
        *to++ = (((p & PAIR) * rest + low) >> 8 & PAIR) | (((p >> 8 & PAIR) * rest + high) & ~PAIR);
    }
}

// A picture with its own opacity over another
static inline void picture_over(uint32_t* to, const uint32_t* from, int n) {
    for (; n > 0; n--, to++) {
        uint32_t p = *from++, rest = 255 - (p >> 24);
        if (!rest) {
            *to = p;
        } else if (p) {
            uint32_t q = *to, low = (q & PAIR) * rest + 0x00800080, high = (q >> 8 & PAIR) * rest + 0x00800080;
            low = (low + (low >> 8 & PAIR)) >> 8 & PAIR;
            high = (high + (high >> 8 & PAIR)) & ~PAIR;
            *to = p + (low | high);
        }
    }
}

static inline uint32_t scaled(uint32_t p, uint32_t by) { return ((p & PAIR) * by >> 8 & PAIR) | ((p >> 8 & PAIR) * by & ~PAIR); }

static inline uint32_t multiplied(uint32_t argb) {
    uint32_t a = argb >> 24, out = a << 24;
    for (int k = 0; k < 3; k++) {
        uint32_t v = (argb >> 8 * k & 255) * a + 128;
        out |= ((v + (v >> 8)) >> 8) << 8 * (2 - k);
    }
    return out;
}

// One color through a mask with 8 bits a pixel: text and round corners. The color is not multiplied yet, and has blue in the lowest byte.
static inline void color_through_mask(uint32_t* to, size_t pitch, const uint8_t* mask, size_t mask_pitch, uint32_t argb, int width, int height) {
    const uint32_t color = multiplied(argb), alpha = argb >> 24;
    const bool black = argb == 0xff000000;
    for (; height > 0; height--, to = (uint32_t*)((char*)to + pitch), mask += mask_pitch) {
        for (int x = 0; x < width;) {
            if (!((uintptr_t)(mask + x) & 3) && x + 4 <= width) {
                uint32_t four = *(const uint32_t __attribute__((may_alias))*)(mask + x);
                if (!four) {
                    x += 4;
                    continue;
                }
                if (four == 0xffffffff && alpha == 255) {
                    to[x] = to[x + 1] = to[x + 2] = to[x + 3] = color;
                    x += 4;
                    continue;
                }
            }
            uint32_t m = mask[x];
            if (m) {
                if (black) to[x] = scaled(to[x], 256 - m) + (m << 24);
                else to[x] = scaled(color, m + 1) + scaled(to[x], 256 - (alpha == 255 ? m : alpha * (m + 1) >> 8));
            }
            x++;
        }
    }
}
