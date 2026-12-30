// Skia's arithmetic with 4x4 matrices for a processor without NEON.
//
// In libhwui.so these functions are NEON code. tools/neon_translate.py translates that instruction by instruction, which is right but slow: scrolling through Settings spent 4.5 ms of each picture in
// the first four functions here, and the others came next. They give the same results as the originals, except that a
// zero can be -0 instead of 0, and that numbers below 1.2e-38 are not taken for 0 (tools/hwui_matrix_test.sh compares them).
// tools/android_hooks.py puts them into the library. The names say what they replace, see hwui_cpu.cc.
#include "include/core/SkM44.h"
#include "include/core/SkPath.h"
#include "include/private/SkVx.h"
#include "src/core/SkMatrixPriv.h"
#include "src/core/SkMatrixInvert.h"
#include "src/core/SkPathPriv.h"
#define private public
#define protected public
#include "src/core/SkDevice.h"
#undef private
#undef protected

#pragma STDC FP_CONTRACT OFF  // NEON's vmla rounds twice

using sk4f = skvx::Vec<4, float>;
using sk2f = skvx::Vec<2, float>;

// The numbers are in columns: x' = m[0] x + m[4] y + m[8] z + m[12] w
static inline const uint32_t* bits(const float* m) { return reinterpret_cast<const uint32_t*>(m); }
static constexpr uint32_t ONE = 0x3f800000;

// Only x and y change, and they do not depend on z. That is so for nearly everything in a window. A zero has to be +0.
static inline bool flat(const float* m) {
    const uint32_t* b = bits(m);
    return !(b[2] | b[3] | b[6] | b[7] | b[8] | b[9] | b[11] | b[14] | (b[10] ^ ONE) | (b[15] ^ ONE));
}

// Is the sum of numbers one of them too, neither infinite nor NaN? The short ways leave out products with 0, which are NaN for those.
static inline bool finite(float sum) { return sum - sum == 0; }

extern "C" SkM44* hook___ZN5SkM449setConcatERKS_S1_(float* to, const float* a, const float* b) {
    if (flat(a) && flat(b)) {
        float a0 = a[0], a1 = a[1], a4 = a[4], a5 = a[5];
        float b0 = b[0], b1 = b[1], b4 = b[4], b5 = b[5], x = b[12], y = b[13];
        // The zero is what the other two columns add. It makes +0 of -0.
        float m0 = a0 * b0 + (a4 * b1 + 0.f), m1 = a1 * b0 + (a5 * b1 + 0.f);
        float m4 = a0 * b4 + (a4 * b5 + 0.f), m5 = a1 * b4 + (a5 * b5 + 0.f);
        float m12 = a0 * x + (a4 * y + (0.f + a[12])), m13 = a1 * x + (a5 * y + (0.f + a[13]));
        if (__builtin_expect(finite(m0 + m1 + m4 + m5 + m12 + m13), true)) {
            to[0] = m0; to[1] = m1; to[2] = 0; to[3] = 0;
            to[4] = m4; to[5] = m5; to[6] = 0; to[7] = 0;
            to[8] = 0; to[9] = 0; to[10] = 1; to[11] = 0;
            to[12] = m12; to[13] = m13; to[14] = 0; to[15] = 1;
            return reinterpret_cast<SkM44*>(to);
        }
    }
    float m[16];
    for (int row = 0; row < 4; row++) {
        float c0 = a[row], c1 = a[row + 4], c2 = a[row + 8], c3 = a[row + 12];
        for (int k = 0; k < 16; k += 4) m[k + row] = c0 * b[k] + (c1 * b[k + 1] + (c2 * b[k + 2] + c3 * b[k + 3]));
    }
    memcpy(to, m, sizeof(m));
    return reinterpret_cast<SkM44*>(to);
}

extern "C" SkM44* hook___ZN5SkM4412preTranslateEfff(float* m, float x, float y, float z) {
    for (int row = 0; row < 4; row++) m[12 + row] = m[row] * x + (m[4 + row] * y + (m[8 + row] * z + m[12 + row]));
    return reinterpret_cast<SkM44*>(m);
}

