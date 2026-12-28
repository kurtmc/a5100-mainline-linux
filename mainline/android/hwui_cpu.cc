// Draws the windows of Android's apps with the processor instead of OpenGL.
//
// The camera has no GPU that Linux can use. Android 13 would then draw every window with OpenGL on SwiftShader, which makes NEON code while it runs, and this processor has no NEON.
// Skia, the drawing library inside libhwui.so, can also draw straight into memory. The functions here take the place of the few functions of libhwui.so that ask for OpenGL:
//   - a window's picture comes from locking the window's next buffer (as Surface.lockCanvas does), and goes to the screen by unlocking it
//   - layers (View.setLayerType and animations) become pictures in memory
//   - "hardware bitmaps" and the pictures of a TextureView are used where they are, in their shared memory
//
// tools/android_hooks.py puts this file into libhwui.so and redirects the functions. The name of a function here says what happens to the function of libhwui.so with the rest of the name:
//   hook__X     X begins with a jump to it
//   virtual__X  the table of virtual functions has it in place of X. X itself still works.
//   calls__X    all calls of X in libhwui.so go to it. X itself still works.
// Written for libhwui.so of LineageOS 20 (Android 13) for 32-bit ARM: the numbers in Pipeline and in the other structures below are from its machine code.
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <string.h>
#pragma GCC visibility push(hidden)
#include "include/core/SkBitmap.h"
#include "include/core/SkImage.h"
#include "include/core/SkM44.h"
#include "include/core/SkSurface.h"

#define NAME(kind, name) __asm__(#kind "__" #name)
#define SAY(...) __android_log_print(ANDROID_LOG_WARN, "hwui_cpu", __VA_ARGS__)

extern "C" int64_t systemTime(int clock);
extern "C" int sync_wait(int fd, int timeout);

struct Window {  // ANativeWindow in system/window.h
    int magic, version;
    void* reserved[4];
    void (*acquire)(Window*);
    void (*release)(Window*);
    uint32_t flags;
    int min_swap_interval, max_swap_interval;
    float xdpi, ydpi;
    intptr_t oem[4];
    void* old[4];
    int (*query)(const Window*, int what, int* value);
    int (*perform)(Window*, int operation, ...);
};
enum { WIDTH = 0, HEIGHT = 1 };
enum { SET_BUFFERS_FORMAT = 9, LOCK = 11, UNLOCK_AND_POST = 12, API_DISCONNECT = 14 };
enum { API_CPU = 2 };

struct Pipeline {  // SkiaOpenGLPipeline
    void* functions;
    void* render_thread;
    int color_mode;
    SkColorType color_type;
    SkColorSpace* color_space;
    char other[80];
    void* egl_manager;
    Window* ready;  // was the EGLSurface: not null when the window can be drawn
    Window* window;
    int swap_behavior;
};
static_assert(offsetof(Pipeline, ready) == 104);

struct Frame {
    int width, height, buffer_age;
    void* surface;
};

struct Drawn {
    bool success;
    int64_t submitted;
};

static struct {  // only the drawing thread uses it, except "lock" and "unlock"
    Window* locked;
    ANativeWindow_Buffer buffer;
    decltype(&AHardwareBuffer_lock) lock;
    decltype(&AHardwareBuffer_unlock) unlock;
    float identity[16];
} state;

static bool can_lock() {
    if (!state.unlock) {
        void* library = dlopen("libnativewindow.so", RTLD_NOW);
        state.lock = (decltype(state.lock))dlsym(library, "AHardwareBuffer_lock");
        state.unlock = (decltype(state.unlock))dlsym(library, "AHardwareBuffer_unlock");
    }
    return state.lock && state.unlock;
}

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

// Windows

static void finish(Window* window) {
    if (state.locked == window && window) {
        window->perform(window, UNLOCK_AND_POST);
        state.locked = nullptr;
    }
}

bool set_surface(Pipeline* p, Window* window, int swap_behavior) NAME(hook, _ZN7android10uirenderer12skiapipeline18SkiaOpenGLPipeline10setSurfaceEP13ANativeWindowNS0_12renderthread12SwapBehaviorE);
bool set_surface(Pipeline* p, Window* window, int swap_behavior) {
    Window* old = p->window;
    if (window) window->acquire(window);
    if (p->ready) {
        finish(p->ready);
        p->ready->perform(p->ready, API_DISCONNECT, API_CPU);  // another program part may draw into it next, with OpenGL for example
    }
    p->window = p->ready = window;
    p->swap_behavior = swap_behavior;
    if (old) old->release(old);
    if (window) window->perform(window, SET_BUFFERS_FORMAT, WINDOW_FORMAT_RGBA_8888);
    return window;
}

