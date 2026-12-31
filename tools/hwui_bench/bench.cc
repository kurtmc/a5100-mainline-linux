// Draws trees of views with the functions of a libhwui.so, without Android around it: hwui_bench scroll|fuzz|ripple raster|chip COUNT [PICTURE.ppm]. See bench.py.
// scroll: a list like that of Settings moves by some points for each picture. fuzz: trees with everything that a view can have. raster: draws into memory and prints a sum of each picture.
// ripple: each picture is a tap, which translates the program of Android's ripple (ripple.sksl) and draws one with it.
// chip: draws with Skia's part for graphics chips on a driver that does nothing, to count the work of the painting thread.
#include <dlfcn.h>
#include <signal.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <stdio.h>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>
#define private public
#define protected public
#include "DamageAccumulator.h"
#include "RenderNode.h"
#include "TreeInfo.h"
#include "VectorDrawable.h"
#include "pipeline/skia/RenderNodeDrawable.h"
#include "pipeline/skia/SkiaDisplayList.h"
#include "pipeline/skia/ReorderBarrierDrawables.h"
#include "RecordingCanvas.h"
#include "pipeline/skia/AnimatedDrawables.h"
#include "SkFont.h"
#include "SkFontMgr.h"
#include "SkRRect.h"
#include "SkStream.h"
#include "SkSurface.h"
#include "SkTextBlob.h"
#undef private
#undef protected
#include "SkTypeface.h"
#include "GrBackendSurface.h"
#include "GrDirectContext.h"
#include "gl/GrGLAssembleInterface.h"
#include "gl/GrGLInterface.h"

using namespace android;
using namespace android::uirenderer;
using namespace android::uirenderer::skiapipeline;
sk_sp<SkFontMgr> SkFontMgr_New_Custom_Empty();
// Not to be found in the library
GrDriverBugWorkarounds::GrDriverBugWorkarounds() = default;
GrDriverBugWorkarounds::~GrDriverBugWorkarounds() = default;
sk_sp<SkData> SkData::MakeWithCopy(const void* from, size_t size) { return PrivateNewWithCopy(from, size); }
void SkData::operator delete(void* p) { ::operator delete(p); }
SkRuntimeShaderBuilder::~SkRuntimeShaderBuilder() = default;
int SkPath::countVerbs() const { return fPathRef->countVerbs(); }
_LIBCPP_BEGIN_NAMESPACE_STD
void __libcpp_verbose_abort(char const*, ...) { abort(); }
_LIBCPP_END_NAMESPACE_STD

char* library;  // where libhwui.so is, for the jumps to its functions

static unsigned seed = 1;
static unsigned rnd(unsigned n) { seed = seed * 1103515245 + 12345; return (seed >> 8) % n; }
static float part(unsigned n) { return rnd(4) ? rnd(n) : rnd(n) + rnd(8) / 8.f; }
static sk_sp<SkTypeface> face;

static sk_sp<SkTextBlob> text(const char* s, float size) {
    SkFont font(face, size);
    font.setSubpixel(true);
    font.fEdging = (int)SkFont::Edging::kAntiAlias;
    alignas(SkTextBlobBuilder) char room[sizeof(SkTextBlobBuilder)] = {};
    SkTextBlobBuilder& b = *(SkTextBlobBuilder*)room;
    const int n = strlen(s);
    b.allocInternal(font, (SkTextBlob::GlyphPositioning)2, n, 0, {0, 0}, nullptr);
    const auto& run = b.fCurrentRunBuffer;
    for (int i = 0; i < n; i++) run.glyphs[i] = font.unicharToGlyph(s[i]);
    SkScalar w[99];
    font.getWidthsBounds(run.glyphs, n, w, nullptr, nullptr);
    float x = 0;
    for (int i = 0; i < n; i++) run.pos[2 * i] = x, run.pos[2 * i + 1] = 0, x += w[i];
    return b.make();
}

// What SkiaRecordingCanvas does. Its header wants more of Android.
struct Recorder {
    RecordingCanvas mRecorder;
    std::unique_ptr<SkiaDisplayList> list;
    StartReorderBarrierDrawable* barrier = nullptr;