static inline float least(float a, float b) { return b < a ? b : a; }
static inline float most(float a, float b) { return b > a ? b : a; }
static inline void sort(float& a, float& b) {
    if (a <= b) return;
    float c = a;
    a = b, b = c;
    if (a != a || b != b) a = b = SK_ScalarNaN;  // as NEON's least and most
}

// As in SkM44.cpp. Nothing on the screen needs these two often.
static __attribute__((noinline)) void map_rect_affine(SkRect* to, const SkRect& src, const float* mat) {
    const sk4f flip{1.f, 1.f, -1.f, -1.f};
    sk4f c0 = skvx::shuffle<0, 1, 0, 1>(sk2f::Load(mat + 0)) * flip, c1 = skvx::shuffle<0, 1, 0, 1>(sk2f::Load(mat + 4)) * flip, c3 = skvx::shuffle<0, 1, 0, 1>(sk2f::Load(mat + 12));
    sk4f all = c3 + flip * min(min(c0 * src.fLeft + c1 * src.fTop, c0 * src.fRight + c1 * src.fTop), min(c0 * src.fLeft + c1 * src.fBottom, c0 * src.fRight + c1 * src.fBottom));
    all.store(to);
}

static __attribute__((noinline)) void map_rect_perspective(SkRect* to, const SkRect& src, const float* mat) {
    sk4f c0 = sk4f::Load(mat + 0), c1 = sk4f::Load(mat + 4), c3 = sk4f::Load(mat + 12);
    sk4f tl = c0 * src.fLeft + c1 * src.fTop + c3, tr = c0 * src.fRight + c1 * src.fTop + c3;
    sk4f bl = c0 * src.fLeft + c1 * src.fBottom + c3, br = c0 * src.fRight + c1 * src.fBottom + c3;
    const sk4f flip{1.f, 1.f, -1.f, -1.f};
    auto project = [&flip](const sk4f& p0, const sk4f& p1, const sk4f& p2) {
        float w0 = p0[3];
        if (w0 >= SkPathPriv::kW0PlaneDistance) return flip * skvx::shuffle<0, 1, 0, 1>(p0) / w0;
        auto clip = [&](const sk4f& p) {
            float w = p[3];
            if (!(w >= SkPathPriv::kW0PlaneDistance)) return sk4f(SK_ScalarInfinity);  // also if w is NaN
            float t = (SkPathPriv::kW0PlaneDistance - w0) / (w - w0);
            sk2f c = (t * skvx::shuffle<0, 1>(p) + (1.f - t) * skvx::shuffle<0, 1>(p0)) / SkPathPriv::kW0PlaneDistance;
            return flip * skvx::shuffle<0, 1, 0, 1>(c);
        };
        return min(clip(p1), clip(p2));
    };
    sk4f all = flip * min(min(project(tl, tr, bl), project(tr, br, tl)), min(project(br, bl, tr), project(bl, tl, br)));
    all.store(to);
}

extern "C" void hook___ZN12SkMatrixPriv7MapRectERK5SkM44RK6SkRect(SkRect* to, const float* m, const SkRect& src) {
    if ((bits(m)[3] | bits(m)[7] | bits(m)[11]) << 1 | (bits(m)[15] ^ ONE)) return map_rect_perspective(to, src, m);
    // The least sum of two rounded products is the sum of the least ones, because rounding keeps the order
    float l = src.fLeft, t = src.fTop, r = src.fRight, b = src.fBottom;
    float xl = m[0] * l, xr = m[0] * r, xt = m[4] * t, xb = m[4] * b;
    float yl = m[1] * l, yr = m[1] * r, yt = m[5] * t, yb = m[5] * b;
    if (__builtin_expect(!finite(xl + xr + xt + xb + yl + yr + yt + yb), false)) return map_rect_affine(to, src, m);
    float x = m[12], y = m[13];
    float left = x + (least(xl, xr) + least(xt, xb)), top = y + (least(yl, yr) + least(yt, yb));
    float right = x + (most(xl, xr) + most(xt, xb)), bottom = y + (most(yl, yr) + most(yt, yb));
    to->setLTRB(left, top, right, bottom);
}

