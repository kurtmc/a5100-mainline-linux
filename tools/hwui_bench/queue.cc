// hwui_bench queue x COUNT: mainline/android/hwui_queue.cc with a window that pretends to be one on the screen. It is slow at random moments, and notices when two calls overlap, when a picture comes in the wrong
// order, and when a picture or the window is kept or let go once too often.
#include <atomic>
#include <unistd.h>
#include "../../mainline/android/hwui_queue.cc"
#undef private

namespace {
struct Pretended : ANativeWindow {
    void* f[5] = {};
    void* data[5] = {};
    std::atomic<int> refs{1}, inside{0};
    int wrong = 0, given = 0, taken = 0, elsewhere = 0;
    pthread_t painter = pthread_self();
    ANativeWindowBuffer buffers[3];
    int left[3] = {};  // references to the pictures

    struct Call {
        Pretended* w;
        Call(const ANativeWindow* a) : w((Pretended*)a) { if (w->inside++) w->wrong++; if (rnd(4) == 0) usleep(rnd(300)); }
        ~Call() { w->inside--; }
        static unsigned rnd(unsigned n) { static std::atomic<unsigned> s{1}; return ((s = s * 1103515245 + 12345) >> 16) % n; }
    };

    static int take(ANativeWindow* a, ANativeWindowBuffer** b, int* fence) { Call c(a); *b = &c.w->buffers[c.w->given % 3], *fence = c.w->given++; return 0; }
    static int give(ANativeWindow* a, ANativeWindowBuffer* b, int fence) {
        Call c(a);
        if (fence != c.w->taken || b != &c.w->buffers[c.w->taken % 3]) c.w->wrong++;
        c.w->taken++, c.w->elsewhere += !pthread_equal(pthread_self(), c.w->painter);
        return 0;
    }
    static int tell(const ANativeWindow* a, int what, int* v) { Call c(a); *v = what == NATIVE_WINDOW_QUEUES_TO_WINDOW_COMPOSER ? 1 : c.w->taken; return 0; }
    static int act(ANativeWindow* a, int what, va_list more) { Call c(a); if (what == NATIVE_WINDOW_GET_NEXT_FRAME_ID) *va_arg(more, uint64_t*) = c.w->taken; return 0; }

    // As Surface does it: the one who listens gets the function that does it
    static int dequeue(ANativeWindow* a, ANativeWindowBuffer** b, int* fence) { auto w = (Pretended*)a; return w->f[1] ? ((ANativeWindow_dequeueBufferInterceptor)w->f[1])(a, take, w->data[1], b, fence) : take(a, b, fence); }
    static int queue(ANativeWindow* a, ANativeWindowBuffer* b, int fence) { auto w = (Pretended*)a; return w->f[3] ? ((ANativeWindow_queueBufferInterceptor)w->f[3])(a, give, w->data[3], b, fence) : give(a, b, fence); }
    static int query_(const ANativeWindow* a, int what, int* v) { auto w = (Pretended*)a; return w->f[4] ? ((ANativeWindow_queryInterceptor)w->f[4])(a, tell, w->data[4], what, v) : tell(a, what, v); }
    static int perform_(ANativeWindow* a, int what, ...) {
        auto w = (Pretended*)a;
        va_list more;
        va_start(more, what);
        int which = what == NATIVE_WINDOW_SET_CANCEL_INTERCEPTOR ? 0 : what == NATIVE_WINDOW_SET_DEQUEUE_INTERCEPTOR ? 1 : what == NATIVE_WINDOW_SET_PERFORM_INTERCEPTOR ? 2 : what == NATIVE_WINDOW_SET_QUEUE_INTERCEPTOR ? 3 : what == NATIVE_WINDOW_SET_QUERY_INTERCEPTOR ? 4 : -1, result = 0;
        if (which >= 0) { Call c(a); w->f[which] = va_arg(more, void*), w->data[which] = va_arg(more, void*); }
        else result = w->f[2] ? ((ANativeWindow_performInterceptor)w->f[2])(a, act, w->data[2], what, more) : act(a, what, more);
        va_end(more);
        return result;
    }

    Pretended() {
        common.incRef = [](android_native_base_t* b) { ((Pretended*)(ANativeWindow*)b)->refs++; };
        common.decRef = [](android_native_base_t* b) { ((Pretended*)(ANativeWindow*)b)->refs--; };
        dequeueBuffer = dequeue, queueBuffer = queue, query = query_, perform = perform_;
        for (auto& b : buffers) {
            b.common.reserved[0] = this;
            b.common.incRef = [](android_native_base_t* b) { auto w = (Pretended*)b->reserved[0]; __atomic_add_fetch(&w->left[(ANativeWindowBuffer*)b - w->buffers], 1, __ATOMIC_SEQ_CST); };
            b.common.decRef = [](android_native_base_t* b) { auto w = (Pretended*)b->reserved[0]; __atomic_sub_fetch(&w->left[(ANativeWindowBuffer*)b - w->buffers], 1, __ATOMIC_SEQ_CST); };
        }
    }
};
}

int queue_test(int count) {
    static Pretended w;
    ReliableSurface* s = nullptr;
    int early = 0;
    for (int k = 0; k < count; k++) {
        if (k % 97 == 0) {  // the window gets a new surface
            if (s) calls___ZN7android10uirenderer12renderthread15ReliableSurfaceD1Ev(s), operator delete(s);
            calls___ZN7android10uirenderer12renderthread15ReliableSurface4initEv(s = new ReliableSurface(&w));
        }
        ANativeWindowBuffer* b;
        int fence, n;
        uint64_t next = 0;
        int64_t took = -1;
        w.dequeueBuffer(&w, &b, &fence);
        w.queueBuffer(&w, b, fence);
        early += __atomic_load_n(&job.busy, __ATOMIC_ACQUIRE);
        if (w.perform(&w, NATIVE_WINDOW_GET_LAST_QUEUE_DURATION, &took), took < 0) w.wrong++;
        if (Pretended::Call::rnd(3) == 0 && (w.perform(&w, NATIVE_WINDOW_GET_NEXT_FRAME_ID, &next), next != k + 1ull)) w.wrong++;
        if (Pretended::Call::rnd(3) == 0 && (w.query(&w, NATIVE_WINDOW_WIDTH, &n), n != k + 1)) w.wrong++;
        if (Pretended::Call::rnd(3) == 0) usleep(Pretended::Call::rnd(200));
    }
    calls___ZN7android10uirenderer12renderthread15ReliableSurfaceD1Ev(s);
    printf("%d pictures, %d queued by the second thread, %d times the painting thread went on meanwhile, %d faults, %d references to the window and %d to pictures left\n", w.taken, w.elsewhere, early, w.wrong, w.refs.load() - 1, w.left[0] + w.left[1] + w.left[2]);
    return w.wrong || w.taken != count || w.elsewhere != count || !early || w.refs != 1 || w.left[0] || w.left[1] || w.left[2];
}