    Recorder(RenderNode* node, int w, int h) {
        list = node->detachAvailableList();
        if (!list) list.reset(new SkiaDisplayList());
        list->attachRecorder(&mRecorder, SkIRect::MakeWH(w, h));
        list->setHasHolePunches(false);
    }
    void finish(RenderNode* node) {
        enableZ(false);
        mRecorder.restoreToCount(1);
        node->setStagingDisplayList(DisplayList(std::move(list)));
    }
    void enableZ(bool on) {
        if (barrier && on) return;
        if (barrier) mRecorder.drawDrawable(list->allocateDrawable<EndReorderBarrierDrawable>(barrier)), barrier = nullptr;
        if (on) mRecorder.drawDrawable(barrier = list->allocateDrawable<StartReorderBarrierDrawable>(list.get()));
    }
    void drawRenderNode(RenderNode* node) {
        list->mChildNodes.emplace_back(node, &mRecorder, true, barrier);
        mRecorder.drawDrawable(&list->mChildNodes.back());
        if (node->stagingProperties().isProjectionReceiver()) list->mProjectionReceiver = &list->mChildNodes.back();
    }
    int save() { return mRecorder.save(); }
    void restore() { mRecorder.restore(); }
    void restoreToCount(int n) { mRecorder.restoreToCount(n); }
    void translate(float x, float y) { mRecorder.translate(x, y); }
    void clipRect(float l, float t, float r, float b, SkClipOp op) { mRecorder.clipRect(SkRect::MakeLTRB(l, t, r, b), op); }
};

struct View {
    sp<RenderNode> node = new RenderNode();
    int w, h;
    View(float x, float y, int w, int h) : w(w), h(h) { node->mutateStagingProperties().setLeftTopRightBottom(x, y, x + w, y + h); dirty(); }
    void dirty() { node->setPropertyFieldsDirty(0xffff); }
    template <class F> void record(F f) {
        Recorder c(node.get(), w, h);
        f(c);
        c.finish(node.get());
    }
};

// A view with others in it, as ViewGroup.dispatchDraw() records them
static void group(Recorder& c, std::vector<View*> children) {
    c.enableZ(true);
    for (View* v : children) c.drawRenderNode(v->node.get());
    c.enableZ(false);
}
static View* holder(float x, float y, int w, int h, std::vector<View*> children, int padding = 0) {
    View* v = new View(x, y, w, h);
    v->record([&](Recorder& c) {
        int n = 0;
        if (padding) n = c.save(), c.clipRect(padding, 0, w - padding, h, SkClipOp::kIntersect);
        group(c, children);
        if (padding) c.restoreToCount(n);
    });
    return v;
}
static View* label(float x, float y, int w, int h, const char* s, float size, SkColor colour) {
    View* v = new View(x, y, w, h);
    v->record([&](Recorder& c) {
        SkPaint p;
        p.setColor(colour), p.setAntiAlias(true);
        c.save();
        c.clipRect(0, 0, w, h, SkClipOp::kIntersect);
        c.translate(0, 0);
        c.mRecorder.drawTextBlob(text(s, size), 0, size, p);
        c.restore();
    });
    return v;
}
static View* icon(float x, float y, int size, SkColor colour) {
    View* v = new View(x, y, size, size);
    v->record([&](Recorder& c) {
        SkPaint p;
        p.setColor(colour), p.setAntiAlias(true);
        c.save();
        c.translate(2, 2);
        c.mRecorder.drawRRect(SkRRect::MakeRectXY(SkRect::MakeWH(size - 4, size - 4), size / 2, size / 2), p);
        c.restore();
    });
    return v;
}

struct Settings {
    std::vector<View*> rows;
    View *list, *root;
    static constexpr int row = 72;

