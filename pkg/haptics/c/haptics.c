// One file for every target: no framework is linked, the classes are looked up in what the app has loaded (AppKit or UIKit).
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

enum { H_NONE, H_SELECTION, H_LEVEL, H_LIGHT, H_MEDIUM, H_HEAVY, H_SUCCESS, H_WARNING, H_FAILURE, H_COUNT };
enum { DEV_NONE, DEV_TRACKPAD, DEV_PHONE, DEV_HOST };

typedef void (*performer)(uint32_t code, uint32_t quick);
static _Atomic(performer) host_performer;

#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <pthread.h>

typedef void *id_;
static struct {
    id_ (*get_class)(const char *);
    id_ (*sel)(const char *);
    void *send;
    id_ (*pool_push)(void);
    void (*pool_pop)(id_);
} rt;
static dispatch_once_t rt_once;

static void rt_load(void *u) {
    (void)u;
    rt.get_class = (id_(*)(const char *))dlsym(RTLD_DEFAULT, "objc_getClass");
    rt.sel = (id_(*)(const char *))dlsym(RTLD_DEFAULT, "sel_registerName");
    rt.pool_push = (id_(*)(void))dlsym(RTLD_DEFAULT, "objc_autoreleasePoolPush");
    rt.pool_pop = (void (*)(id_))dlsym(RTLD_DEFAULT, "objc_autoreleasePoolPop");
    rt.send = dlsym(RTLD_DEFAULT, "objc_msgSend");
}

static id_ class_of(const char *name) {
    dispatch_once_f(&rt_once, NULL, rt_load);
    return rt.get_class && rt.sel && rt.send && rt.pool_push && rt.pool_pop ? rt.get_class(name) : NULL;
}
static id_ ask(id_ to, const char *what) { return ((id_(*)(id_, id_))rt.send)(to, rt.sel(what)); }

#if TARGET_OS_OSX
#define HAPTIC_CLASS "NSHapticFeedbackManager"
#define HAPTIC_DEVICE DEV_TRACKPAD

// NSHapticFeedbackPattern: 0 generic, 1 alignment, 2 level change.
static void tap(void *pattern) {
    id_ manager = class_of(HAPTIC_CLASS);
    if (!manager) return;
    id_ pool = rt.pool_push();
    id_ by = ask(manager, "defaultPerformer");
    // 1: now, not with the next frame.
    if (by) ((void (*)(id_, id_, long, unsigned long))rt.send)(by, rt.sel("performFeedbackPattern:performanceTime:"), (long)(intptr_t)pattern, 1);
    rt.pool_pop(pool);
}
static void tap_later(int pattern, int64_t ms) { dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, ms * 1000000), dispatch_get_main_queue(), (void *)(intptr_t)pattern, tap); }

// The trackpad has no longer or stronger tap, so a full one is two that melt into each other. A row of clicks gets one each.
static void on_main(void *u) {
    int code = (int)(intptr_t)u & 0xff, quick = (int)(intptr_t)u >> 8;
    switch (code) {
        case H_SELECTION: tap((void *)1); break;
        case H_LEVEL: tap((void *)2); if (!quick) tap_later(1, 45); break;
        case H_LIGHT: tap((void *)(intptr_t)(quick ? 1 : 0)); break;
        case H_MEDIUM: tap((void *)0); if (!quick) tap_later(1, 45); break;
        case H_HEAVY: tap((void *)2); if (!quick) tap_later(0, 40); break;
        case H_SUCCESS: tap((void *)1); tap_later(2, 110); break;
        case H_WARNING: tap((void *)2); tap_later(2, 140); break;
        case H_FAILURE: tap((void *)2); tap_later(2, 90); tap_later(2, 180); break;
        default: break;
    }
}
#else
#define HAPTIC_CLASS "UIImpactFeedbackGenerator"
#define HAPTIC_DEVICE DEV_PHONE

// One of each, kept: a generator that is made for a tap comes too late for it.
static id_ made(int which) {
    static id_ kept[5];
    if (kept[which]) return kept[which];
    id_ c = class_of(which == 0 ? "UISelectionFeedbackGenerator" : which == 4 ? "UINotificationFeedbackGenerator" : HAPTIC_CLASS);
    if (!c) return NULL;
    id_ g = ask(c, "alloc");
    // UIImpactFeedbackStyle: 0 light, 1 medium, 2 heavy.
    g = which == 0 || which == 4 ? ask(g, "init") : ((id_(*)(id_, id_, long))rt.send)(g, rt.sel("initWithStyle:"), (long)(which - 1));
    return kept[which] = g;
}

static void on_main(void *u) {
    int code = (int)(intptr_t)u & 0xff, quick = (int)(intptr_t)u >> 8;
    if (!class_of(HAPTIC_CLASS)) return;
    id_ pool = rt.pool_push();
    int which = code == H_SELECTION ? 0 : code == H_LEVEL || code == H_LIGHT ? 1 : code == H_MEDIUM ? 2 : code == H_HEAVY ? 3 : 4;
    id_ g = made(which);
    if (g) {
        // UINotificationFeedbackType: 0 success, 1 warning, 2 error.
        if (which == 0) ask(g, "selectionChanged");
        else if (which < 4) ((void (*)(id_, id_, double))rt.send)(g, rt.sel("impactOccurredWithIntensity:"), quick ? 0.5 : 1.0);
        else ((void (*)(id_, id_, long))rt.send)(g, rt.sel("notificationOccurred:"), (long)(code - H_SUCCESS));
        // Keeps the engine warm for the next one of a row.
        ask(g, "prepare");
    }
    rt.pool_pop(pool);
}
#endif

static uint32_t system_device(void) { return class_of(HAPTIC_CLASS) ? HAPTIC_DEVICE : DEV_NONE; }
static void system_perform(uint32_t code, uint32_t quick) {
    void *what = (void *)(intptr_t)(code | (quick ? 0x100u : 0u));
    if (pthread_main_np()) on_main(what);
    else dispatch_async_f(dispatch_get_main_queue(), what, on_main);
}
#else
static uint32_t system_device(void) { return DEV_NONE; }
static void system_perform(uint32_t code, uint32_t quick) { (void)code; (void)quick; }
#endif

uint32_t zrowui_haptics_device(void) { return atomic_load(&host_performer) ? DEV_HOST : system_device(); }

void zrowui_haptics_set_performer(uint64_t fn) { atomic_store(&host_performer, (performer)(uintptr_t)fn); }

void zrowui_haptics_set_performer_ptr(void (*fn)(uint32_t, uint32_t)) { atomic_store(&host_performer, fn); }

int32_t zrowui_haptics_perform(uint32_t code, uint32_t quick) {
    if (code == H_NONE || code >= H_COUNT) return -1;
    performer f = atomic_load(&host_performer);
    if (f) { f(code, quick); return 0; }
    if (system_device() == DEV_NONE) return -1;
    system_perform(code, quick);
    return 0;
}
