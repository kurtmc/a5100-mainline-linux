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
    int first = 0, surface = 0, asked = 0;  // the first picture of this surface; which surface it is; how often somebody asked when a picture was on the screen

    // Each surface counts its pictures from 1. A picture is on the screen when three more are there, some only with the fourth
    int64_t shown(uint64_t picture) { return taken - first < (int)picture + 3 + (picture % 7 == 3) ? NATIVE_WINDOW_TIMESTAMP_PENDING : surface * 1000 + picture; }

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
    static int act(ANativeWindow* a, int what, va_list more) { Call c(a); 
        if (what == NATIVE_WINDOW_GET_NEXT_FRAME_ID) *va_arg(more, uint64_t*) = c.w->taken;
        if (what == NATIVE_WINDOW_GET_FRAME_TIMESTAMPS) {
            uint64_t picture = va_arg(more, uint64_t);
            for (int i = 0; i < 9; i++) if (auto to = va_arg(more, int64_t*)) *to = i == 6 ? c.w->shown(picture) : 7;
            c.w->asked++;
        }
        return 0;
    }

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
    static Pretended windows[2];
    ReliableSurface* surfaces[2] = {};
    int drawn[2] = {}, until[2] = {}, early = 0, times = 0, waited = 0, other = 0, sum[6] = {};
    for (int k = 0; k < count; k++) {
        if (Pretended::Call::rnd(20) == 0) other = !other;
        Pretended& w = windows[other];
        ReliableSurface*& s = surfaces[other];
        if (drawn[other] == until[other]) {  // the window gets a new surface, often after a few pictures: then the numbers of the pictures come again soon
            if (s) calls___ZN7android10uirenderer12renderthread15ReliableSurfaceD1Ev(s), operator delete(s);  // waits for the last picture
            w.first = drawn[other], w.surface++, until[other] = drawn[other] + 5 + Pretended::Call::rnd(Pretended::Call::rnd(2) ? 5 : 90);
            calls___ZN7android10uirenderer12renderthread15ReliableSurface4initEv(s = new ReliableSurface(&w));
        }
        ANativeWindowBuffer* b;
        int fence, n, now = ++drawn[other];
        uint64_t next = 0;
        int64_t took = -1;
        w.dequeueBuffer(&w, &b, &fence);
        w.queueBuffer(&w, b, fence);
        const bool busy = __atomic_load_n(&job.busy, __ATOMIC_ACQUIRE);
        early += busy;
        if (int64_t shown = 0, acquired = 0, picture = now - w.first - 4; picture > 0) {  // as CanvasContext::reportMetricsWithPresentTime()
            native_window_get_frame_timestamps(&w, picture, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &shown, nullptr, nullptr);
            times++, waited += busy && !__atomic_load_n(&job.busy, __ATOMIC_ACQUIRE);
            if (shown != w.surface * 1000 + picture) w.wrong++;
            if (Pretended::Call::rnd(9) == 0 && (native_window_get_frame_timestamps(&w, picture, nullptr, &acquired, nullptr, nullptr, nullptr, nullptr, &shown, nullptr, nullptr), acquired != 7)) w.wrong++;  // somebody who wants more
        }
        if (w.perform(&w, NATIVE_WINDOW_GET_LAST_QUEUE_DURATION, &took), took < 0) w.wrong++;
        if (Pretended::Call::rnd(3) == 0 && (w.perform(&w, NATIVE_WINDOW_GET_NEXT_FRAME_ID, &next), next != (uint64_t)now)) w.wrong++;
        if (Pretended::Call::rnd(3) == 0 && (w.query(&w, NATIVE_WINDOW_WIDTH, &n), n != now)) w.wrong++;
        if (Pretended::Call::rnd(3) == 0) usleep(Pretended::Call::rnd(200));
    }
    for (int k = 0; k < 2; k++) {
        const Pretended& w = windows[k];
        if (surfaces[k]) calls___ZN7android10uirenderer12renderthread15ReliableSurfaceD1Ev(surfaces[k]);
        sum[0] += w.taken, sum[1] += w.elsewhere, sum[2] += w.wrong, sum[3] += w.refs - 1, sum[4] += w.left[0] + w.left[1] + w.left[2], sum[5] += w.surface;
    }
    printf("%d pictures on %d surfaces of two windows, %d queued by the second thread, %d times the painting thread went on meanwhile, asked %d times when one was shown and waited %d times for that, %d faults, %d references to the windows and %d to pictures left\n",
        sum[0], sum[5], sum[1], early, times, waited, sum[2], sum[3], sum[4]);
    return sum[2] || sum[0] != count || sum[1] != count || !early || waited > times / 2 || sum[3] || sum[4];
}