extern "C" bool hook___ZNK8SkMatrix7mapRectEP6SkRectRKS0_22SkApplyPerspectiveClip(const SkMatrix* m, SkRect* to, const SkRect& src, SkApplyPerspectiveClip clip) {
    if (m->isScaleTranslate()) {
        float l = src.fLeft, t = src.fTop, r = src.fRight, b = src.fBottom, x = m->getTranslateX(), y = m->getTranslateY();
        if (!m->isTranslate()) {
            float sx = m->getScaleX(), sy = m->getScaleY();
            l *= sx, r *= sx, t *= sy, b *= sy;
        }
        l += x, r += x, t += y, b += y;
        sort(l, r);
        sort(t, b);
        to->setLTRB(l, t, r, b);
        return true;
    }
    if (clip == SkApplyPerspectiveClip::kYes && m->hasPerspective()) {
        SkPath path;
        path.addRect(src);
        path.transform(*m);
        *to = path.getBounds();
        return false;
    }
    SkPoint quad[4];
    src.toQuad(quad);
    m->mapPoints(quad, quad, 4);
    to->setBoundsNoCheck(quad, 4);
    return m->rectStaysRect();
}

// Nearly everything in a window is only moved. Of numbers that are not finite the original makes a matrix that cannot be inverted.
extern "C" float calls___Z17SkInvert4x4MatrixPKfPf(const float* m, float* to) {
    if (!to || !flat(m) || (bits(m)[0] ^ ONE) | bits(m)[1] | bits(m)[4] | (bits(m)[5] ^ ONE) || !finite(m[12] + m[13])) return SkInvert4x4Matrix(m, to);
    float x = 0.f - m[12], y = 0.f - m[13];
    for (int k = 0; k < 16; k++) to[k] = k % 5 ? 0.f : 1.f;
    to[12] = x; to[13] = y;
    return 1;
}

extern "C" bool hook___ZN6SkRect9intersectERKS_(SkRect* a, const SkRect& b) {
    float l = most(b.fLeft, a->fLeft), t = most(b.fTop, a->fTop), r = least(b.fRight, a->fRight), e = least(b.fBottom, a->fBottom);
    if (!(l < r && t < e)) return false;
    a->setLTRB(l, t, r, e);
    return true;
}

static inline uint32_t byte(float part) {
    float x = part * 255.f + .5f;
    return x >= 255.f ? 255 : x > 0 ? (uint32_t)x : 0;
}

extern "C" uint32_t hook___ZNK8SkRGBA4fIL11SkAlphaType3EE12toBytes_RGBAEv(const float* c) { return byte(c[0]) | byte(c[1]) << 8 | byte(c[2]) << 16 | byte(c[3]) << 24; }
extern "C" uint32_t hook___ZNK8SkRGBA4fIL11SkAlphaType3EE9toSkColorEv(const float* c) { return byte(c[2]) | byte(c[1]) << 8 | byte(c[0]) << 16 | byte(c[3]) << 24; }

extern "C" void hook___ZN12SkBaseDevice12setGlobalCTMERK5SkM44(SkBaseDevice* d, const SkM44& ctm) {
    float *to = reinterpret_cast<float*>(&d->fLocalToDevice), *own = reinterpret_cast<float*>(&d->fGlobalToDevice);
    memcpy(to, &ctm, sizeof(ctm));
    if (!flat(to)) d->fLocalToDevice.normalizePerspective();
    if (!flat(to) || !flat(own) || (bits(own)[0] ^ ONE) | bits(own)[1] | bits(own)[4] | (bits(own)[5] ^ ONE) | bits(own)[12] | bits(own)[13]) hook___ZN5SkM449setConcatERKS_S1_(to, own, to);
    d->fLocalToDevice33 = d->fLocalToDevice.asM33();
}