    void record_list() {
        list->record([&](Recorder& c) {
            int n = c.save();
            c.clipRect(0, 0, list->w, list->h, SkClipOp::kIntersect);
            group(c, rows);
            c.restoreToCount(n);
        });
    }
    Settings() {
        const char* names[] = {"Network & internet", "Connected devices", "Apps", "Notifications", "Battery", "Storage", "Sound & vibration", "Display"};
        const char* more[] = {"Mobile, Wi-Fi, hotspot", "Bluetooth, pairing", "Assistant, recent apps, default apps", "Notification history, conversations", "100% - Fully charged", "39% used - 9.7 GB free", "Volume, haptics, Do Not Disturb", "Dark theme, font size, brightness"};
        for (int i = 0; i < 8; i++) {
            View* image = holder(16, 0, 56, row, {holder(0, 0, 40, row, {icon(8, 24, 24, 0xff3060c0 + i * 0x1000)})});
            View* words = holder(72, 0, 500, row, {label(0, 14, 480, 24, names[i], 18, 0xff202020), label(0, 38, 480, 20, more[i], 14, 0xff606060)});
            View* end = holder(580, 0, 44, row, {});
            rows.push_back(holder(0, i * row, 640, row, {image, words, end}, 0));
        }
        list = new View(0, 0, 640, 312);
        record_list();
        View* bar = holder(0, 24, 640, 48, {holder(0, 0, 640, 48, {icon(8, 8, 32, 0xff444444), label(72, 8, 400, 32, "Settings", 22, 0xff000000)})});
        View* content = holder(0, 72, 640, 288, {holder(0, 0, 640, 312, {holder(0, 0, 640, 312, {list})})});
        View* inner = holder(0, 0, 640, 360, {content, bar});
        View* decor = holder(0, 0, 640, 360, {holder(0, 0, 640, 360, {holder(0, 0, 640, 360, {inner})})});
        root = new View(0, 0, 640, 360);
        root->record([&](Recorder& c) {
            c.mRecorder.drawColor(0xfff5f5f5, SkBlendMode::kSrcOver);
            c.drawRenderNode(decor->node.get());
        });
    }
    void next(int picture) {
        int shift = picture * 7 % (row * 3);
        for (int i = 0; i < 8; i++) {
            rows[i]->node->mutateStagingProperties().setLeftTopRightBottom(0, i * row - shift, 640, i * row - shift + row);
            rows[i]->dirty();
        }
        record_list();
    }
};

static View* anything(int depth, int w, int h);
// A drawing made of lines, an icon mostly. Not drawn here, that needs more of Android: only hwui's question whether it has changed and lies on the window counts
static std::vector<VectorDrawableRoot*> icons;
static void change(VectorDrawableRoot* v, bool animated) { if (animated) v->mCache.dirty = true; else v->mStagingProperties.mNonAnimatableProperties.viewportWidth++, v->mStagingProperties.mNonAnimatablePropertiesDirty = true; }
static VectorDrawableRoot* some_icon() {
    static void* nothing[32];
    static void** group = nothing;
    for (auto& f : nothing) f = (void*)+[] { return 0; };
    if (icons.size() > 20) return icons[rnd(20)];
    auto v = (VectorDrawableRoot*)calloc(1, sizeof(VectorDrawableRoot));
    *(void**)&v->mRootNode = &group;
    v->mStagingProperties.mNonAnimatableProperties.bounds = SkRect::MakeWH(5 + rnd(40), 5 + rnd(40));
    change(v, false);
    icons.push_back(v);
    return v;
}

