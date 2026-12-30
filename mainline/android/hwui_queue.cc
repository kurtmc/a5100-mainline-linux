// A finished picture goes to SurfaceFlinger on a thread of its own.
//
// eglSwapBuffers() ends with queueBuffer(), and that packs the picture into a message for SurfaceFlinger and sends it: 3 ms on the camera, in which the painting thread could already work on the next
// picture. It is the thread that everything waits for, and there are four processors. Now a second thread does that part. Whatever else the painting thread wants from the window waits until it is
// done, so the window sees the same calls in the same order. Mesa does not look at the answer of queueBuffer().
// Only for windows on the screen: who draws into an ImageReader may look for the picture as soon as the painting thread is ready.
// debug.hwui.a5100_queue=0 turns this off, for windows that open then.
#include <pthread.h>
#include <sys/resource.h>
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
} job;

extern "C" int64_t systemTime(int clock);  // of libutils
static int64_t now() { return systemTime(CLOCK_MONOTONIC); }

static void* work(void*) {
    if (job.attach) job.attach("RenderQueue");
    setpriority(PRIO_PROCESS, 0, -10);  // like the painting thread of the program in front
    pthread_mutex_lock(&job.lock);
    for (;;) {
        while (!job.busy) pthread_cond_wait(&job.begin, &job.lock);
        pthread_mutex_unlock(&job.lock);
        int64_t begin = now();
        job.queue(job.window, job.buffer, job.fence);
        job.buffer->common.decRef(&job.buffer->common);
        ANativeWindow_release(job.window);
        pthread_mutex_lock(&job.lock);
        job.took = now() - begin;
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
    settle();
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
    if ((__system_property_get("debug.hwui.a5100_queue", wanted) > 0 && wanted[0] == '0') || w->query(w, NATIVE_WINDOW_QUEUES_TO_WINDOW_COMPOSER, &screen) || !screen) return;
    ANativeWindow_setCancelBufferInterceptor(w, cancel, s);
    ANativeWindow_setDequeueBufferInterceptor(w, dequeue, s);
    ANativeWindow_setQueueBufferInterceptor(w, queue, s);
    ANativeWindow_setPerformInterceptor(w, perform, s);
    ANativeWindow_setQueryInterceptor(w, query, s);
}

extern "C" ReliableSurface* calls___ZN7android10uirenderer12renderthread15ReliableSurfaceD1Ev(ReliableSurface* s) {
    settle();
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
