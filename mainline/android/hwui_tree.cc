// Draws the tree of an app's views with less work.
//
// Android keeps a node with a list of drawings for each view, also for those that only hold others. hwui saves the state of Skia's canvas, moves it, cuts it to the view and restores it at each of them,
// which costs far more than the few drawings do: scrolling through Settings spent about a third of the painting thread's time on that. The functions here go through the tree with a shift and a
// rectangle of their own, and touch the canvas only before something is drawn, and then only as far as it differs from the last time. A drawing that lies inside of its view needs no clip at all.
// What is not a plain view (turned, see-through, with round corners, a shadow or a layer) goes the way it always went. The pixels are the same.
//
// tools/android_hooks.py puts this into libhwui.so, see hwui_cpu.cc for the names. Compiled with hwui's own headers of LineageOS 20. tools/hwui_bench.cc compares the pixels and counts the work.
// The property debug.hwui.a5100_tree=0 turns it off for programs that start then.
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>
#include <future>
#include <map>
#include <mutex>
#include <queue>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>
#pragma GCC visibility push(hidden)
#define private public
#define protected public
#include "DamageAccumulator.h"
#include "RenderNode.h"
#include "TreeInfo.h"
#include "VectorDrawable.h"
#include "pipeline/skia/ReorderBarrierDrawables.h"
#include "pipeline/skia/RenderNodeDrawable.h"
#include "pipeline/skia/SkiaDisplayList.h"
#undef private
#undef protected
#include "SkTextBlob.h"
#include "SkRRect.h"
#include "SkRegion.h"

using namespace android;
using namespace android::uirenderer;
using namespace android::uirenderer::skiapipeline;

#define NAME_(kind, name) __asm__(#kind "__" #name)
#define NAME(kind, name) NAME_(kind, name)

// The operations of a list, as RecordingCanvas.cpp writes them
enum Type : uint8_t {
#define X(T) T,
#include "DisplayListOps.in"
#undef X
};
struct Op { uint32_t type : 8, skip : 24; };
struct TranslateOp : Op { float dx, dy; };
struct ClipRectOp : Op { SkRect rect; SkClipOp op; bool aa; };
struct DrawableOp : Op { SkDrawable* drawable; SkMatrix matrix; };
struct TextOp : Op { const SkTextBlob* blob; float x, y; SkPaint paint; };
struct RectOp : Op { SkRect rect; SkPaint paint; };
struct RRectOp : Op { SkRRect rrect; SkPaint paint; };
struct PathOp : Op { SkPath path; SkPaint paint; };
struct ImageOp : Op { const SkImage* image; float x, y; SkSamplingOptions sampling; SkPaint paint; };
struct ImageRectOp : Op { const SkImage* image; SkRect from, to; SkSamplingOptions sampling; SkPaint paint; };
struct LatticeOp : Op { const SkImage* image; int xs, ys, fs; SkIRect from; SkRect to; SkFilterMode filter; SkPaint paint; };
struct VectorOp : Op { void* root; SkRect bounds; };

void draw_list(const DisplayListData*, SkCanvas*) NAME(hook, _ZNK7android10uirenderer15DisplayListData4drawEP8SkCanvas);
void draw_node(const RenderNodeDrawable*, SkCanvas*) NAME(hook, _ZNK7android10uirenderer12skiapipeline18RenderNodeDrawable9forceDrawEP8SkCanvas);

// RenderNodeDrawable::drawBackwardsProjectedNodes(). It does not use this, and the linker that optimized the library took it away.
void draw_projected(SkCanvas*, const SkiaDisplayList&, int level) __asm__("_ZNK7android10uirenderer12skiapipeline18RenderNodeDrawable27drawBackwardsProjectedNodesEP8SkCanvasRKNS1_15SkiaDisplayListEi");

// The table with a function for each type of operation. Behind the code of the function that draw_list() replaces is its distance.
typedef void (*Draw)(const Op*, SkCanvas*, const SkMatrix& at_start);
extern const char replaced[] __asm__("_ZNK7android10uirenderer15DisplayListData4drawEP8SkCanvas");
static inline const Draw* functions() {
    const char* code = (const char*)((uintptr_t)replaced & ~1);
    return (const Draw*)(code + 0x58 + *(const int*)(code + 0x94));
}
static inline void really(const Op* o, SkCanvas* c, const SkMatrix& at_start) { functions()[o->type](o, c, at_start); }
static inline const Op* after(const Op* o) { return (const Op*)((const char*)o + o->skip); }

