// Lets SurfaceFlinger draw with the processor instead of OpenGL.
//
// SurfaceFlinger hands most windows to the screen as they are. It draws by itself (in RenderEngine) when it needs a screenshot, for example for the list of recent apps, and when the
// screen cannot show a window directly: round corners, plain colours. The same reasons and the same method as in hwui_cpu.cc, see there for the names of the functions.
// Written for surfaceflinger of LineageOS 20 (Android 13) for 32-bit ARM.
#include "skia_cpu.h"
#include <string.h>

// The buffers. SurfaceFlinger knows them as GraphicBuffer, which is the same object.
extern "C" int graphic_buffer_lock(AHardwareBuffer*, uint32_t usage, void** pixels, int*, int*) __asm__("_ZN7android13GraphicBuffer4lockEjPPvPiS3_");
extern "C" int graphic_buffer_unlock(AHardwareBuffer*) __asm__("_ZN7android13GraphicBuffer6unlockEv");
extern "C" void keep(AHardwareBuffer*, const void* who) __asm__("_ZNK7android7RefBase9incStrongEPKv");
extern "C" void let_go(AHardwareBuffer*, const void* who) __asm__("_ZNK7android7RefBase9decStrongEPKv");

void* lock_buffer(AHardwareBuffer* buffer, bool write) {
    void* pixels = nullptr;
    int error = graphic_buffer_lock(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | (write ? AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN : 0), &pixels, nullptr, nullptr);
    if (error) return nullptr;
    keep(buffer, nullptr);  // the picture can outlive RenderEngine's own reference
    return pixels;
}

void unlock_buffer(AHardwareBuffer* buffer) {
    graphic_buffer_unlock(buffer);
    let_go(buffer, nullptr);
}

struct Texture {  // AutoBackendTexture
    char other[176];
    AHardwareBuffer* buffer;  // where OpenGL would keep its name for the texture
    void* cleaner;
    int users;
    bool is_output;
    SkImage* image;
    SkSurface* surface;
    int dataspace;
    SkColorType color_type;
};
static_assert(offsetof(Texture, color_type) == 204);

sk_sp<SkColorSpace> color_space(int dataspace) __asm__("_ZN7android12renderengine4skia14toSkColorSpaceENS_8hardware8graphics6common4V1_29DataspaceE");

static void unlock_picture(const void*, void* buffer) { unlock_buffer((AHardwareBuffer*)buffer); }
static void unlock_surface(void*, void* buffer) { unlock_buffer((AHardwareBuffer*)buffer); }

Texture* make_texture(Texture*, void*, AHardwareBuffer*, bool, void*) NAME(hook, _ZN7android12renderengine4skia18AutoBackendTextureC1EP15GrDirectContextP15AHardwareBufferbRNS2_14CleanupManagerE);
Texture* make_texture(Texture* t, void*, AHardwareBuffer* buffer, bool is_output, void* cleaner) {
    AHardwareBuffer_Desc d;
    AHardwareBuffer_describe(buffer, &d);
    memset(t, 0, sizeof *t);
    t->buffer = buffer;
    t->cleaner = cleaner;
    t->is_output = is_output;
    t->color_type = color_type(d.format);
    return t;
}

sk_sp<SkImage> make_image(Texture*, int, SkAlphaType, void*) NAME(hook, _ZN7android12renderengine4skia18AutoBackendTexture9makeImageENS_8hardware8graphics6common4V1_29DataspaceE11SkAlphaTypeP15GrDirectContext);
sk_sp<SkImage> make_image(Texture* t, int dataspace, SkAlphaType alpha, void*) {
    sk_sp<SkImage> image = picture(t->buffer, alpha, color_space(dataspace), unlock_picture);
    if (!image) image = SkSurface::MakeRaster(SkImageInfo::MakeN32Premul(1, 1), 0, nullptr)->makeImageSnapshot();  // RenderEngine does not expect that a buffer has no picture
    SkSafeUnref(t->image);
    t->image = SkRef(image.get());
    t->dataspace = dataspace;
    return image;
}

