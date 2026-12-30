// A finished picture goes to SurfaceFlinger on a thread of its own.
//
// eglSwapBuffers() ends with queueBuffer(), and that packs the picture into a message for SurfaceFlinger and sends it: 3 ms on the camera, in which the painting thread could already work on the next
// picture. It is the thread that everything waits for, and there are four processors. Now a second thread does that part. Whatever else the painting thread wants from the window waits until it is
// done, so the window sees the same calls in the same order. Mesa does not look at the answer of queueBuffer().
// After each picture hwui also asks when an earlier one was on the screen, if somebody listens to its statistics. The window answers that only when queueBuffer() is done, so the second thread asks in advance.
// Only for windows on the screen: who draws into an ImageReader may look for the picture as soon as the painting thread is ready.
// debug.hwui.a5100_queue=0 turns this off, for windows that open then.
#include <pthread.h>
#include <sys/resource.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include <mutex>
#include <system/window.h>
#include <apex/window.h>
#define private public
#include "renderthread/ReliableSurface.h"
#undef private

using android::uirenderer::renderthread::ReliableSurface;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t begin, end;
    pthread_t thread;
    bool started, busy;
    void (*attach)(const char*);  // makes a thread known to Java. SurfaceFlinger's answers and those who wait for a certain picture are called from queueBuffer()
    ANativeWindow_queueBufferFn queue;
    ANativeWindow* window;
    ANativeWindowBuffer* buffer;
    int fence;
    int64_t asked, waited, took;  // ns: when the painting thread last asked for a buffer, how long that took, and how long queueBuffer() took
    ANativeWindow* asker;  // the window whose pictures' times are asked for, the picture that comes next, and what its last answers were
    ANativeWindow_performFn ask;
    uint64_t next;
    struct { uint64_t picture; int64_t time; int result; } shown[4];
} job;

extern "C" int64_t systemTime(int clock);  // of libutils
static int64_t now() { return systemTime(CLOCK_MONOTONIC); }

static int call(ANativeWindow* w, ANativeWindow_performFn f, int what, ...) {
    va_list more;
    va_start(more, what);
    int result = f(w, what, more);
    va_end(more);
    return result;
}

static void forget() {
    pthread_mutex_lock(&job.lock);
    job.asker = nullptr;  // then the next question clears the answers
    pthread_mutex_unlock(&job.lock);
}

// When was the picture on the screen that the painting thread asks for after its next one? An answer that can still change is not kept, then the painting thread waits and asks for itself.
static void look_ahead(ANativeWindow* w) {
    pthread_mutex_lock(&job.lock);
    uint64_t picture = job.asker == w ? job.next : 0;
    if (picture && job.shown[picture % 4].picture == picture) picture++;  // it has not asked for the last one yet
    ANativeWindow_performFn ask = job.ask;
    pthread_mutex_unlock(&job.lock);
    if (!picture) return;
    int64_t time = 0, *no = nullptr;
    int result = call(w, ask, NATIVE_WINDOW_GET_FRAME_TIMESTAMPS, picture, no, no, no, no, no, no, &time, no, no);
    if (result ? result != -EINVAL : time == NATIVE_WINDOW_TIMESTAMP_PENDING) return;  // EINVAL: this screen never tells
    pthread_mutex_lock(&job.lock);
    if (job.asker == w) job.shown[picture % 4] = {picture, time, result};
    pthread_mutex_unlock(&job.lock);
}

static bool known(ANativeWindow* w, ANativeWindow_performFn f, va_list more, int* result) {
    va_list all;
    va_copy(all, more);
    uint64_t picture = va_arg(all, uint64_t);
    int64_t *to[9], *time;
    int others = 0;
    for (auto& x : to) x = va_arg(all, int64_t*), others += x != nullptr;
    va_end(all);
    if (!(time = to[6]) || others != 1) return false;
    pthread_mutex_lock(&job.lock);
    if (job.asker != w) memset(job.shown, 0, sizeof job.shown);  // each window, and each new surface of one, counts its own pictures
    const auto& s = job.shown[picture % 4];
    bool yes = picture && s.picture == picture;
    if (yes) *time = s.time, *result = s.result;
    job.asker = w, job.ask = f, job.next = picture + 1;
    pthread_mutex_unlock(&job.lock);
    return yes;
}

static void* work(void*) {
    if (job.attach) job.attach("RenderQueue");
    setpriority(PRIO_PROCESS, 0, -10);  // like the painting thread of the program in front
    pthread_mutex_lock(&job.lock);
    for (;;) {
        while (!job.busy) pthread_cond_wait(&job.begin, &job.lock);
        pthread_mutex_unlock(&job.lock);
        int64_t begin = now();
        job.queue(job.window, job.buffer, job.fence);
        int64_t took = now() - begin;
        look_ahead(job.window);
        job.buffer->common.decRef(&job.buffer->common);
        ANativeWindow_release(job.window);
        pthread_mutex_lock(&job.lock);
        job.took = took;
        __atomic_store_n(&job.busy, false, __ATOMIC_RELEASE);
        pthread_cond_signal(&job.end);
    }
}