// What a drawable is, by its function onDraw()
extern const char node_draws[] __asm__("_ZN7android10uirenderer12skiapipeline18RenderNodeDrawable6onDrawEP8SkCanvas");
extern const char start_draws[] __asm__("_ZN7android10uirenderer12skiapipeline27StartReorderBarrierDrawable6onDrawEP8SkCanvas");
extern const char end_draws[] __asm__("_ZN7android10uirenderer12skiapipeline25EndReorderBarrierDrawable6onDrawEP8SkCanvas");
static inline bool is(uintptr_t draws, const char* what) { return !((draws ^ (uintptr_t)what) & ~1); }
static inline uintptr_t draws(const SkDrawable* d) {
    union { void (SkDrawable::*function)(SkCanvas*); uintptr_t place; } u = {&SkDrawable::onDraw};
    return *(const uintptr_t*)(*(const char* const*)d + u.place);
}

struct Place {  // where something draws: moved by x and y, inside of clip
    float x, y;
    SkIRect clip;
};

static inline bool zero(float f) { return f <= 0.001f && f >= -0.001f; }
static inline int below(float f) { int i = (int)f; return i - (i > f); }  // floor
static inline int above(float f) { int i = (int)f; return i + (i < f); }
static inline bool meet(const SkIRect& a, const SkIRect& b) { return a.fLeft < b.fRight && b.fLeft < a.fRight && a.fTop < b.fBottom && b.fTop < a.fBottom; }
static inline bool holds(const SkIRect& a, const SkIRect& b) { return a.fLeft <= b.fLeft && a.fTop <= b.fTop && a.fRight >= b.fRight && a.fBottom >= b.fBottom; }
static inline bool is_shift(const SkMatrix& m) { return !(m.getType() & ~SkMatrix::kTranslate_Mask); }

// Skia cuts to whole points, too, if the edges are not to be smooth.
static inline bool cut(Place& p, float left, float top, float right, float bottom) {
    int l = below(left + p.x + 0.5f), t = below(top + p.y + 0.5f), r = below(right + p.x + 0.5f), b = below(bottom + p.y + 0.5f);
    if (l > p.clip.fLeft) p.clip.fLeft = l;
    if (t > p.clip.fTop) p.clip.fTop = t;
    if (r < p.clip.fRight) p.clip.fRight = r;
    if (b < p.clip.fBottom) p.clip.fBottom = b;
    return p.clip.fLeft < p.clip.fRight && p.clip.fTop < p.clip.fBottom;
}

// Can this node be drawn with nothing but a shift and a clip?
static inline bool plain(const RenderNodeDrawable* d, const RenderNode* n) {
    const RenderProperties& p = n->mProperties;
    const auto& f = p.mPrimitiveFields;
    const SkMatrix* m = p.mComputedFields.mTransformMatrix;
    return !d->mProjectedDisplayList && f.mAlpha >= 1 && !p.mStaticMatrix && !p.mAnimationMatrix && (!m || is_shift(*m)) && !f.mRevealClip.willClip() && !f.mOutline.getShouldClip() &&
           p.mLayerProperties.mType == LayerType::None && !p.mComputedFields.mNeedLayerForFunctors && !p.mLayerProperties.mImageFilter && p.mLayerProperties.mStretchEffect.isEmpty() && !n->mSkiaLayer;
}

struct Walk {
    SkCanvas* const c;
    const int count;     // how many states of the canvas were saved before
    Place at;            // where the canvas is
    const SkIRect all;   // its clip at the beginning
    float outer_x, outer_y;  // its shift outside of the clip that was made last
    bool clipped = false;

    Walk(SkCanvas* canvas, const SkMatrix& m) : c(canvas), count(canvas->save()), at{m.getTranslateX(), m.getTranslateY(), canvas->getDeviceClipBounds()}, all(at.clip) {}
    ~Walk() { c->restoreToCount(count); }

    void move(const Place& p) {
        if (at.x == p.x && at.y == p.y) return;
        c->setMatrix(SkM44::Translate(p.x, p.y));
        at.x = p.x, at.y = p.y;
    }

    void unclip() {
        if (!clipped) return;
        c->restore();
        clipped = false;
        at = {outer_x, outer_y, all};
    }