sk_sp<SkSurface> get_surface(Texture*, int, void*) NAME(hook, _ZN7android12renderengine4skia18AutoBackendTexture18getOrCreateSurfaceENS_8hardware8graphics6common4V1_29DataspaceEP15GrDirectContext);
sk_sp<SkSurface> get_surface(Texture* t, int dataspace, void*) {
    if (!t->surface || t->dataspace != dataspace) {
        AHardwareBuffer_Desc d;
        AHardwareBuffer_describe(t->buffer, &d);
        SkImageInfo info = SkImageInfo::Make(d.width, d.height, t->color_type, kPremul_SkAlphaType, color_space(dataspace));
        SkSafeUnref(t->surface);
        void* pixels = lock_buffer(t->buffer, true);
        if (!pixels) SAY("cannot draw into a buffer of %ux%u, format %u", d.width, d.height, d.format);
        t->surface = pixels ? SkSurface::MakeRasterDirectReleaseProc(info, pixels, d.stride * info.bytesPerPixel(), unlock_surface, t->buffer, nullptr).release() : SkSurface::MakeRaster(info, 0, nullptr).release();
    }
    t->dataspace = dataspace;
    return sk_ref_sp(t->surface);
}

// OpenGL's context. RenderEngine wants objects that count their users, and calls a few functions of them.

static struct Dummy {
    void* functions;
    int users;
} context, interface;

static Dummy* used(Dummy& d) {
    d.users = 1 << 30;
    return &d;
}

Dummy* create_interface() NAME(hook, _Z25GrGLCreateNativeInterfacev);
Dummy* create_interface() { return used(interface); }

struct Pointer {  // sk_sp<>, returned like one
    Dummy* p;
    ~Pointer() {}
};
Pointer make_context(void*, void*) NAME(hook, _ZN15GrDirectContext6MakeGLE5sk_spIK13GrGLInterfaceERK16GrContextOptions);
Pointer make_context(void*, void*) { return {used(context)}; }

bool submit(void*, bool) NAME(hook, _ZN15GrDirectContext6submitEb);
bool submit(void*, bool) { return true; }
void purge(void*, bool) NAME(hook, _ZN15GrDirectContext22purgeUnlockedResourcesEb);
void purge(void*, bool) {}
void dump_memory(void*, void*) NAME(hook, _ZNK15GrDirectContext20dumpMemoryStatisticsEP17SkTraceMemoryDump);
void dump_memory(void*, void*) {}
void size_changed(void*, int, int) NAME(hook, _ZN7android12renderengine4skia18SkiaGLRenderEngine26onActiveDisplaySizeChangedENS_2ui4SizeE);
void size_changed(void*, int, int) {}
size_t max_texture(void*) NAME(hook, _ZNK7android12renderengine4skia18SkiaGLRenderEngine17getMaxTextureSizeEv);
size_t max_texture(void*) { return 4096; }
size_t max_viewport(void*) NAME(hook, _ZNK7android12renderengine4skia18SkiaGLRenderEngine18getMaxViewportDimsEv);
size_t max_viewport(void*) { return 4096; }

// EGL: a display that needs neither a configuration nor a surface, so that RenderEngine asks for nothing else. It has no fences either: RenderEngine then waits for them itself.

extern "C" {
void* get_display(void*) NAME(calls, eglGetDisplay);
void* get_display(void*) { return &context; }
int initialize(void*, int*, int*) NAME(calls, eglInitialize);
int initialize(void*, int*, int*) { return 1; }
const char* query_string(void*, int) NAME(calls, eglQueryString);
const char* query_string(void*, int what) { return what == 0x3055 ? "EGL_KHR_no_config_context EGL_KHR_surfaceless_context" : "1.4 none"; }
void* create_context(void*, void*, void*, const int*) NAME(calls, eglCreateContext);
void* create_context(void*, void*, void*, const int*) { return &context; }
int query_context(void*, void*, int, int*) NAME(calls, eglQueryContext);
int query_context(void*, void*, int, int* value) {
    *value = 0x3102;  // EGL_CONTEXT_PRIORITY_MEDIUM_IMG
    return 1;
}
int make_current(void*, void*, void*, void*) NAME(calls, eglMakeCurrent);
int make_current(void*, void*, void*, void*) { return 1; }
const char* get_string(int) NAME(calls, glGetString);
const char* get_string(int) { return "none"; }
}
