// macOS main-loop stall watchdog shim (see stall.h). ARC is not needed: only CoreFoundation and pthreads.
#include "stall.h"
#include <CoreFoundation/CoreFoundation.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <time.h>

static struct {
    zs_hooks hooks;
    CFRunLoopObserverRef after;
    CFRunLoopObserverRef before;
    CFRunLoopSourceRef stale;
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool stop;
    bool running;
} g = { .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };

// The main thread is at work; the timer thread sleeps without a time. Each is written before the other is read, so one side always sees the other.
static _Atomic bool busy, resting, wake_once;

static void observe(CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info) {
    (void)observer;
    (void)info;
    // BeforeTimers fires at the start of every iteration, including one that handled a source or found a main-queue message pending and so
    // skipped both waiting activities; it restarts the busy stretch there. AfterWaiting is kept so a stretch begins at the wake itself.
    if (activity == kCFRunLoopAfterWaiting || activity == kCFRunLoopBeforeTimers) {
        g.hooks.on_busy(g.hooks.user);
        atomic_store(&busy, true);
        if (atomic_load(&resting)) {
            pthread_mutex_lock(&g.mu); // held by the timer thread only for a few instructions
            atomic_store(&resting, false);
            pthread_cond_signal(&g.cv);
            pthread_mutex_unlock(&g.mu);
        }
    } else if (activity == kCFRunLoopBeforeWaiting) {
        g.hooks.on_idle(g.hooks.user);
        atomic_store(&busy, false);
    }
}

static void stale_perform(void *info) {
    (void)info;
    if (g.hooks.on_stale) g.hooks.on_stale(g.hooks.user);
}

static void *watch(void *arg) {
    (void)arg;
    uint32_t quiet = 0;
    pthread_mutex_lock(&g.mu);
    while (!g.stop) {
        atomic_store_explicit(&wake_once, false, memory_order_seq_cst);
        pthread_mutex_unlock(&g.mu);
        g.hooks.on_tick(g.hooks.user);
        pthread_mutex_lock(&g.mu);
        if (g.stop) break;
        if (atomic_load_explicit(&wake_once, memory_order_seq_cst)) continue;
        quiet = atomic_load(&busy) ? 0 : quiet + 1;
        if (g.hooks.rest_after && quiet >= g.hooks.rest_after) {
            // An app that waits for the person costs nothing: no timer until the next turn of the loop (or a zs_wake).
            for (;;) {
                atomic_store_explicit(&resting, true, memory_order_seq_cst);
                if (atomic_load_explicit(&busy, memory_order_seq_cst) ||
                    atomic_load_explicit(&wake_once, memory_order_seq_cst)) {
                    atomic_store_explicit(&resting, false, memory_order_seq_cst);
                }
                while (atomic_load_explicit(&resting, memory_order_seq_cst) && !g.stop) {
                    pthread_cond_wait(&g.cv, &g.mu);
                }
                if (g.stop || atomic_load_explicit(&busy, memory_order_seq_cst) ||
                    atomic_load_explicit(&wake_once, memory_order_seq_cst)) break;
            }
            quiet = 0;
            if (g.stop) break;
            if (atomic_load_explicit(&wake_once, memory_order_seq_cst)) continue;
        }
        struct timespec rel = { .tv_sec = g.hooks.period_ms / 1000, .tv_nsec = (long)(g.hooks.period_ms % 1000) * 1000000L };
        pthread_cond_timedwait_relative_np(&g.cv, &g.mu, &rel); // woken early only by zs_stop; a timeout or a spurious wake just ticks again
    }
    pthread_mutex_unlock(&g.mu);
    return NULL;
}

int zs_is_running(void) {
    return g.running ? 1 : 0;
}