    void clip(const Place& p) {  // the canvas has no clip of ours
        outer_x = at.x, outer_y = at.y;
        c->save();
        move(p);
        if (p.x == (int)p.x && p.y == (int)p.y) {
            c->clipRect(SkRect::Make(p.clip.makeOffset(-(int)p.x, -(int)p.y)), SkClipOp::kIntersect, false);
        } else {
            c->setMatrix(SkM44());
            c->clipRect(SkRect::Make(p.clip), SkClipOp::kIntersect, false);
            c->setMatrix(SkM44::Translate(p.x, p.y));
        }
        at.clip = p.clip;
        clipped = true;
    }

    // The canvas as it would be if every step on the way had been made on it
    void exactly(const Place& p) {
        if (at.clip != p.clip) {
            unclip();
            if (p.clip != all) clip(p);
        }
        move(p);
    }

    // For a drawing that touches no more than r. False if nothing of it can be seen.
    bool ready(const Place& p, const SkRect& r, int more) {
        const SkIRect touched = {below(r.fLeft + p.x) - more, below(r.fTop + p.y) - more, above(r.fRight + p.x) + more, above(r.fBottom + p.y) + more};
        if (!meet(touched, p.clip)) return false;
        if (!holds(p.clip, touched)) {
            exactly(p);
        } else {
            if (!holds(at.clip, touched)) unclip();
            move(p);
        }
        return true;
    }

    void draw(const Op* o, const Place& p, const SkMatrix& at_start) {
        SkRect r;
        const SkPaint* paint = nullptr;
        int more = 0;
        switch (o->type) {
            case DrawTextBlob: {
                const TextOp* t = (const TextOp*)o;
                r = t->blob->bounds().makeOffset(t->x, t->y), paint = &t->paint, more = 1;
                break;
            }
            case DrawRect: case DrawOval: r = ((const RectOp*)o)->rect, paint = &((const RectOp*)o)->paint; break;
            case DrawRRect: r = ((const RRectOp*)o)->rrect.rect(), paint = &((const RRectOp*)o)->paint; break;
            case DrawPath: {
                const PathOp* t = (const PathOp*)o;
                if (t->path.isInverseFillType()) goto anywhere;
                r = t->path.getBounds(), paint = &t->paint;
                break;
            }
            case DrawImage: {
                const ImageOp* t = (const ImageOp*)o;
                r = SkRect::MakeXYWH(t->x, t->y, t->image->width(), t->image->height()), paint = &t->paint;
                break;
            }
            case DrawImageRect: r = ((const ImageRectOp*)o)->to, paint = &((const ImageRectOp*)o)->paint; break;
            case DrawImageLattice: r = ((const LatticeOp*)o)->to, paint = &((const LatticeOp*)o)->paint; break;
            case DrawVectorDrawable: r = ((const VectorOp*)o)->bounds; break;
            default: goto anywhere;
        }
        if (paint) {
            SkRect storage;
            if (!paint->canComputeFastBounds()) goto anywhere;
            r = paint->computeFastBounds(r, &storage);
        }
        if (!r.isFinite()) goto anywhere;
        if (ready(p, r, more)) really(o, c, at_start);
        return;
    anywhere:
        exactly(p);
        really(o, c, at_start);
    }