static void settle() {
    if (!__atomic_load_n(&job.busy, __ATOMIC_ACQUIRE) || pthread_equal(pthread_self(), job.thread)) return;
    pthread_mutex_lock(&job.lock);
    while (job.busy) pthread_cond_wait(&job.end, &job.lock);
    pthread_mutex_unlock(&job.lock);
}

static int cancel(ANativeWindow* w, ANativeWindow_cancelBufferFn f, void* s, ANativeWindowBuffer* b, int fence) { return settle(), ReliableSurface::hook_cancelBuffer(w, f, s, b, fence); }
static int dequeue(ANativeWindow* w, ANativeWindow_dequeueBufferFn f, void* s, ANativeWindowBuffer** b, int* fence) {
    settle();
    job.asked = now();
    int result = ReliableSurface::hook_dequeueBuffer(w, f, s, b, fence);
    job.waited = now() - job.asked;
    return result;
}

static int perform(ANativeWindow* w, ANativeWindow_performFn f, void* s, int what, va_list more) {
    // Asked right after each picture for the statistics. The window would only answer when queueBuffer() is done.
    int64_t* answer = what == NATIVE_WINDOW_GET_LAST_DEQUEUE_START ? &job.asked : what == NATIVE_WINDOW_GET_LAST_DEQUEUE_DURATION ? &job.waited : what == NATIVE_WINDOW_GET_LAST_QUEUE_DURATION ? &job.took : nullptr;
    if (answer) {
        *va_arg(more, int64_t*) = *answer;
        return 0;
    }
    int result;
    if (what == NATIVE_WINDOW_GET_FRAME_TIMESTAMPS && known(w, f, more, &result)) return result;
    settle();
    if (what == NATIVE_WINDOW_ENABLE_FRAME_TIMESTAMPS) forget();
    return ReliableSurface::hook_perform(w, f, s, what, more);
}

static int query(const ANativeWindow* w, ANativeWindow_queryFn f, void* s, int what, int* value) { return settle(), ReliableSurface::hook_query(w, f, s, what, value); }

static int later(ANativeWindow* w, ANativeWindowBuffer* b, int fence);
static ANativeWindow_queueBufferFn really;  // the same for all windows

static int queue(ANativeWindow* w, ANativeWindow_queueBufferFn f, void* s, ANativeWindowBuffer* b, int fence) {
    settle();
    really = f;
    return ReliableSurface::hook_queueBuffer(w, later, s, b, fence);
}

static int later(ANativeWindow* w, ANativeWindowBuffer* b, int fence) {
    if (!job.started && pthread_create(&job.thread, nullptr, work, nullptr)) return really(w, b, fence);
    job.started = true;
    ANativeWindow_acquire(w);
    b->common.incRef(&b->common);
    pthread_mutex_lock(&job.lock);
    job.queue = really; job.window = w; job.buffer = b; job.fence = fence;
    job.busy = true;
    pthread_cond_signal(&job.begin);
    pthread_mutex_unlock(&job.lock);
    return 0;
}

extern "C" int __system_property_get(const char* key, char* value);

extern "C" void calls___ZN7android10uirenderer12renderthread15ReliableSurface4initEv(ReliableSurface* s) {
    ANativeWindow* w = s->mWindow;
    char wanted[92] = "";
    int screen = 0;
    s->init();
    settle();
    forget();
    if ((__system_property_get("debug.hwui.a5100_queue", wanted) > 0 && wanted[0] == '0') || w->query(w, NATIVE_WINDOW_QUEUES_TO_WINDOW_COMPOSER, &screen) || !screen) return;
    ANativeWindow_setCancelBufferInterceptor(w, cancel, s);
    ANativeWindow_setDequeueBufferInterceptor(w, dequeue, s);
    ANativeWindow_setQueueBufferInterceptor(w, queue, s);
    ANativeWindow_setPerformInterceptor(w, perform, s);
    ANativeWindow_setQueryInterceptor(w, query, s);
}

extern "C" ReliableSurface* calls___ZN7android10uirenderer12renderthread15ReliableSurfaceD1Ev(ReliableSurface* s) {
    settle();
    forget();
    s->~ReliableSurface();
    return s;
}

namespace android::uirenderer::renderthread {
struct RenderThread { static void setOnStartHook(void (*)(const char*)); };
}
extern "C" void calls___ZN7android10uirenderer12renderthread12RenderThread14setOnStartHookEPFvPKcE(void (*hook)(const char*)) {
    job.attach = hook;
    android::uirenderer::renderthread::RenderThread::setOnStartHook(hook);
}
