// What hwui_cpu.cc and renderengine_cpu.cc share: the two copies of Skia draw into and from shared memory.
#pragma once
#include <android/hardware_buffer.h>
#include <android/log.h>
#pragma GCC visibility push(hidden)  // everything that is not in these files is at a fixed distance in the same library
#include "include/core/SkImage.h"
#include "include/core/SkSurface.h"

#define NAME_(kind, name) __asm__(#kind "__" #name)
#define NAME(kind, name) NAME_(kind, name)
#define TEXT_(name) #name
#define TEXT(name) TEXT_(name)
#define SAY(...) __android_log_print(ANDROID_LOG_WARN, "skia_cpu", __VA_ARGS__)

void* lock_buffer(AHardwareBuffer*, bool write);  // the address of the pixels, or null
void unlock_buffer(AHardwareBuffer*);

static SkColorType color_type(uint32_t format) {
    switch (format) {
        case AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM: return kRGBA_8888_SkColorType;
        case AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM: return kRGB_888x_SkColorType;
        case AHARDWAREBUFFER_FORMAT_R5G6B5_UNORM: return kRGB_565_SkColorType;
        case AHARDWAREBUFFER_FORMAT_R16G16B16A16_FLOAT: return kRGBA_F16_SkColorType;
        case AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM: return kRGBA_1010102_SkColorType;
        case AHARDWAREBUFFER_FORMAT_R8_UNORM: return kAlpha_8_SkColorType;
    }
    return kUnknown_SkColorType;
}

// A picture that reads the pixels where they are. release() gets the buffer when nobody uses the picture any more, and has to unlock it.
static sk_sp<SkImage> picture(AHardwareBuffer* buffer, SkAlphaType alpha, sk_sp<SkColorSpace> space, void (*release)(const void*, void*)) {
    AHardwareBuffer_Desc d;
    AHardwareBuffer_describe(buffer, &d);
    SkColorType type = color_type(d.format);
    void* pixels = type == kUnknown_SkColorType ? nullptr : lock_buffer(buffer, false);
    if (!pixels) {
        SAY("cannot read a picture of %ux%u, format %u", d.width, d.height, d.format);
        return nullptr;
    }
    if (alpha == kOpaque_SkAlphaType && type == kRGBA_8888_SkColorType) type = kRGB_888x_SkColorType;
    if (type == kRGB_888x_SkColorType) alpha = kOpaque_SkAlphaType;
    SkImageInfo info = SkImageInfo::Make(d.width, d.height, type, alpha, std::move(space));
    return SkImage::MakeFromRaster(SkPixmap(info, pixels, d.stride * info.bytesPerPixel()), release, buffer);
}