    // of: the list as its node knows it, and outline: that of its node. Null if drawContent() has taken care of what those are for.
    void list(const DisplayListData* d, const Place& start, SkiaDisplayList* of, const Outline* outline) {
        const Op *o = (const Op*)d->fBytes.get(), *end = (const Op*)(d->fBytes.get() + d->fUsed);
        Place p = start, saved[6];
        int depth = 0;
        bool visible = true, lifted = false;  // lifted: views between the last two marks are higher or lower than the others
        for (; o < end; o = after(o)) switch (o->type) {
            case Save:
                if (depth == 6) return rest(o, end, p, saved, depth, start, of, outline);
                saved[depth++] = p;
                break;
            case Restore:
                if (depth) p = saved[--depth];
                visible = p.clip.fLeft < p.clip.fRight && p.clip.fTop < p.clip.fBottom;
                break;
            case Translate:
                p.x += ((const TranslateOp*)o)->dx, p.y += ((const TranslateOp*)o)->dy;
                break;
            case ClipRect: {
                const ClipRectOp* t = (const ClipRectOp*)o;
                const SkRect& r = t->rect;
                bool whole = r.fLeft == (int)r.fLeft && r.fTop == (int)r.fTop && r.fRight == (int)r.fRight && r.fBottom == (int)r.fBottom && r.fLeft <= r.fRight && r.fTop <= r.fBottom;
                if (t->op != SkClipOp::kIntersect || !whole || (t->aa && (p.x != (int)p.x || p.y != (int)p.y))) return rest(o, end, p, saved, depth, start, of, outline);
                visible = cut(p, r.fLeft, r.fTop, r.fRight, r.fBottom);
                break;
            }
            case SaveLayer: case SaveBehind: case Concat: case SetMatrix: case Scale: case ClipPath: case ClipRRect: case ClipRegion: case ResetClip: case DrawBehind: case DrawWebView:
                return rest(o, end, p, saved, depth, start, of, outline);
            case DrawDrawable: {
                if (!visible) break;
                const DrawableOp* t = (const DrawableOp*)o;
                const uintptr_t kind = draws(t->drawable);
                if (is(kind, node_draws)) {
                    const RenderNodeDrawable* child = (const RenderNodeDrawable*)t->drawable;
                    if (!is_shift(t->matrix) || !node(child, {p.x + t->matrix.getTranslateX(), p.y + t->matrix.getTranslateY(), p.clip}, false)) as_ever(t, p, start, of, outline);
                } else if (is(kind, start_draws)) {
                    lifted = has_lifted((const StartReorderBarrierDrawable*)t->drawable);
                    if (lifted) as_ever(t, p, start, of, outline);
                } else if (is(kind, end_draws)) {
                    if (lifted) as_ever(t, p, start, of, outline);
                } else {
                    as_ever(t, p, start, of, outline);
                }
                break;
            }
            default:
                if (visible) draw(o, p, SkMatrix::Translate(start.x, start.y));
        }
    }

    static bool has_lifted(const StartReorderBarrierDrawable* s) {
        for (int i = s->mBeginChildIndex; i <= s->mEndChildIndex; i++)
            if (!zero(s->mDisplayList->mChildNodes[i].mRenderNode->mProperties.getZ())) return true;
        return false;
    }

    // What views that are drawn in another order or onto their parents need to know about their parent
    static void tell(SkiaDisplayList* of, const Outline* outline, const Place& start) {
        if (!of) return;
        of->mParentMatrix = SkMatrix::Translate(start.x, start.y);
        of->mProjectedOutline = of->containsProjectionReceiver() ? outline : nullptr;
    }

    void as_ever(const DrawableOp* o, const Place& p, const Place& start, SkiaDisplayList* of, const Outline* outline) {
        tell(of, outline, start);
        exactly(p);
        really(o, c, SkMatrix());
        if (of) of->mProjectedOutline = nullptr;
    }

    // From an operation on that this walk cannot follow: does on the canvas what was saved so far, and then all others as hwui does.
    void rest(const Op* o, const Op* end, const Place& p, const Place* saved, int depth, const Place& start, SkiaDisplayList* of, const Outline* outline) {
        tell(of, outline, start);
        unclip();
        int first = c->save();
        for (int i = 0; i <= depth; i++) {
            const Place& q = i < depth ? saved[i] : p;
            if (i) c->save();
            c->setMatrix(SkM44());
            c->clipRect(SkRect::Make(q.clip), SkClipOp::kIntersect, false);
            c->setMatrix(SkM44::Translate(q.x, q.y));
        }
        for (const SkMatrix m = SkMatrix::Translate(start.x, start.y); o < end; o = after(o)) really(o, c, m);
        c->restoreToCount(first);
        if (of) of->mProjectedOutline = nullptr;
    }

    // False if it has to be drawn as ever. now: also if it is higher or lower than the others
    bool node(const RenderNodeDrawable* d, Place p, bool now) {
        RenderNode* n = d->mRenderNode.get();
        const RenderProperties& r = n->mProperties;
        const auto& f = r.mPrimitiveFields;
        SkiaDisplayList* l = n->mDisplayList.asSkiaDl();
        if (!now && d->mInReorderingSection && !zero(r.getZ())) return true;  // the mark at the end draws it
        if ((!l || l->isEmpty()) && !d->mProjectedDisplayList) return true;
        if (f.mProjectBackwards) return true;  // the view that it is projected onto draws it
        if (!plain(d, n)) return false;
        p.x += f.mLeft, p.y += f.mTop;
        if (const SkMatrix* m = r.mComputedFields.mTransformMatrix) p.x += m->getTranslateX(), p.y += m->getTranslateY();
        if (f.mClippingFlags & CLIP_TO_BOUNDS && !cut(p, 0, 0, f.mWidth, f.mHeight)) return true;
        if (f.mClippingFlags & CLIP_TO_CLIP_BOUNDS && !cut(p, f.mClipBounds.left, f.mClipBounds.top, f.mClipBounds.right, f.mClipBounds.bottom)) return true;
        list(&l->mDisplayList, p, l, &f.mOutline);
        return true;
    }
};