static void content(Recorder& c, int depth, int w, int h) {
    SkPaint p;
    for (int n = rnd(5); n--;) {
        p.setColor(rnd(1 << 24) | (rnd(3) ? 0xff000000 : 0x80000000));
        p.setAntiAlias(rnd(3)), p.setStyle(rnd(4) ? SkPaint::kFill_Style : SkPaint::kStroke_Style), p.setStrokeWidth(rnd(4));
        float x = part(w), y = part(h), r = x + part(w), b = y + part(h);
        switch (rnd(16)) {
            case 0: c.mRecorder.drawRect(SkRect::MakeLTRB(x, y, r, b), p); break;
            case 1: c.mRecorder.drawTextBlob(text("The quick brown fox", 10 + rnd(16)), x, y, p); break;
            case 2: c.mRecorder.drawRRect(SkRRect::MakeRectXY(SkRect::MakeLTRB(x, y, r, b), 5, 5), p); break;
            case 3: c.mRecorder.drawOval(SkRect::MakeLTRB(x, y, r, b), p); break;
            case 4: { SkPath t; t.moveTo(x, y), t.lineTo(r, y), t.lineTo(x, b), t.close(); if (!rnd(6)) t.toggleInverseFillType(); c.mRecorder.drawPath(t, p); break; }
            case 5: c.save(); c.translate(part(20), part(20)); content(c, depth - 1, w, h); c.restore(); break;
            case 6: c.save(); c.clipRect(x, y, r, b, SkClipOp::kIntersect); content(c, depth - 1, w, h); c.restore(); break;
            case 7: if (!rnd(3)) { c.save(); c.mRecorder.rotate(rnd(90)); content(c, depth - 1, w, h); c.restore(); } break;
            case 8: if (!rnd(3)) { c.save(); SkPath t; t.addOval(SkRect::MakeLTRB(x, y, r, b), SkPathDirection::kCW, 1); c.mRecorder.clipPath(t, SkClipOp::kIntersect, true); content(c, depth - 1, w, h); c.restore(); } break;
            case 9: if (!rnd(3)) { c.save(); c.clipRect(x, y, x + 9, y + 9, SkClipOp::kDifference); content(c, depth - 1, w, h); c.restore(); } break;
            case 10: if (!rnd(3)) { { SkRect u = SkRect::MakeLTRB(x, y, r, b); c.mRecorder.saveLayerAlpha(&u, 128); }; content(c, depth - 1, w, h); c.restore(); } break;
            case 11: p.setAntiAlias(true); c.mRecorder.drawLine(x, y, r, b, p); break;
            case 12: c.translate(part(5), part(5)); break;
            case 13: if (!rnd(4)) c.mRecorder.drawColor(p.getColor(), SkBlendMode::kSrcOver); break;
            case 14: { SkMatrix m = c.mRecorder.getTotalMatrix(); VectorDrawableRoot* v = some_icon(); if (rnd(2)) change(v, false); c.list->appendVD(v, m.preTranslate(x, y)); break; }
            default:
                if (depth > 0) {
                    std::vector<View*> v;
                    for (int k = 1 + rnd(3); k--;) v.push_back(anything(depth - 1, w, h));
                    if (rnd(2)) group(c, v); else for (View* k : v) c.drawRenderNode(k->node.get());
                }
        }
    }
}
static std::vector<View*> all;
static bool receiver;
static View* anything(int depth, int w, int h) {
    View* v = new View(part(60) - 10, part(60) - 10, w - rnd(w / 3 + 1), h - rnd(h / 3 + 1));
    all.push_back(v);
    RenderProperties& p = v->node->mutateStagingProperties();
    p.setHasOverlappingRendering(false);  // else it would get a layer, which needs more of Android
    if (!rnd(12)) p.setAlpha(rnd(5) / 4.f);
    if (!rnd(12)) p.setRotation(rnd(60));
    if (!rnd(12)) p.setScaleX(0.5f + rnd(4) / 4.f);
    if (!rnd(6)) p.setTranslationX(part(20)), p.setTranslationY(part(20));
    if (!rnd(8)) p.setElevation(rnd(9)), p.setTranslationZ((int)rnd(5) - 2);
    if (!rnd(6)) p.setClipToBounds(false);
    if (!rnd(8)) p.setClipBounds(android::uirenderer::Rect(rnd(20), rnd(20), 30 + rnd(99), 30 + rnd(99)));
    if (!rnd(8)) p.mutableOutline().setRoundRect(rnd(9), rnd(9), v->w - rnd(9), v->h, rnd(9), rnd(5) / 4.f), p.mutableOutline().setShouldClip(rnd(2));
    if (!rnd(12)) p.mutableRevealClip().set(true, v->w / 2, v->h / 2, 20 + rnd(60));
    if (receiver && !rnd(8)) p.setProjectBackwards(true);
    v->record([&](Recorder& c) {
        if (!rnd(6)) {  // what the views in it want to be drawn onto it, as for ripples
            bool before = receiver;
            View* back = new View(0, 0, v->w, v->h);
            back->node->mutateStagingProperties().setProjectionReceiver(true);
            back->record([&](Recorder& d) { SkPaint q; q.setColor(rnd(1 << 24) | 0xff000000); d.mRecorder.drawRect(SkRect::MakeWH(v->w / 2, v->h / 2), q); });
            c.drawRenderNode(back->node.get());
            receiver = true;
            content(c, depth, v->w, v->h);
            receiver = before;
        } else {
            content(c, depth, v->w, v->h);
        }
    });
    return v;
}