int zs_start(const zs_hooks *hooks) {
    if (!pthread_main_np()) return ZSTALL_NOT_MAIN;
    if (g.running) return ZSTALL_RUNNING;
    if (!hooks || !hooks->on_busy || !hooks->on_idle || !hooks->on_tick || hooks->period_ms == 0) return ZSTALL_FAILED;
    g.hooks = *hooks;
    g.stop = false;
    atomic_store(&busy, false);
    atomic_store(&resting, false);
    atomic_store(&wake_once, false);
    CFRunLoopObserverContext none = { 0, NULL, NULL, NULL, NULL };
    g.after = CFRunLoopObserverCreate(kCFAllocatorDefault, kCFRunLoopAfterWaiting | kCFRunLoopBeforeTimers, true, LONG_MIN, observe, &none);
    g.before = CFRunLoopObserverCreate(kCFAllocatorDefault, kCFRunLoopBeforeWaiting, true, LONG_MAX, observe, &none);
    if (!g.after || !g.before) {
        if (g.after) CFRelease(g.after);
        if (g.before) CFRelease(g.before);
        g.after = g.before = NULL;
        return ZSTALL_FAILED;
    }
    g.stale = NULL;
    if (hooks->on_stale) {
        // A version 0 source: signalled from the timer thread, performed by the main thread. A source that cannot be made leaves stale reports to the
        // metrics and the stderr lines (the watchdog itself runs). Made before the thread, which is the only caller of zs_signal_stale.
        CFRunLoopSourceContext sc = { .version = 0, .info = NULL, .perform = stale_perform };
        g.stale = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &sc);
    }
    if (pthread_create(&g.thread, NULL, watch, NULL) != 0) {
        CFRelease(g.after);
        CFRelease(g.before);
        g.after = g.before = NULL;
        if (g.stale) CFRelease(g.stale);
        g.stale = NULL;
        return ZSTALL_FAILED;
    }
    CFRunLoopAddObserver(CFRunLoopGetMain(), g.after, kCFRunLoopCommonModes);
    CFRunLoopAddObserver(CFRunLoopGetMain(), g.before, kCFRunLoopCommonModes);
    if (g.stale) CFRunLoopAddSource(CFRunLoopGetMain(), g.stale, kCFRunLoopCommonModes);
    g.running = true;
    return ZSTALL_OK;
}

int zs_stop(void) {
    if (!pthread_main_np()) return ZSTALL_NOT_MAIN;
    if (!g.running) return ZSTALL_OK;
    CFRunLoopRemoveObserver(CFRunLoopGetMain(), g.after, kCFRunLoopCommonModes);
    CFRunLoopRemoveObserver(CFRunLoopGetMain(), g.before, kCFRunLoopCommonModes);
    CFRelease(g.after);
    CFRelease(g.before);
    g.after = g.before = NULL;
    pthread_mutex_lock(&g.mu);
    g.stop = true;
    pthread_cond_signal(&g.cv);
    pthread_mutex_unlock(&g.mu);
    pthread_join(g.thread, NULL);
    if (g.stale) { // after the join: the timer thread no longer signals it
        CFRunLoopRemoveSource(CFRunLoopGetMain(), g.stale, kCFRunLoopCommonModes);
        CFRunLoopSourceInvalidate(g.stale);
        CFRelease(g.stale);
        g.stale = NULL;
    }
    g.running = false;
    return ZSTALL_OK;
}

void zs_signal_stale(void) {
    // Called only from on_tick, i.e. while the timer thread runs; zs_stop releases the source after joining that thread.
    CFRunLoopSourceRef src = g.stale;
    if (!src) return;
    CFRunLoopSourceSignal(src);
    CFRunLoopWakeUp(CFRunLoopGetMain());
}

void zs_wake(void) {
    atomic_store_explicit(&wake_once, true, memory_order_seq_cst);
    if (atomic_load_explicit(&resting, memory_order_seq_cst)) {
        pthread_mutex_lock(&g.mu);
        atomic_store_explicit(&resting, false, memory_order_seq_cst);
        pthread_cond_signal(&g.cv);
        pthread_mutex_unlock(&g.mu);
    }
}