extern "C" int __system_property_get(const char* key, char* value);
static bool wanted() {
    static char value[92];
    if (!value[0] && __system_property_get("debug.hwui.a5100_tree", value) < 1) value[0] = '1';
    return value[0] != '0';
}

void draw_list(const DisplayListData* d, SkCanvas* c) {
    const SkMatrix m = c->getTotalMatrix();
    if (is_shift(m) && wanted()) {
        Walk w(c, m);
        w.list(d, w.at, nullptr, nullptr);
        return;
    }
    const int count = c->save();
    for (const Op *o = (const Op*)d->fBytes.get(), *end = (const Op*)(d->fBytes.get() + d->fUsed); o < end; o = after(o)) really(o, c, m);
    c->restoreToCount(count);
}

// Before each picture hwui looks at every view: did something change, and where on the window does it lie? It keeps a list of the places on the way to a view for that. Here the list is only written when
// a view has changed. For that view, and for one with anything special, the original does the work.
void prepare(RenderNode*, TreeObserver&, TreeInfo&, bool functors_need_layer) NAME(calls, _ZN7android10uirenderer10RenderNode15prepareTreeImplERNS0_12TreeObserverERNS0_8TreeInfoEb);

struct Step {  // on the way to a view: it is moved by its parent, or by itself
    Step* outer;
    const RenderNode* node;
    const SkMatrix* matrix;
    alignas(Matrix4) char room[sizeof(Matrix4)];
    bool written;

    Step(Step* o, const RenderNode* n, const SkMatrix* m) : outer(o), node(n), matrix(m), written(false) {}
    static void write(Step* s, DamageAccumulator* d) {
        if (!s || s->written) return;
        write(s->outer, d);
        if (s->node) d->pushTransform(s->node); else d->pushTransform(new (s->room) Matrix4(*s->matrix));
        s->written = true;
    }
    void leave(DamageAccumulator* d) { if (written) d->popTransform(); }
};

static bool unchanged(const RenderNode* n) {
    if (n->mDirtyPropertyFields || n->mNeedsDisplayListSync || n->mPositionListenerDirty || n->mPositionListener.get() || n->mSkiaLayer) return false;
    const AnimatorManager& a = n->mAnimatorManager;
    if (!a.mAnimators.empty() || !a.mNewAnimators.empty() || a.mCancelAllAnimators) return false;
    const RenderProperties& p = n->mProperties;
    const auto& f = p.mPrimitiveFields;
    const LayerProperties& l = p.mLayerProperties;
    if (l.mType != LayerType::None || l.mImageFilter || !l.mStretchEffect.isEmpty() || p.mComputedFields.mNeedLayerForFunctors || (f.mAlpha < 1 && f.mHasOverlappingRendering)) return false;
    if (f.mClipMayBeComplex || f.mOutline.mShouldClip || f.mRevealClip.willClip() || p.mAnimationMatrix || p.mStaticMatrix) return false;
    if (const SkMatrix* m = p.mComputedFields.mTransformMatrix) if (!m->isScaleTranslate()) return false;
    const SkiaDisplayList* d = n->mDisplayList.asSkiaDl();
    if (!d) return true;
    if (!d->mMutableImages.empty() || !d->mAnimatedImages.empty() || !d->mChildFunctors.empty()) return false;
    if (!d->mVectorDrawables.empty() && !d->mChildNodes.empty()) return false;  // a view in it can have the same icon and change it on the way
    for (const auto& v : d->mVectorDrawables) if (v.first->isDirty()) return false;
    return true;
}

// hwui asks for the size of the window before each picture, and the window only answers when the picture before has been handed over (hwui_queue.cc): the painting thread waited for that. The size is only needed to
// see whether a drawing made of lines (an icon) that has changed lies on the window. So it is asked for when there is one.
SkISize size(const renderthread::CanvasContext&) __asm__("_ZNK7android10uirenderer12renderthread13CanvasContext16getNextFrameSizeEv");
SkISize size_later(const renderthread::CanvasContext&) NAME(calls, _ZNK7android10uirenderer12renderthread13CanvasContext16getNextFrameSizeEv);
static constexpr int LATER = INT32_MIN;

SkISize size_later(const renderthread::CanvasContext& c) { return wanted() ? SkISize{LATER, LATER} : size(c); }