// The driver that does nothing
typedef unsigned U;
static U names;
static const unsigned char* gl_string(U what) {
    return (const unsigned char*)(what == 0x1F00 ? "Mesa" : what == 0x1F01 ? "Mali400" : what == 0x1F02 ? "OpenGL ES 2.0 Mesa 25.0" : what == 0x8B8C ? "OpenGL ES GLSL ES 1.0.16" :
        "GL_EXT_blend_minmax GL_EXT_multi_draw_arrays GL_EXT_texture_format_BGRA8888 GL_OES_compressed_ETC1_RGB8_texture GL_OES_depth24 GL_OES_element_index_uint GL_OES_fbo_render_mipmap GL_OES_mapbuffer GL_OES_rgb8_rgba8 GL_OES_stencil8 GL_OES_texture_npot GL_OES_EGL_image GL_OES_packed_depth_stencil GL_EXT_read_format_bgra GL_EXT_unpack_subimage GL_OES_vertex_array_object GL_EXT_map_buffer_range GL_KHR_debug GL_OES_surfaceless_context GL_EXT_discard_framebuffer GL_OES_standard_derivatives");
}
static void gl_integer(U what, int* to) {
    *to = what == 0x0D33 || what == 0x84E8 ? 4096 : what == 0x8872 || what == 0x8B4D ? 16 : what == 0x8869 ? 16 : what == 0x0D57 ? 8 : what == 0x8DFB ? 256 : what == 0x8DFD ? 64 : 0;
}
static void gl_gen(int n, U* to) { while (n--) *to++ = ++names; }
static U gl_name() { return ++names; }
static void gl_status(U, U what, int* to) { *to = what == 0x8B84 || what == 0x8B8B ? 0 : 1; }
static U gl_complete() { return 0x8CD5; }
static void gl_range(U, U, int* range, int* bits) { range[0] = range[1] = 127, *bits = 23; }
static void* gl_map() { static char room[1 << 20]; return room; }
static int gl_zero() { return 0; }
static int gl_one() { return 1; }
static GrGLFuncPtr gl(void*, const char name[]) {
    struct { const char* name; void* f; } all[] = {{"glGetString", (void*)gl_string}, {"glGetIntegerv", (void*)gl_integer}, {"glGenBuffers", (void*)gl_gen}, {"glGenTextures", (void*)gl_gen}, {"glGenFramebuffers", (void*)gl_gen},
        {"glGenRenderbuffers", (void*)gl_gen}, {"glGenVertexArrays", (void*)gl_gen}, {"glGenVertexArraysOES", (void*)gl_gen}, {"glCreateShader", (void*)gl_name}, {"glCreateProgram", (void*)gl_name},
        {"glGetShaderiv", (void*)gl_status}, {"glGetProgramiv", (void*)gl_status}, {"glCheckFramebufferStatus", (void*)gl_complete}, {"glGetShaderPrecisionFormat", (void*)gl_range},
        {"glMapBufferRange", (void*)gl_map}, {"glMapBufferRangeEXT", (void*)gl_map}, {"glMapBufferOES", (void*)gl_map}, {"glMapBuffer", (void*)gl_map}, {"glUnmapBuffer", (void*)gl_one}, {"glUnmapBufferOES", (void*)gl_one}};
    for (auto& f : all) if (!strcmp(f.name, name)) return (GrGLFuncPtr)f.f;
    return (GrGLFuncPtr)gl_zero;
}

static void where() { Dl_info i; printf("libhwui %lx", (long)library); for (const char* n : {"malloc", "sinf", "_ZN7android8String8C1Ev"}) if (dladdr(dlsym(RTLD_DEFAULT, n), &i)) printf(" %s %lx", i.dli_fname, (long)i.dli_fbase); printf("\n"); }
static void crashed(int, siginfo_t* i, void* c) {
    const auto& m = ((ucontext_t*)c)->uc_mcontext;
    printf("crash at %p, pc %lx lr %lx, on the stack:", i->si_addr, m.arm_pc - (long)library, m.arm_lr - (long)library);
    for (unsigned *p = (unsigned*)m.arm_sp, n = 0; n < 400; n++) if (p[n] - (unsigned)library < 0x500000 && p[n] & 1) printf(" %x", p[n] - (unsigned)library);
    printf("\n"), fflush(stdout), _exit(9);
}