int make_current(Pipeline* p) NAME(hook, _ZN7android10uirenderer12skiapipeline18SkiaOpenGLPipeline11makeCurrentEv);
int make_current(Pipeline* p) {
    return 0;  // AlreadyCurrent
}

void on_stop(Pipeline* p) NAME(hook, _ZN7android10uirenderer12skiapipeline18SkiaOpenGLPipeline6onStopEv);
void on_stop(Pipeline* p) {}

bool is_context_ready(Pipeline* p) NAME(hook, _ZN7android10uirenderer12skiapipeline18SkiaOpenGLPipeline14isContextReadyEv);
bool is_context_ready(Pipeline* p) { return true; }


const SkM44& snap(const Pipeline*) NAME(hook, _ZNK7android10uirenderer12skiapipeline18SkiaOpenGLPipeline18getPixelSnapMatrixEv);
const SkM44& snap(const Pipeline*) {  // OpenGL gets a shift of 1/16 pixel here. In memory it would make every edge soft and every picture slow.
    for (int i = 0; i < 16; i += 5) state.identity[i] = 1;
    return reinterpret_cast<const SkM44&>(state.identity);
}

Frame get_frame(Pipeline* p) NAME(hook, _ZN7android10uirenderer12skiapipeline18SkiaOpenGLPipeline8getFrameEv);
Frame get_frame(Pipeline* p) {
    Frame f = {0, 0, 1, nullptr};  // locking a buffer copies what did not change from the last one
    p->window->query(p->window, WIDTH, &f.width);
    p->window->query(p->window, HEIGHT, &f.height);
    return f;
}

#define DRAW _ZN7android10uirenderer12skiapipeline18SkiaOpenGLPipeline4drawERKNS0_12renderthread5FrameERK6SkRectS9_RKNS0_13LightGeometryEPNS0_16LayerUpdateQueueERKNS0_4RectEbRKNS0_9LightInfoERKNSt3__16vectorINS_2spINS0_10RenderNodeEEENSL_9allocatorISP_EEEEPNS0_19FrameInfoVisualizerE
#define NAME2(kind, name) NAME(kind, name)
#define TEXT2(name) #name
#define TEXT(name) TEXT2(name)
Drawn original_draw(Pipeline*, const Frame&, const SkRect&, const SkRect&, const void*, void*, const void*, bool, const void*, const void*, void*) __asm__(TEXT(DRAW));
Drawn draw(Pipeline*, const Frame&, const SkRect&, const SkRect&, const void*, void*, const void*, bool, const void*, const void*, void*) NAME2(virtual, DRAW);
Drawn draw(Pipeline* p, const Frame& frame, const SkRect& screen_dirty, const SkRect& dirty, const void* light, void* layers, const void* content, bool opaque, const void* light_info, const void* nodes, void* profiler) {
    SkIRect wanted = dirty.roundOut();
    if (!wanted.intersect(SkIRect::MakeWH(frame.width, frame.height))) wanted = SkIRect::MakeWH(frame.width, frame.height);
    ARect area = {wanted.fLeft, wanted.fTop, wanted.fRight, wanted.fBottom};
    finish(state.locked);
    int error = p->window->perform(p->window, LOCK, &state.buffer, &area);
    if (error) {
        SAY("cannot lock a window of %dx%d: %d", frame.width, frame.height, error);
        return {false, INT64_MAX};
    }
    state.locked = p->window;
    Frame real = {state.buffer.width, state.buffer.height, frame.buffer_age, nullptr};
    if (real.width != frame.width || real.height != frame.height) area = {0, 0, real.width, real.height};
    SkRect all = SkRect::MakeLTRB(area.left, area.top, area.right, area.bottom);  // more than wanted if the last picture could not be copied
    return original_draw(p, real, all, all, light, layers, content, opaque, light_info, nodes, profiler);
}