static void need_size(const RenderNode* n, TreeInfo& i) {
    if (i.screenSize.fWidth != LATER) return;
    const AnimatorManager& a = n->mAnimatorManager;
    const bool may_change = n->mNeedsDisplayListSync || !a.mAnimators.empty() || !a.mNewAnimators.empty();  // before the original looks at it
    for (const auto* l : {n->mDisplayList.asSkiaDl(), n->mStagingDisplayList.asSkiaDl()})
        if (l) for (const auto& v : l->mVectorDrawables) if (may_change || v.first->isDirty()) {
            const_cast<SkISize&>(i.screenSize) = size(i.canvasContext);
            return;
        }
}

static void look(RenderNode* n, TreeObserver& o, TreeInfo& i, bool functors_need_layer, Step* outer) {
    if (functors_need_layer || !unchanged(n)) {
        Step::write(outer, i.damageAccumulator);
        need_size(n, i);
        n->prepareTreeImpl(o, i, functors_need_layer);
        return;
    }
    if (n->mDamageGenerationId == i.damageGenerationId) {  // the second time in this tree
        Step::write(outer, i.damageAccumulator);
        i.damageAccumulator->dirty(DIRTY_MIN, DIRTY_MIN, DIRTY_MAX, DIRTY_MAX);
    }
    SkiaDisplayList* d = n->mDisplayList.asSkiaDl();
    bool holes = d && d->mHasHolePunches;
    if (d && !d->mChildNodes.empty()) {
        const bool dark = n->mProperties.mPrimitiveFields.mAllowForceDark;
        if (!dark) i.disableForceDark++;
        Step here(outer, n, nullptr);
        bool projected = false, deeper = false;
        for (RenderNodeDrawable& c : d->mChildNodes) {
            RenderNode* child = c.mRenderNode.get();
            Step step(&here, nullptr, &c.mRecordedTransform);
            i.hasBackwardProjectedNodes = false;
            look(child, o, i, false, &step);
            holes |= child->mHasHolePunches;
            projected |= child->mProperties.mPrimitiveFields.mProjectBackwards;
            deeper |= i.hasBackwardProjectedNodes;
            step.leave(i.damageAccumulator);
        }
        if (d->mProjectionReceiver) {
            d->mProjectionReceiver->mProjectedDisplayList = deeper ? d : nullptr;
            i.hasBackwardProjectedNodes = projected;
        } else {
            i.hasBackwardProjectedNodes = deeper || projected;
        }
        here.leave(i.damageAccumulator);
        if (!dark) i.disableForceDark--;
    } else {
        i.hasBackwardProjectedNodes = false;
    }
    n->mHasHolePunches = holes;
}

void prepare(RenderNode* n, TreeObserver& o, TreeInfo& i, bool functors_need_layer) {
    if (wanted()) look(n, o, i, functors_need_layer, nullptr); else n->prepareTreeImpl(o, i, functors_need_layer);
}

// RenderNodeDrawable::forceDraw(), for the first view of a window and for those that are not plain
void draw_node(const RenderNodeDrawable* d, SkCanvas* c) {
    RenderNode* n = d->mRenderNode.get();
    if ((!d->mProjectedDisplayList && !n->isRenderable()) || (d->mComposeLayer && n->nothingToDraw())) return;
    if (d->mComposeLayer && plain(d, n) && !n->mProperties.getProjectBackwards() && wanted()) {
        const SkMatrix m = c->getTotalMatrix();
        if (is_shift(m)) {
            Walk w(c, m);
            w.node(d, w.at, true);
            return;
        }
    }
    SkiaDisplayList* l = n->mDisplayList.asSkiaDl();
    const int count = c->save();
    const RenderProperties& p = n->mProperties;
    l->mProjectedOutline = l->containsProjectionReceiver() ? &p.getOutline() : nullptr;
    if (!p.getProjectBackwards()) {
        d->drawContent(c);
        if (d->mProjectedDisplayList) {
            c->restoreToCount(count);
            const SkPath* shape = d->mProjectedDisplayList->mProjectedOutline ? d->mProjectedDisplayList->mProjectedOutline->getPath() : nullptr;
            c->save();
            c->setMatrix(d->mProjectedDisplayList->mParentMatrix);
            if (shape) c->clipPath(*shape);
            draw_projected(c, *d->mProjectedDisplayList, 0);
        }
    }
    c->restoreToCount(count);
    l->mProjectedOutline = nullptr;
}
#pragma GCC visibility pop