SkRuntimeEffect::Result translate(SkString) asm("library_ZN15SkRuntimeEffect13MakeForShaderE8SkString");  // the copy in the library and not one that the compiler makes here: hwui_ripple.cc takes over the call in it

/* As RippleDrawable, android_graphics_Shader.cpp and AnimatedRippleDrawable do it */
static void ripple(SkCanvas* canvas, const char* program, int k) {
    auto [effect, why] = translate(SkString(program));
    if (!effect) printf("no ripple: %s\n", why.c_str()), _exit(1);
    auto value = [](float v) { return sp<CanvasPropertyPrimitive>(new CanvasPropertyPrimitive(v)); };
    SkPaint paint;
    RippleDrawableParams p{value(200), value(30), value(320), value((k % 8 + 1) / 8.f), value(k * 100), 0x40102030, new CanvasPropertyPaint(paint), SkRuntimeShaderBuilder(effect)};
    p.effectBuilder.uniform("in_touch") = SkV2{100, 40};
    p.effectBuilder.uniform("in_maxRadius") = 320 * 2.3f;
    p.effectBuilder.uniform("in_hasMask") = 0.f;
    p.effectBuilder.uniform("in_resolutionScale") = SkV2{1 / 640.f, 1 / 60.f};
    p.effectBuilder.uniform("in_noiseScale") = SkV2{2.1f / 640, 2.1f / 60};
    p.effectBuilder.uniform("in_sparkleColor") = SkV4{1, 1, 1, .5f};
    canvas->clipRect(SkRect::MakeWH(640, 60));
    AnimatedRippleDrawable::draw(canvas, p);
}

int queue_test(int count);  // queue.cc