// The one call of it is in draw().
sk_sp<SkSurface> window_surface(GrRecordingContext*, const void*, int, SkColorType, sk_sp<SkColorSpace>, const SkSurfaceProps*, void (*)(void*), void*) NAME(hook, _ZN9SkSurface27MakeFromBackendRenderTargetEP18GrRecordingContextRK21GrBackendRenderTarget15GrSurfaceOrigin11SkColorType5sk_spI12SkColorSpaceEPK14SkSurfacePropsPFvPvESD_);
sk_sp<SkSurface> window_surface(GrRecordingContext*, const void*, int, SkColorType, sk_sp<SkColorSpace> space, const SkSurfaceProps* props, void (*)(void*), void*) {
    ANativeWindow_Buffer& b = state.buffer;
    return SkSurface::MakeRasterDirectReleaseProc(SkImageInfo::Make(b.width, b.height, kRGBA_8888_SkColorType, kPremul_SkAlphaType, std::move(space)), b.bits, b.stride * 4, nullptr, nullptr, props);
}

bool swap_buffers(Pipeline*, const Frame&, bool drew, const SkRect&, int64_t* frame_info, bool* require_swap) NAME(hook, _ZN7android10uirenderer12skiapipeline18SkiaOpenGLPipeline11swapBuffersERKNS0_12renderthread5FrameEbRK6SkRectPNS0_9FrameInfoEPb);
bool swap_buffers(Pipeline* p, const Frame&, bool drew, const SkRect&, int64_t* frame_info, bool* require_swap) {
    frame_info[15] = systemTime(1);
    *require_swap = drew;
    if (!drew || state.locked != p->window) return false;
    int error = p->window->perform(p->window, UNLOCK_AND_POST);
    state.locked = nullptr;
    return !error;
}

// OpenGL itself

void require_gl_context(void*) NAME(hook, _ZN7android10uirenderer12renderthread12RenderThread16requireGlContextEv);
void require_gl_context(void*) {}

int max_texture_size(void*) NAME(hook, _ZNK7android10uirenderer10DeviceInfo14maxTextureSizeEv);
int max_texture_size(void*) { return 4096; }  // larger views get no layer

void preload() NAME(hook, _ZN7android10uirenderer12renderthread12RenderThread7preloadEv);
void preload() {}

sk_sp<SkSurface> layer_surface(GrRecordingContext*, SkBudgeted, const SkImageInfo&, int, int, const SkSurfaceProps*, bool) NAME(hook, _ZN9SkSurface16MakeRenderTargetEP18GrRecordingContext10SkBudgetedRK11SkImageInfoi15GrSurfaceOriginPK14SkSurfacePropsb);
sk_sp<SkSurface> layer_surface(GrRecordingContext*, SkBudgeted, const SkImageInfo& info, int, int, const SkSurfaceProps* props, bool) { return SkSurface::MakeRaster(info, 0, props); }

// Pictures in shared memory

static void release_picture(const void*, void* buffer) {
    state.unlock((AHardwareBuffer*)buffer, nullptr);
    AHardwareBuffer_release((AHardwareBuffer*)buffer);
}

static sk_sp<SkImage> picture(AHardwareBuffer* buffer, SkAlphaType alpha, sk_sp<SkColorSpace> space) {
    AHardwareBuffer_Desc d;
    AHardwareBuffer_describe(buffer, &d);
    SkColorType type = color_type(d.format);
    void* pixels = nullptr;
    int error = type == kUnknown_SkColorType || !can_lock() ? -1 : state.lock(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr, &pixels);
    if (error || !pixels) {
        SAY("cannot read a picture of %ux%u, format %u: %d", d.width, d.height, d.format, error);
        return nullptr;
    }
    AHardwareBuffer_acquire(buffer);
    if (type == kRGB_888x_SkColorType) alpha = kOpaque_SkAlphaType;
    SkImageInfo info = SkImageInfo::Make(d.width, d.height, type, alpha, std::move(space));
    return SkImage::MakeFromRaster(SkPixmap(info, pixels, d.stride * info.bytesPerPixel()), release_picture, buffer);
}

sk_sp<SkImage> image_from_buffer(AHardwareBuffer*, SkAlphaType, sk_sp<SkColorSpace>, int) NAME(hook, _ZN7SkImage23MakeFromAHardwareBufferEP15AHardwareBuffer11SkAlphaType5sk_spI12SkColorSpaceE15GrSurfaceOrigin);
sk_sp<SkImage> image_from_buffer(AHardwareBuffer* buffer, SkAlphaType alpha, sk_sp<SkColorSpace> space, int) { return picture(buffer, alpha, std::move(space)); }

void begin_upload(void*) NAME(hook, _ZN7android10uirenderer11EGLUploader13onBeginUploadEv);
void begin_upload(void*) {}

