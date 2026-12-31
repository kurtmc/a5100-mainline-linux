// Three functions of libjpeg.so for a processor without NEON. tools/android_jpeg.py puts them in there and lets the library take the rest in C, too, see there.
//
// These are libjpeg-turbo's own calculations in C (jcdctmgr.c, jfdctint.c and jdsample.c of version 2.1.0: this software is based in part on the work of the Independent JPEG Group), with the same results to the last bit.
// In Android's library the compiler has made NEON code of just these loops.
#include <stdint.h>
#pragma GCC visibility push(hidden)
#define NAME(kind, name) __asm__(#kind "__" #name)

// The coefficients of a block divided by the steps of the table. The division is a multiplication: the table has the factor, what to add before, and how far to shift
void quantize(int16_t* out, const uint16_t* table, const int16_t* in) NAME(hook, quantize);
void quantize(int16_t* out, const uint16_t* table, const int16_t* in) {
    for (int k = 0; k < 64; k++) {
        int v = in[k], sign = v >> 31;
        uint32_t product = (uint32_t)(uint16_t)((v ^ sign) - sign + table[k + 64]) * table[k];
        out[k] = ((int)(product >> (table[k + 192] + 16)) ^ sign) - sign;
    }
}

// A row (STEP 1) or a column (STEP 8) of the cosine transform, after Loeffler, Ligtenberg and Moschytz. The factors have 13 bits behind the point
template <int STEP>
static inline __attribute__((always_inline)) void transform(int16_t* p) {
    enum { SHIFT = STEP == 1 ? 11 : 15, HALF = 1 << (SHIFT - 1) };
    int t0 = p[0] + p[7 * STEP], t7 = p[0] - p[7 * STEP], t1 = p[STEP] + p[6 * STEP], t6 = p[STEP] - p[6 * STEP];
    int t2 = p[2 * STEP] + p[5 * STEP], t5 = p[2 * STEP] - p[5 * STEP], t3 = p[3 * STEP] + p[4 * STEP], t4 = p[3 * STEP] - p[4 * STEP];
    int t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
    p[0] = STEP == 1 ? (t10 + t11) * 4 : (t10 + t11 + 2) >> 2;
    p[4 * STEP] = STEP == 1 ? (t10 - t11) * 4 : (t10 - t11 + 2) >> 2;
    int z = (t12 + t13) * 4433 + HALF;
    p[2 * STEP] = (z + t13 * 6270) >> SHIFT;
    p[6 * STEP] = (z - t12 * 15137) >> SHIFT;
    int z5 = (t4 + t6 + t5 + t7) * 9633 + HALF, z1 = (t4 + t7) * -7373, z2 = (t5 + t6) * -20995, z3 = (t4 + t6) * -16069 + z5, z4 = (t5 + t7) * -3196 + z5;
    p[7 * STEP] = (t4 * 2446 + z1 + z3) >> SHIFT;
    p[5 * STEP] = (t5 * 16819 + z2 + z4) >> SHIFT;
    p[3 * STEP] = (t6 * 25172 + z2 + z3) >> SHIFT;
    p[STEP] = (t7 * 12299 + z1 + z4) >> SHIFT;
}

void fdct_islow(int16_t* block) NAME(hook, jpeg_fdct_islow);
void fdct_islow(int16_t* block) {
    for (int k = 0; k < 8; k++) transform<1>(block + 8 * k);
    for (int k = 0; k < 8; k++) transform<8>(block + k);
}

// Twice as many points in a line of colour: three quarters of the nearer one and one of the farther. The two numbers are jpeg_decompress_struct.max_v_samp_factor and jpeg_component_info.downsampled_width
void h2v1_fancy(const char* picture, const char* component, uint8_t** in, uint8_t*** out) NAME(hook, h2v1_fancy_upsample);
void h2v1_fancy(const char* picture, const char* component, uint8_t** in, uint8_t*** out) {
    int lines = *(const int*)(picture + 312), width = *(const int*)(component + 40);
    for (int y = 0; y < lines; y++) {
        const uint8_t* from = in[y];
        uint8_t* to = (*out)[y];
        int before = from[0], v = before, after = from[1];
        *to++ = v;
        *to++ = (3 * v + after + 2) >> 2;
        for (int x = 1; x < width - 1; x++) {
            before = v, v = after, after = from[x + 1];
            *to++ = (3 * v + before + 1) >> 2;
            *to++ = (3 * v + after + 2) >> 2;
        }
        *to++ = (3 * after + v + 1) >> 2;
        *to++ = after;
    }
}