int main(int argc, char** argv) {
    struct sigaction act = {};
    act.sa_sigaction = crashed, act.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &act, 0), sigaction(SIGABRT, &act, 0), sigaction(SIGTRAP, &act, 0), sigaction(SIGBUS, &act, 0);
    void* l = dlopen("libhwui.so", RTLD_NOW);
    if (!l) return printf("%s\n", dlerror()), 1;
    Dl_info info;
    dladdr(dlsym(l, "ABitmap_acquireRef"), &info);
    library = (char*)info.dli_fbase;
    if (!strcmp(argv[1], "queue")) return queue_test(atoi(argv[3]));
    DeviceInfo::setMaxTextureSize(4096);
    const bool fuzz = !strcmp(argv[1], "fuzz"), tap = !strcmp(argv[1], "ripple"), chip = !strcmp(argv[2], "chip");
    const int count = atoi(argv[3]);
    face = SkFontMgr_New_Custom_Empty()->makeFromStream(SkStream::MakeFromFile("/system/fonts/Roboto-Regular.ttf"), 0);
    if (!face) return printf("no font\n"), 1;
    static uint32_t pixels[640 * 360];
    sk_sp<SkSurface> surface;
    sk_sp<GrDirectContext> context;
    const SkImageInfo form = SkImageInfo::MakeN32Premul(640, 360);
    if (chip) {
        context = GrDirectContext::MakeGL(GrGLMakeAssembledGLESInterface(nullptr, gl), GrContextOptions());
        if (!context) return printf("no context\n"), 1;
        surface = SkSurface::MakeFromBackendRenderTarget(context.get(), GrBackendRenderTarget(640, 360, 0, 0, GrGLFramebufferInfo{0, 0x8058}), kBottomLeft_GrSurfaceOrigin, kN32_SkColorType, nullptr, nullptr);
    } else {
        surface = SkSurface::MakeRasterDirectReleaseProc(form, pixels, 640 * 4, [](void*, void*) {}, nullptr, nullptr);
    }
    if (!surface) return printf("no surface\n"), 1;
    SkCanvas* canvas = surface->getCanvas();

    std::string program;
    if (tap) {
        FILE* f = fopen("/bench/ripple.sksl", "r");
        for (int c; f && (c = getc(f)) != EOF;) program += c;
    }
    Settings* settings = fuzz ? nullptr : new Settings();
    alignas(TreeInfo) static char room[sizeof(TreeInfo)];
    int64_t generation = 1;
    for (int k = 0; k < count; k++) {
        static View* root;
        if (fuzz && k % 4) {  // the same tree again, some of it changed
            for (int n = rnd(3); n--;) {
                View* v = all[rnd(all.size())];
                RenderProperties& p = v->node->mutateStagingProperties();
                if (rnd(2)) p.offsetTopBottom(rnd(9)), v->dirty();
                else if (rnd(2)) p.setTranslationX(part(9)), v->dirty();
                else if (rnd(2)) p.setAlpha(rnd(5) / 4.f), v->dirty();
                else v->record([&](Recorder& c) { content(c, 0, v->w, v->h); });
            }
            if (!icons.empty() && rnd(2)) change(icons[rnd(icons.size())], true);
            if (!icons.empty() && rnd(2)) all[rnd(all.size())]->record([&](Recorder& c) { change(icons[0], false), c.list->appendVD(icons[0], SkMatrix()); });  // it only turns out to be changed when hwui takes over the new list
        } else if (fuzz) {
            all.clear(), icons.clear();
            seed = k * 7919 + 1;
            receiver = false;
            root = new View(0, 0, 640, 360);
            root->node->makeRoot();
            root->record([&](Recorder& c) { c.mRecorder.drawColor(0xffeeeeee, SkBlendMode::kSrcOver); for (int i = 3; i--;) c.drawRenderNode(anything(4, 600, 330)->node.get()); });
        } else {
            settings->next(k);
            if (!root) root = settings->root, root->node->makeRoot();
        }
        syscall(__NR_getppid, library + (getenv("STUBS_AT") ? strtoul(getenv("STUBS_AT"), 0, 16) : 0));  // where the code for NEON instructions is; tells a plugin of the emulator that the painting thread begins with a picture
        if (tap) {
            canvas->save();
            canvas->clear(0xffeeeeee);
            ripple(canvas, program.c_str(), k);
            canvas->restore();
        }
        static char context[1 << 16];  // without a window: hwui says then that it is as large as can be
        TreeInfo& tree = *new (room) TreeInfo(TreeInfo::MODE_FULL, *(renderthread::CanvasContext*)context);
        tree.prepareTextures = false;
        DamageAccumulator damage;
        tree.mode = TreeInfo::MODE_FULL, tree.runAnimations = true, tree.damageAccumulator = &damage, tree.damageGenerationId = ++generation, tree.disableForceDark = 1;
        if (!tap) root->node->prepareTree(tree);
        unsigned seen = 0;  // for which icons hwui says that their change will be drawn
        for (unsigned i = 0; i < icons.size(); i++) seen |= icons[i]->mWillBeConsumed << i, icons[i]->mWillBeConsumed = icons[i]->mCache.dirty = false;
        SkRect dirty;
        damage.finish(&dirty);
        canvas->save();
        canvas->androidFramework_setDeviceClipRestriction(fuzz && rnd(2) ? SkIRect::MakeXYWH(rnd(300), rnd(100), 300, 200) : SkIRect::MakeWH(640, 360));
        if (!tap) {
            RenderNodeDrawable d(root->node.get(), canvas);
            d.draw(canvas);
        }
        canvas->restore();
        if (chip) {
            surface->flushAndSubmit();
        } else {
            uint64_t sum = 14695981039346656037ull;
            for (int i = 0; i < 640 * 360; i++) sum = (sum ^ pixels[i]) * 1099511628211ull;
            printf("%d %016llx damage %g %g %g %g icons %x\n", k, (unsigned long long)sum, dirty.fLeft, dirty.fTop, dirty.fRight, dirty.fBottom, seen);
            if (argc > 4 && k == count - 1) {
                FILE* f = fopen(argv[4], "wb");
                fprintf(f, "P6 640 360 255\n");
                for (int i = 0; i < 640 * 360; i++) fwrite(pixels + i, 1, 3, f);
                fclose(f);
            }
        }
    }
    printf("%d pictures\n", count);
    where();
    fflush(stdout);
    _exit(0);
}