bool upload(void*, const SkBitmap&, const void*, AHardwareBuffer*) NAME(hook, _ZN7android10uirenderer11EGLUploader22onUploadHardwareBitmapERK8SkBitmapRKNS0_10FormatInfoEP15AHardwareBuffer);
bool upload(void*, const SkBitmap& bitmap, const void*, AHardwareBuffer* buffer) {
    AHardwareBuffer_Desc d;
    AHardwareBuffer_describe(buffer, &d);
    void* pixels = nullptr;
    SkImageInfo info = bitmap.info().makeColorType(color_type(d.format));
    if (!can_lock() || state.lock(buffer, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, nullptr, &pixels) || !pixels) {
        SAY("cannot write a picture of %ux%u, format %u", d.width, d.height, d.format);
        return false;
    }
    bool good = bitmap.readPixels(info, pixels, d.stride * info.bytesPerPixel(), 0, 0);
    state.unlock(buffer, nullptr);
    return good;
}

// TextureView

struct Texture {  // AutoBackendTextureRelease
    char other[180];
    int users;
    SkImage* image;
};

namespace android::uirenderer {
sk_sp<SkColorSpace> DataSpaceToColorSpace(int) __asm__("_ZN7android10uirenderer21DataSpaceToColorSpaceE19android_dataspace_t");
}

Texture* make_texture(Texture* t, void*, AHardwareBuffer*) NAME(hook, _ZN7android10uirenderer25AutoBackendTextureReleaseC1EP15GrDirectContextP15AHardwareBuffer);
Texture* make_texture(Texture* t, void*, AHardwareBuffer*) {
    memset(t, 0, sizeof *t);
    t->users = 1;
    return t;
}

void make_image(Texture*, AHardwareBuffer*, int, void*) NAME(hook, _ZN7android10uirenderer25AutoBackendTextureRelease9makeImageEP15AHardwareBuffer19android_dataspace_tP15GrDirectContext);
void make_image(Texture* t, AHardwareBuffer* buffer, int dataspace, void*) {
    SkImage* old = t->image;
    t->image = picture(buffer, kPremul_SkAlphaType, android::uirenderer::DataSpaceToColorSpace(dataspace)).release();
    if (old) old->unref();
}

int release_fence(bool, void**, void** display, int* fence, void*) NAME(hook, _ZN7android10uirenderer20DeferredLayerUpdater18createReleaseFenceEbPPvS3_PiS2_);
int release_fence(bool, void**, void** display, int* fence, void*) {
    *display = nullptr;
    *fence = -1;
    return 0;
}

int fence_wait(int fence, void*) NAME(hook, _ZN7android10uirenderer20DeferredLayerUpdater9fenceWaitEiPv);
int fence_wait(int fence, void*) { return fence < 0 ? 0 : sync_wait(fence, 3000); }

#define DRAW_LAYER _ZN7android10uirenderer12skiapipeline13LayerDrawable9DrawLayerEP18GrRecordingContextP8SkCanvasPNS0_5LayerEPK6SkRectSB_b
bool original_draw_layer(const void* context, SkCanvas*, void*, const SkRect*, const SkRect*, bool) __asm__(TEXT(DRAW_LAYER));
bool draw_layer(const void* context, SkCanvas*, void*, const SkRect*, const SkRect*, bool) NAME2(calls, DRAW_LAYER);
bool draw_layer(const void* context, SkCanvas* canvas, void* layer, const SkRect* from, const SkRect* to, bool transform) {
    return original_draw_layer(canvas, canvas, layer, from, to, transform);  // it only looks whether there is a context
}

namespace android::uirenderer {
void apply(void* updater) __asm__("_ZN7android10uirenderer20DeferredLayerUpdater5applyEv");
bool copy_layer(void* readback, void* layer, const SkRect*, const SkRect*, SkBitmap*) __asm__("_ZN7android10uirenderer8Readback13copyLayerIntoEPNS0_5LayerEPK6SkRectS6_P8SkBitmap");
}

int copy_texture_view(void*, char*, SkBitmap*) NAME(hook, _ZN7android10uirenderer8Readback13copyLayerIntoEPNS0_20DeferredLayerUpdaterEP8SkBitmap);
int copy_texture_view(void* readback, char* updater, SkBitmap* bitmap) {
    updater[65] = true;  // updateTexImage()
    android::uirenderer::apply(updater);
    void* layer = *(void**)(updater + 72);
    SkRect all = SkRect::MakeIWH(bitmap->width(), bitmap->height());
    return layer && android::uirenderer::copy_layer(readback, layer, nullptr, &all, bitmap) ? 0 : 1;
}
