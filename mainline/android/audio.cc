// Two functions of libaudioutils.so for a processor without NEON: each sound goes through them, from the numbers of Android's mixer to 16 bits, and past the measurement of its loudness for the log.
// They took about 20 ms of the camera's processor for each press in the menu. The results are the same as those of Android's functions: tools/audio_test.py
#include <stddef.h>
#include <stdint.h>
#pragma GCC visibility push(hidden)
#pragma STDC FP_CONTRACT OFF
#define NAME(kind, name) __asm__(#kind "__" #name)

void to_int(int16_t* to, const float* from, size_t n) NAME(hook, memcpy_to_i16_from_float);
void to_int(int16_t* to, const float* from, size_t n) {
    for (; n; n--) {  // 31 bits behind the point, cut off, and numbers that are too large become the largest. Then to the nearest with 15, and a half goes away from 0
        float v = *from++;
        __asm__("vcvt.s32.f32 %0, %0, #31" : "+t"(v));
        int32_t bits;
        __asm__("vmov %0, %1" : "=r"(bits) : "t"(v));
        *to++ = __builtin_arm_qadd(bits, 0x8000 + (bits >> 31)) >> 16;
    }
}

// Four sums side by side, as Android's function has them, so that the roundings are the same
template <typename T>
static inline float squares(const T* p, size_t n) {
    float sum = 0, a = 0, b = 0, c = 0, d = 0;
    for (; ((uintptr_t)p & (sizeof(T) == 2 ? 7 : 15)) && n; n--, p++) sum += (float)*p * (float)*p;
    for (; n >= 4; n -= 4, p += 4) {
        float x = p[0], y = p[1], z = p[2], w = p[3];
        a += x * x, b += y * y, c += z * z, d += w * w;
    }
    for (sum += (a + c) + (b + d); n; n--, p++) sum += (float)*p * (float)*p;
    return sum;
}

float energy(const void* samples, uint32_t format, size_t n) NAME(hook, audio_utils_compute_energy_mono);
float energy(const void* samples, uint32_t format, size_t n) {
    const uint8_t* p = (const uint8_t*)samples;
    float sum = 0;
    switch (format) {  // audio_format_t
    case 1: return squares((const int16_t*)samples, n) * (1.0f / (1 << 30));
    case 3: return squares((const int32_t*)samples, n) * (1.0f / (1ll << 62));
    case 4: return squares((const int32_t*)samples, n) * (1.0f / (1ll << 46));
    case 5: return squares((const float*)samples, n);
    case 2:
        for (; n; n--, p++) sum += ((*p - 128) * (1.0f / 128)) * ((*p - 128) * (1.0f / 128));
        return sum;
    case 6:
        for (; n; n--, p += 3) {
            float v = (int)((uint32_t)p[0] << 8 | p[1] << 16 | (uint32_t)p[2] << 24) * (1.0f / (1u << 31));
            sum += v * v;
        }
        return sum;
    }
    return 0;  // Android's function stops the program here
}
