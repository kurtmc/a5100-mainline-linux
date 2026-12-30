// Pictures that Android's apps draw with the processor, in the libhwui.so for the graphics chip: icons, the camera app's menus, the screen that stands while an app starts.
//
// Skia, the drawing library in there, has NEON code for that, and a translation of NEON code costs up to 4000 instructions for each point of a picture (measured: 280 million for the icon of one app).
// Its general part is a chain of small stages: read, shade, mix, write. Skia's source has them for processors without NEON too, one point at a time. These take the places of the others in Skia's two tables.
// They calculate with real numbers where the NEON code uses 16 bits, so a colour can differ by 1 or 2 of 255. The other functions here give the same as Skia's: see pixels.h.
// tools/android_hooks.py puts this file into libhwui.so, tools/hwui_pixels_test.py compares it with the original.
#pragma clang diagnostic ignored "-Wunused-function"
#include "pixels.h"
#include "skia_cpu.h"
#include <math.h>
#include "src/core/SkRasterPipeline.h"

// The compiler would call libm for these
#define fminf(a, b) smaller(a, b)
#define fmaxf(a, b) larger(a, b)
#define floorf(v) below(v)
static inline float smaller(float a, float b) { return a < b ? a : b; }
static inline float larger(float a, float b) { return a > b ? a : b; }
static inline float below(float v) {
    float whole = (int)v;
    return whole > v ? whole - 1 : whole;
}

#define SK_OPTS_NS vfp
#define JUMPER_IS_NEON  // so that the stages get the colours in registers for numbers. They have no NEON code, because the compiler does not say that there is NEON
#include "src/opts/SkRasterPipeline_opts.h"


// Skia has a table of the stages with real numbers, and one of those that also exist with 16 bits. It uses the second one for a chain when all its stages are in there. Here both lead to the same functions.
#define LOWP_STAGES(M) \
    M(move_src_dst) M(move_dst_src) M(swap_src_dst) M(clamp_0) M(clamp_1) M(clamp_a) M(clamp_gamut) M(premul) M(premul_dst) M(force_opaque) M(force_opaque_dst) M(set_rgb) M(swap_rb) \
    M(swap_rb_dst) M(black_color) M(white_color) M(uniform_color) M(uniform_color_dst) M(seed_shader) M(load_a8) M(load_a8_dst) M(store_a8) M(gather_a8) M(load_565) M(load_565_dst) M(store_565) \
    M(gather_565) M(load_4444) M(load_4444_dst) M(store_4444) M(gather_4444) M(load_8888) M(load_8888_dst) M(store_8888) M(gather_8888) M(load_rg88) M(load_rg88_dst) M(store_rg88) M(gather_rg88) \
    M(store_r8) M(alpha_to_gray) M(alpha_to_gray_dst) M(alpha_to_red) M(alpha_to_red_dst) M(bt709_luminance_or_luma_to_alpha) M(bt709_luminance_or_luma_to_rgb) M(bilerp_clamp_8888) M(load_src) \
    M(store_src) M(store_src_a) M(load_dst) M(store_dst) M(scale_u8) M(scale_565) M(scale_1_float) M(scale_native) M(lerp_u8) M(lerp_565) M(lerp_1_float) M(lerp_native) M(dstatop) M(dstin) \
    M(dstout) M(dstover) M(srcatop) M(srcin) M(srcout) M(srcover) M(clear) M(modulate) M(multiply) M(plus_) M(screen) M(xor_) M(darken) M(difference) M(exclusion) M(hardlight) M(lighten) \
    M(overlay) M(srcover_rgba_8888) M(matrix_translate) M(matrix_scale_translate) M(matrix_2x3) M(matrix_perspective) M(decal_x) M(decal_y) M(decal_x_and_y) M(check_decal_mask) M(clamp_x_1) \
    M(mirror_x_1) M(repeat_x_1) M(evenly_spaced_gradient) M(gradient) M(evenly_spaced_2_stop_gradient) M(xy_to_unit_angle) M(xy_to_radius) M(emboss) M(swizzle)

#define STAGE_NAMES(name) __asm__(".globl virtual___ZN4neonL%c1" #name "EPNS_6ParamsEPPvDv4_fS4_S4_S4_\n.thumb_set virtual___ZN4neonL%c1" #name "EPNS_6ParamsEPPvDv4_fS4_S4_S4_, %c0" :: "i"(vfp::name), "i"(sizeof(#name) - 1));
#define LOWP_NAMES(name) __asm__(".globl virtual___ZN4neon4lowpL%c1" #name "EPNS0_6ParamsEPPvDv8_tS5_S5_S5_\n.thumb_set virtual___ZN4neon4lowpL%c1" #name "EPNS0_6ParamsEPPvDv8_tS5_S5_S5_, %c0" :: "i"(vfp::name), "i"(sizeof(#name) - 1));
__attribute__((used)) static void names() {
    SK_RASTER_PIPELINE_STAGES(STAGE_NAMES)
    STAGE_NAMES(just_return)
    LOWP_STAGES(LOWP_NAMES)
    LOWP_NAMES(just_return)
}

void start(size_t x, size_t y, size_t right, size_t bottom, void** program) NAME(virtual, _ZN4neonL14start_pipelineEjjjjPPv);
void start(size_t x, size_t y, size_t right, size_t bottom, void** program) { vfp::start_pipeline(x, y, right, bottom, program); }
void start_lowp(size_t x, size_t y, size_t right, size_t bottom, void** program) NAME(virtual, _ZN4neon4lowpL14start_pipelineEjjjjPPv);
void start_lowp(size_t x, size_t y, size_t right, size_t bottom, void** program) { vfp::start_pipeline(x, y, right, bottom, program); }

// Lines of one colour, pictures over each other, text
void memset32(uint32_t* to, uint32_t color, int n) NAME(hook, _ZN4neon8memset32EPjji);
void memset32(uint32_t* to, uint32_t color, int n) { fill(to, color, n); }

void rect_memset32(uint32_t* to, uint32_t color, int width, size_t pitch, int height) NAME(hook, _ZN4neon13rect_memset32EPjjiji);
void rect_memset32(uint32_t* to, uint32_t color, int width, size_t pitch, int height) { fill_rect(to, color, width, pitch, height); }

void row_color32(uint32_t* to, const uint32_t* from, int n, uint32_t color) NAME(hook, _ZN4neon16blit_row_color32EPjPKjij);
void row_color32(uint32_t* to, const uint32_t* from, int n, uint32_t color) { color_over(to, from, n, color); }

void row_s32a_opaque(uint32_t* to, const uint32_t* from, int n, unsigned) NAME(hook, _ZN4neon20blit_row_s32a_opaqueEPjPKjij);
void row_s32a_opaque(uint32_t* to, const uint32_t* from, int n, unsigned) { picture_over(to, from, n); }

void mask_d32_a8(uint32_t* to, size_t pitch, const uint8_t* mask, size_t mask_pitch, uint32_t color, int width, int height) NAME(hook, _ZN4neon16blit_mask_d32_a8EPjjPKhjjii);
void mask_d32_a8(uint32_t* to, size_t pitch, const uint8_t* mask, size_t mask_pitch, uint32_t color, int width, int height) { color_through_mask(to, pitch, mask, mask_pitch, color, width, height); }
