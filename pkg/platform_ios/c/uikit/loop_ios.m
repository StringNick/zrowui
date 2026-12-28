#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include "loop_ios.h"

static pthread_mutex_t g_loop_mu = PTHREAD_MUTEX_INITIALIZER;
static CFRunLoopRef g_main_rl = NULL;
static CFRunLoopSourceRef g_wake_source = NULL;
static zr_ios_work_fn g_wake_cb = NULL;
static CFRunLoopTimerRef g_after_timer = NULL;
static zr_ios_work_fn g_after_cb = NULL;
static CFRunLoopTimerRef g_deadline_timer = NULL;
static zr_ios_work_fn g_deadline_cb = NULL;

static void on_wake_source(void *info) {
    (void)info;
    zr_ios_work_fn cb = NULL;
    pthread_mutex_lock(&g_loop_mu);
    cb = g_wake_cb;
    pthread_mutex_unlock(&g_loop_mu);
    if (cb) cb(NULL);
}

static void on_after_timer(CFRunLoopTimerRef timer, void *info) {
    (void)timer;
    (void)info;
    zr_ios_work_fn cb = NULL;
    pthread_mutex_lock(&g_loop_mu);
    cb = g_after_cb;
    if (g_after_timer) {
        CFRunLoopTimerInvalidate(g_after_timer);
        CFRelease(g_after_timer);
        g_after_timer = NULL;
    }
    pthread_mutex_unlock(&g_loop_mu);
    if (cb) cb(NULL);
}

static void on_deadline_timer(CFRunLoopTimerRef timer, void *info) {
    (void)timer;
    (void)info;
    zr_ios_work_fn cb = NULL;
    pthread_mutex_lock(&g_loop_mu);
    cb = g_deadline_cb;
    if (g_deadline_timer) {
        CFRunLoopTimerInvalidate(g_deadline_timer);
        CFRelease(g_deadline_timer);
        g_deadline_timer = NULL;
    }
    pthread_mutex_unlock(&g_loop_mu);
    if (cb) cb(NULL);
}

void zr_ios_loop_register_main(zr_ios_work_fn wake_cb) {
    pthread_mutex_lock(&g_loop_mu);
    g_wake_cb = wake_cb;
    if (!g_main_rl) {
        CFRunLoopRef rl = CFRunLoopGetMain();
        CFRetain(rl);
        g_main_rl = rl;
    }
    if (!g_wake_source) {
        CFRunLoopSourceContext ctx = {0};
        ctx.perform = on_wake_source;
        CFRunLoopSourceRef src = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &ctx);
        if (src) {
            CFRunLoopAddSource(g_main_rl, src, kCFRunLoopCommonModes);
            g_wake_source = src;
        }
    }
    pthread_mutex_unlock(&g_loop_mu);
}

int zr_ios_loop_wake(void) {
    pthread_mutex_lock(&g_loop_mu);
    CFRunLoopRef rl = g_main_rl;
    CFRunLoopSourceRef src = g_wake_source;
    if (rl && src) {
        CFRetain(rl);
        CFRetain(src);
    } else {
        rl = NULL;
        src = NULL;
    }
    pthread_mutex_unlock(&g_loop_mu);
    if (!rl || !src) return 0;
    CFRunLoopSourceSignal(src);
    CFRunLoopWakeUp(rl);
    CFRelease(src);
    CFRelease(rl);
    return 1;
}

typedef struct {
    void *ctx;
    zr_ios_work_fn work;
} zr_ios_dispatch_box;

static void run_dispatch_box(void *raw) {
    zr_ios_dispatch_box *box = (zr_ios_dispatch_box *)raw;
    zr_ios_work_fn work = box->work;
    void *ctx = box->ctx;
    free(box);
    if (work) work(ctx);
}

void zr_ios_main_async(void *ctx, zr_ios_work_fn work) {
    if (!work) return;
    zr_ios_dispatch_box *box = (zr_ios_dispatch_box *)malloc(sizeof(*box));
    if (!box) return;
    box->ctx = ctx;
    box->work = work;
    dispatch_async_f(dispatch_get_main_queue(), box, run_dispatch_box);
}

void zr_ios_main_after(uint64_t delay_ns, void *ctx, zr_ios_work_fn work) {
    if (!work) return;
    zr_ios_dispatch_box *box = (zr_ios_dispatch_box *)malloc(sizeof(*box));
    if (!box) return;
    box->ctx = ctx;
    box->work = work;
    dispatch_time_t when = dispatch_time(DISPATCH_TIME_NOW, (int64_t)delay_ns);
    dispatch_after_f(when, dispatch_get_main_queue(), box, run_dispatch_box);
}

int zr_ios_loop_after(uint32_t ms, zr_ios_work_fn cb) {
    pthread_mutex_lock(&g_loop_mu);
    if (!g_main_rl) {
        pthread_mutex_unlock(&g_loop_mu);
        return 0;
    }
    if (g_after_timer) {
        CFRunLoopTimerInvalidate(g_after_timer);
        CFRelease(g_after_timer);
        g_after_timer = NULL;
    }
    g_after_cb = cb;
    double fire = CFAbsoluteTimeGetCurrent() + ((double)ms / 1000.0);
    CFRunLoopTimerRef t = CFRunLoopTimerCreate(kCFAllocatorDefault, fire, 0.0, 0, 0, on_after_timer, NULL);
    if (!t) {
        pthread_mutex_unlock(&g_loop_mu);
        return 0;
    }
    g_after_timer = t;
    CFRunLoopAddTimer(g_main_rl, t, kCFRunLoopCommonModes);
    pthread_mutex_unlock(&g_loop_mu);
    return 1;
}

void zr_ios_loop_after_cancel(void) {
    pthread_mutex_lock(&g_loop_mu);
    if (g_after_timer) {
        CFRunLoopTimerInvalidate(g_after_timer);
        CFRelease(g_after_timer);
        g_after_timer = NULL;
    }
    g_after_cb = NULL;
    pthread_mutex_unlock(&g_loop_mu);
}

void zr_ios_loop_deadline_arm(uint32_t ms, zr_ios_work_fn cb) {
    pthread_mutex_lock(&g_loop_mu);
    if (!g_main_rl) {
        pthread_mutex_unlock(&g_loop_mu);
        return;
    }
    if (g_deadline_timer) {
        CFRunLoopTimerInvalidate(g_deadline_timer);
        CFRelease(g_deadline_timer);
        g_deadline_timer = NULL;
    }
    g_deadline_cb = cb;
    double fire = CFAbsoluteTimeGetCurrent() + ((double)ms / 1000.0);
    CFRunLoopTimerRef t = CFRunLoopTimerCreate(kCFAllocatorDefault, fire, 0.0, 0, 0, on_deadline_timer, NULL);
    if (t) {
        g_deadline_timer = t;
        CFRunLoopAddTimer(g_main_rl, t, kCFRunLoopCommonModes);
    }
    pthread_mutex_unlock(&g_loop_mu);
}

void zr_ios_loop_deadline_cancel(void) {
    pthread_mutex_lock(&g_loop_mu);
    if (g_deadline_timer) {
        CFRunLoopTimerInvalidate(g_deadline_timer);
        CFRelease(g_deadline_timer);
        g_deadline_timer = NULL;
    }
    g_deadline_cb = NULL;
    pthread_mutex_unlock(&g_loop_mu);
}

void zr_ios_loop_pump_once(double seconds) {
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, true);
}
