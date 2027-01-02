#ifndef __wasm__
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // pthread_setname_np
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
// A static library of Blood keeps its C names to itself, and on iOS the host is linked from outside. So there the builder compiles this file, with
// ZH_BUILDER, and the one inside of the library is empty.
#if !(defined(__APPLE__) && TARGET_OS_IPHONE) || defined(ZH_BUILDER)
#include "zh.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef CONDITION_VARIABLE zh_cond_t;
typedef SRWLOCK zh_lock_t;
#define ZH_LOCK_INIT SRWLOCK_INIT
#define ZH_COND_INIT CONDITION_VARIABLE_INIT
typedef uint64_t zh_deadline_t;
static SRWLOCK g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_more = CONDITION_VARIABLE_INIT;     // the app has something to look at
static CONDITION_VARIABLE g_settled = CONDITION_VARIABLE_INIT;  // the app let go of a surface or presented a frame

static inline void zh_lock_on(zh_lock_t *l) { AcquireSRWLockExclusive(l); }
static inline void zh_lock_off(zh_lock_t *l) { ReleaseSRWLockExclusive(l); }
static inline void zh_cond_signal(zh_cond_t *c) { WakeConditionVariable(c); }
static inline void zh_cond_broadcast(zh_cond_t *c) { WakeAllConditionVariable(c); }
static inline zh_deadline_t after_ms(uint32_t ms) { return GetTickCount64() + (uint64_t)ms; }
static inline int zh_cond_wait_on(zh_cond_t *c, zh_lock_t *l, zh_deadline_t deadline) {
    uint64_t now = GetTickCount64();
    if (now >= deadline) return 1;
    uint64_t rem = deadline - now;
    DWORD wait_ms = rem > (uint64_t)(INFINITE - 1u) ? (DWORD)(INFINITE - 1u) : (DWORD)rem;
    return SleepConditionVariableSRW(c, l, wait_ms, 0) ? 0 : 1;
}
#else
#include <pthread.h>
#include <errno.h>
#if defined(__APPLE__)
#include <os/log.h>
#endif

typedef pthread_cond_t zh_cond_t;
typedef pthread_mutex_t zh_lock_t;
#define ZH_LOCK_INIT PTHREAD_MUTEX_INITIALIZER
#define ZH_COND_INIT PTHREAD_COND_INITIALIZER
typedef struct timespec zh_deadline_t;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_more = PTHREAD_COND_INITIALIZER;     // the app has something to look at
static pthread_cond_t g_settled = PTHREAD_COND_INITIALIZER;  // the app let go of a surface or presented a frame
static pthread_cond_t g_frame_more = PTHREAD_COND_INITIALIZER;
#if !defined(__APPLE__)
static pthread_once_t g_cond_once = PTHREAD_ONCE_INIT;
static void init_monotonic_conds(void) {
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) == 0) {
        if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0) {
            pthread_cond_init(&g_more, &attr);
            pthread_cond_init(&g_settled, &attr);
            pthread_cond_init(&g_frame_more, &attr);
        }
        pthread_condattr_destroy(&attr);
    }
}
static inline void ensure_conds(void) { pthread_once(&g_cond_once, init_monotonic_conds); }
#else
static inline void ensure_conds(void) {}
#endif

static inline void zh_lock_on(zh_lock_t *l) { pthread_mutex_lock(l); }
static inline void zh_lock_off(zh_lock_t *l) { pthread_mutex_unlock(l); }
static inline void zh_cond_signal(zh_cond_t *c) { ensure_conds(); pthread_cond_signal(c); }
static inline void zh_cond_broadcast(zh_cond_t *c) { ensure_conds(); pthread_cond_broadcast(c); }
static inline zh_deadline_t after_ms(uint32_t ms) {
    ensure_conds();
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += ms / 1000u;
    t.tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec += 1; t.tv_nsec -= 1000000000L; }
    return t;
}
static inline int zh_cond_wait_on(zh_cond_t *c, zh_lock_t *l, zh_deadline_t deadline) {
    ensure_conds();
#if defined(__APPLE__)
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    struct timespec rel;
    if (deadline.tv_sec < now.tv_sec || (deadline.tv_sec == now.tv_sec && deadline.tv_nsec <= now.tv_nsec)) {
        return ETIMEDOUT;
    }
    rel.tv_sec = deadline.tv_sec - now.tv_sec;
    rel.tv_nsec = deadline.tv_nsec - now.tv_nsec;
    if (rel.tv_nsec < 0) { rel.tv_sec -= 1; rel.tv_nsec += 1000000000L; }
    return pthread_cond_timedwait_relative_np(c, l, &rel);
#else
    return pthread_cond_timedwait(c, l, &deadline);
#endif
}
#endif

static inline void zh_lock_acquire(void) { zh_lock_on(&g_lock); }
static inline void zh_lock_release(void) { zh_lock_off(&g_lock); }
static inline int zh_cond_wait_until(zh_cond_t *c, zh_deadline_t deadline) { return zh_cond_wait_on(c, &g_lock, deadline); }

typedef struct zh_event {
    uint32_t win;
    int32_t kind;
    uint32_t u[8];
    float f[4];
    uint64_t ts_ns;
    char *text;
    uint32_t text_len;
} zh_event;

static _Atomic(const zh_system *) g_system;

static inline const zh_system *load_system(void) {
    return atomic_load_explicit(&g_system, memory_order_acquire);
}

#if defined(_WIN32)
#if defined(_MSC_VER)
void zh_host_auto_register_none(void) {}
extern void zh_host_auto_register(void);
#if defined(_M_IX86)
#pragma comment(linker, "/alternatename:_zh_host_auto_register=_zh_host_auto_register_none")
#else
#pragma comment(linker, "/alternatename:zh_host_auto_register=zh_host_auto_register_none")
#endif
#else
__attribute__((weak)) void zh_host_auto_register(void) {}
#endif
static INIT_ONCE g_system_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK run_auto_register_win(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    if (!load_system()) zh_host_auto_register();
    return TRUE;
}
static inline void ensure_system(void) {
    if (!load_system()) InitOnceExecuteOnce(&g_system_once, run_auto_register_win, NULL, NULL);
}
#elif (defined(__APPLE__) && !TARGET_OS_IPHONE) || (defined(__linux__) && !defined(__ANDROID__))
__attribute__((weak)) void zh_host_auto_register(void) {}
static pthread_once_t g_system_once = PTHREAD_ONCE_INIT;
static void run_auto_register(void) {
    if (!load_system()) zh_host_auto_register();
}
static inline void ensure_system(void) {
    if (!load_system()) pthread_once(&g_system_once, run_auto_register);
}
#else
static inline void ensure_system(void) {}
#endif

static inline const zh_system *current_system(void) {
    ensure_system();
    return load_system();
}

// Grows, so that nothing the system said is ever dropped. Moves, frames and screens are folded, so it stays short.
static zh_event *g_ring;
static uint32_t g_cap, g_head, g_len;
static int g_woken, g_stopped;
static char *g_last_text;
static uint32_t g_last_len;
static int g_last_is_system;

typedef struct zh_window {
    int open;
    zh_screen_info screen;       // on a phone it is there before the window is, and it outlives it
    void *surface;
    uint32_t surface_kind, surface_gen, surface_done;
    uint32_t shown_w, shown_h;
    uint32_t ground;             // what the system was told last
} zh_window;

enum { NO_GROUND = 0x7FFFFFFF };
static zh_window g_windows[ZH_WINDOWS + 1u];  // by number; 0 is no window

static zh_window *window_at(uint32_t win) { return win && win <= ZH_WINDOWS ? &g_windows[win] : NULL; }

// Windows open and close on the thread of the app, which is the only one that asks here.
static const zh_system *system_of(uint32_t win) {
    zh_window *w = window_at(win);
    return w && w->open ? load_system() : NULL;
}

uint64_t zh_now_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    uint64_t q = (uint64_t)c.QuadPart, d = (uint64_t)f.QuadPart;
    return (q / d) * 1000000000ull + ((q % d) * 1000000000ull) / d;
#else
    struct timespec t;
#ifdef __APPLE__
    // The clock of `UIEvent.timestamp`, `CADisplayLink` and the engine: it stands still while the device sleeps.
    clock_gettime(CLOCK_UPTIME_RAW, &t);
#else
    clock_gettime(CLOCK_MONOTONIC, &t);
#endif
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
#endif
}

void zh_register(const zh_system *system) { atomic_store_explicit(&g_system, system, memory_order_release); }

static zh_event *newest(void) { return g_len ? &g_ring[(g_head + g_len - 1u) % g_cap] : NULL; }

static zh_event *slot(void) {
    if (g_len == g_cap) {
        uint32_t cap = g_cap ? g_cap * 2u : 64u;
        zh_event *ring = malloc(cap * sizeof *ring);
        if (!ring) return NULL;
        for (uint32_t i = 0; i < g_len; i++) ring[i] = g_ring[(g_head + i) % g_cap];
        free(g_ring);
        g_ring = ring;
        g_cap = cap;
        g_head = 0;
    }
    zh_event *e = &g_ring[(g_head + g_len++) % g_cap];
    memset(e, 0, sizeof *e);
    return e;
}

static void nudge(void) {
    zh_cond_signal(&g_more);
    const zh_system *s = load_system();
    if (s && s->wake) s->wake();
}

static void push_locked(uint32_t win, int32_t kind, const uint32_t *u, uint32_t un, const float *f, uint32_t fn, uint64_t ts_ns, const char *text, size_t text_len) {
    zh_event *e = slot();
    if (!e) return;
    e->win = win;
    e->kind = kind;
    if (u) memcpy(e->u, u, (un > 8u ? 8u : un) * sizeof *u);
    if (f) memcpy(e->f, f, (fn > 4u ? 4u : fn) * sizeof *f);
    e->ts_ns = ts_ns ? ts_ns : zh_now_ns();
    if (text && text_len && (e->text = malloc(text_len))) {
        memcpy(e->text, text, text_len);
        e->text_len = (uint32_t)text_len;
    }
}

void zh_push(uint32_t win, int32_t kind, const uint32_t *u, uint32_t un, const float *f, uint32_t fn, uint64_t ts_ns, const char *text, size_t text_len) {
    zh_lock_acquire();
    push_locked(win, kind, u, un, f, fn, ts_ns, text, text_len);
    nudge();
    zh_lock_release();
}

void zh_push_touch(uint32_t win, uint32_t action, uint32_t finger, float x, float y, float force, uint64_t ts_ns) {
    zh_lock_acquire();
    zh_event *last = newest();
    if (action == ZH_TOUCH_MOVE && last && last->win == win && last->kind == ZH_EV_TOUCH && last->u[0] == ZH_TOUCH_MOVE && last->u[1] == finger) {
        last->f[0] = x; last->f[1] = y; last->f[2] = force; last->ts_ns = ts_ns;
    } else {
        push_locked(win, ZH_EV_TOUCH, (uint32_t[]){ action, finger }, 2, (float[]){ x, y, force }, 3, ts_ns, NULL, 0);
    }
    nudge();
    zh_lock_release();
}

static void push_once_locked(uint32_t win, int32_t kind, const float *f, uint32_t fn) {
    for (uint32_t i = 0; i < g_len; i++) {
        const zh_event *e = &g_ring[(g_head + i) % g_cap];
        if (e->kind == kind && e->win == win) return;
    }
    push_locked(win, kind, NULL, 0, f, fn, 0, NULL, 0);
}

void zh_push_frame(uint32_t win, float period_ms) {
    zh_lock_acquire();
    push_once_locked(win, ZH_EV_FRAME, &period_ms, 1);
    nudge();
    zh_lock_release();
}

void zh_push_answer(uint64_t id, uint32_t status, const char *json, size_t len) {
    zh_push(0, ZH_EV_ANSWER, (uint32_t[]){ (uint32_t)id, (uint32_t)(id >> 32), status }, 3, NULL, 0, 0, json, len);
}

void zh_push_system(const char *json, size_t len) { zh_push(0, ZH_EV_SYSTEM, NULL, 0, NULL, 0, 0, json, len); }

void zh_push_newest(uint32_t what, const char *json, size_t len) {
    zh_lock_acquire();
    zh_event *old = NULL;
    for (uint32_t i = 0; i < g_len && !old; i++) {
        zh_event *e = &g_ring[(g_head + i) % g_cap];
        if (e->kind == ZH_EV_SYSTEM && e->u[0] == what) old = e;
    }
    char *text = old ? malloc(len) : NULL;
    if (text) {
        memcpy(text, json, len);
        free(old->text);
        old->text = text;
        old->text_len = (uint32_t)len;
        old->ts_ns = zh_now_ns();
    } else if (!old) {
        push_locked(0, ZH_EV_SYSTEM, &what, 1, NULL, 0, 0, json, len);
        nudge();
    }
    zh_lock_release();
}

void zh_put_screen(uint32_t win, const zh_screen_info *s) {
    zh_window *w = window_at(win);
    if (!w) return;
    zh_lock_acquire();
    if (memcmp(&w->screen, s, sizeof *s) != 0) {
        w->screen = *s;
        push_once_locked(win, ZH_EV_SCREEN, NULL, 0);
        nudge();
    }
    zh_lock_release();
}

static void surface_locked(uint32_t win, void *native, uint32_t kind) {
    zh_window *w = &g_windows[win];
    w->surface = native;
    w->surface_kind = native ? kind : ZH_SURFACE_NONE;
    w->surface_gen++;
    w->shown_w = w->shown_h = 0;
    push_locked(win, ZH_EV_SURFACE, NULL, 0, NULL, 0, 0, NULL, 0);
    nudge();
}

void zh_put_surface(uint32_t win, void *native, uint32_t kind) {
    if (!window_at(win)) return;
    zh_lock_acquire();
    surface_locked(win, native, kind);
    zh_lock_release();
}

int zh_take_surface(uint32_t win, uint32_t timeout_ms) {
    zh_window *w = window_at(win);
    if (!w) return 0;
    zh_lock_acquire();
    surface_locked(win, NULL, ZH_SURFACE_NONE);
    uint32_t gen = w->surface_gen;
    zh_deadline_t until = after_ms(timeout_ms);
    int rc = 0;
    while (!g_stopped && (int32_t)(w->surface_done - gen) < 0 && rc == 0) rc = zh_cond_wait_until(&g_settled, until);
    int late = !g_stopped && (int32_t)(w->surface_done - gen) < 0;
    zh_lock_release();
    return late;
}

int zh_wait_presented(uint32_t win, uint32_t w_px, uint32_t h_px, uint32_t timeout_ms) {
    zh_window *w = window_at(win);
    if (!w) return 1;
    zh_lock_acquire();
    zh_deadline_t until = after_ms(timeout_ms);
    int rc = 0;
    while (!g_stopped && (w->shown_w != w_px || w->shown_h != h_px) && rc == 0) rc = zh_cond_wait_until(&g_settled, until);
    int late = w->shown_w != w_px || w->shown_h != h_px;
    zh_lock_release();
    return late;
}

void zh_stop(void) {
    zh_lock_acquire();
    g_stopped = 1;
    zh_cond_broadcast(&g_settled);
    nudge();
    zh_lock_release();
}

// ---- The side of the app ----

// What still waits for a window that is gone must not reach the next one with its number.
static void forget_window(uint32_t win) {
    zh_lock_acquire();
    g_windows[win].open = 0;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < g_len; i++) {
        zh_event e = g_ring[(g_head + i) % g_cap];
        if (e.win == win) free(e.text);
        else g_ring[(g_head + kept++) % g_cap] = e;
    }
    g_len = kept;
    zh_lock_release();
}

static char *c_text(const uint8_t *text, size_t len) {
    char *out = malloc(len + 1u);
    if (!out) return NULL;
    if (len) memcpy(out, text, len);
    out[len] = 0;
    return out;
}

static char g_app_id[256];

static int valid_app_id(const uint8_t *id, size_t len) {
    if (!id || len == 0u || len >= sizeof g_app_id) return 0;
    for (size_t i = 0; i < len; i++) {
        uint8_t c = id[i];
        if (c < 0x20u || c == 0x7fu || c == '/') return 0;
    }
    return 1;
}

void zh_set_app_id(const uint8_t *id, size_t id_len) {
    size_t n = valid_app_id(id, id_len) ? id_len : 0u;
    if (n) memcpy(g_app_id, id, n);
    g_app_id[n] = 0;
}

const char *zh_app_id(void) { return g_app_id; }

int32_t zh_open(const uint8_t *title, size_t title_len, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, uint64_t gpu_device) {
    const zh_system *s = current_system();
    if (!s || !s->open) return ZH_UNAVAILABLE;
    uint32_t most = s->caps & ZH_CAN_MANY_WINDOWS ? ZH_WINDOWS : 1u, win = ZH_FIRST;
    while (win <= most && g_windows[win].open) win++;
    char *name = win <= most ? c_text(title, title_len) : NULL;
    if (!name) return ZH_UNAVAILABLE;
    g_windows[win].open = 1;
    g_windows[win].ground = NO_GROUND;
    int32_t rc = s->open(win, name, w, h, bg_rgb, flags, (void *)(uintptr_t)gpu_device);
    free(name);
    if (rc == ZH_OK) return (int32_t)win;
    forget_window(win);
    return rc < 0 ? rc : ZH_UNAVAILABLE;
}

void zh_show(uint32_t win) { const zh_system *s = system_of(win); if (s && s->show) s->show(win); }

void zh_front(uint32_t win) { const zh_system *s = system_of(win); if (s && s->front) s->front(win); }

void zh_set_title(uint32_t win, const uint8_t *title, size_t title_len) {
    const zh_system *s = system_of(win);
    char *name = s && s->title ? c_text(title, title_len) : NULL;
    if (name) s->title(win, name);
    free(name);
}

uint32_t zh_window_drag(uint32_t win) {
    const zh_system *s = system_of(win);
    return s && s->window_drag ? s->window_drag(win) : 0u;
}

uint32_t zh_stand(uint32_t win, float *f, size_t fn) {
    if (fn < 4u) return 0;
    memset(f, 0, 4u * sizeof *f);
    const zh_system *s = system_of(win);
    if (!s) return 0;
    return s->stand ? s->stand(win, f) : ZH_STAND_SEEN;
}

void zh_set_place(uint32_t win, const float *f, size_t fn) { const zh_system *s = system_of(win); if (s && s->place && fn >= 4u) s->place(win, f); }
uint32_t zh_displays(float *f, size_t fn) { const zh_system *s = current_system(); return s && s->displays ? s->displays(f, fn / 4u > UINT32_MAX ? UINT32_MAX : (uint32_t)(fn / 4u)) : 0u; }
uint64_t zh_native(uint32_t win) { const zh_system *s = system_of(win); return s && s->native ? s->native(win) : 0u; }

void zh_close(uint32_t win) {
    const zh_system *s = system_of(win);
    if (!s) return;
    if (s->close) s->close(win);
    forget_window(win);
}

static int g_tray;
static const zh_tray *tray_now(void) { const zh_system *s = load_system(); return g_tray && s ? s->tray : NULL; }

int32_t zh_tray_open(void) {
    if (g_tray) return ZH_OK;
    const zh_system *s = current_system();
    if (!s || !s->tray) return ZH_UNAVAILABLE;
    int32_t rc = s->tray->open();
    g_tray = rc == ZH_OK;
    return rc;
}

void zh_tray_close(void) {
    const zh_tray *t = tray_now();
    if (t) t->close();
    g_tray = 0;
}

int32_t zh_tray_icon(const uint8_t *png, size_t len, int32_t mask) { const zh_tray *t = tray_now(); return t ? t->icon(png, len, mask) : ZH_UNAVAILABLE; }

void zh_tray_text(const uint8_t *beside, size_t beside_len, const uint8_t *tip, size_t tip_len) {
    const zh_tray *t = tray_now();
    if (t) t->text(beside, beside_len, tip, tip_len);
}

int32_t zh_tray_menu(const uint8_t *rows, size_t len, uint32_t top, int32_t clicks) { const zh_tray *t = tray_now(); return t ? t->menu(rows, len, top, clicks) : ZH_UNAVAILABLE; }
int32_t zh_tray_place(float *f, size_t fn) { const zh_tray *t = tray_now(); return t && fn >= 8u ? t->place(f) : 0; }

int32_t zh_menu_bar(const uint8_t *rows, size_t len, uint32_t top, const uint32_t *states, size_t words) { const zh_system *s = current_system(); return s && s->menu_bar ? s->menu_bar(rows, len, top, states, words) : ZH_UNAVAILABLE; }

int32_t zh_watch(uint32_t slot, uint32_t what, int32_t of) { const zh_system *s = current_system(); return s && s->watcher && slot < ZH_WATCHES ? s->watcher->start(slot, what, of) : ZH_UNAVAILABLE; }
void zh_watch_stop(uint32_t slot) { const zh_system *s = current_system(); if (s && s->watcher && slot < ZH_WATCHES) s->watcher->stop(slot); }
uint64_t zh_watched(void) { const zh_system *s = current_system(); return s && s->watcher ? s->watcher->told() : 0u; }

void zh_stay(void) { const zh_system *s = current_system(); if (s && s->stay) s->stay(); }

int32_t zh_wait(uint32_t timeout_ms) {
    const zh_system *s = current_system();
    zh_lock_acquire();
    int ready = g_len || g_woken || g_stopped;
    int stopped = g_stopped;
    if (!ready && !(s && s->wait)) {
        zh_deadline_t until = after_ms(timeout_ms);
        int rc = 0;
        while (!g_len && !g_woken && !g_stopped && rc == 0) rc = zh_cond_wait_until(&g_more, until);
        stopped = g_stopped;
        ready = 1;
    }
    g_woken = 0;
    zh_lock_release();
    if (stopped) return ZH_STOPPED;
    s = load_system();
    if (s && s->wait) return s->wait(ready ? 0u : timeout_ms);
    return ZH_OK;
}

int32_t zh_poll(uint32_t *win, uint32_t *u, size_t un, float *f, size_t fn, uint64_t *ts_ns, uint8_t *chars, size_t cn, uint32_t *chars_len) {
    if (un < 8u || fn < 4u || cn < 16u) return ZH_EV_NONE;
    *win = 0;
    *chars_len = 0;
    zh_lock_acquire();
    if (g_len) {
        zh_event e = g_ring[g_head];
        g_head = (g_head + 1u) % g_cap;
        g_len--;
        free(g_last_text);
        g_last_text = e.text;
        g_last_len = e.text_len;
        g_last_is_system = 0;
        zh_lock_release();
        *win = e.win;
        memcpy(u, e.u, sizeof e.u);
        memcpy(f, e.f, sizeof e.f);
        *ts_ns = e.ts_ns;
        *chars_len = e.text_len > 16u ? 16u : e.text_len;
        if (*chars_len) memcpy(chars, e.text, *chars_len);
        return e.kind;
    }
    g_last_is_system = 1;
    zh_lock_release();
    const zh_system *s = current_system();
    return s && s->poll ? s->poll(win, u, f, ts_ns, chars, chars_len) : ZH_EV_NONE;
}

int32_t zh_text(uint8_t *out, size_t cap, uint32_t *len) {
    zh_lock_acquire();
    int is_sys = g_last_is_system;
    if (is_sys) {
        zh_lock_release();
        const zh_system *s = current_system();
        return s && s->text ? s->text(out, cap, len) : (*len = 0, 0);
    }
    uint32_t n = g_last_len;
    if (len) *len = n;
    if (out && cap && n && g_last_text) memcpy(out, g_last_text, cap < n ? cap : n);
    zh_lock_release();
    return 0;
}

uint64_t zh_surface(uint32_t win, uint32_t *kind, uint32_t *generation) {
    *kind = ZH_SURFACE_NONE;
    *generation = 0;
    zh_window *w = window_at(win);
    // The surface of a closed window is no more, except on a phone, where the next window gets it.
    if (!w || !w->open) return 0;
    zh_lock_acquire();
    uint64_t s = (uint64_t)(uintptr_t)w->surface;
    *kind = w->surface_kind;
    *generation = w->surface_gen;
    zh_lock_release();
    return s;
}

uint64_t zh_surface_display(void) { const zh_system *s = current_system(); return s && s->display ? (uint64_t)(uintptr_t)s->display() : 0u; }
float zh_surface_corner_radius(uint32_t win) { const zh_system *s = system_of(win); return s && s->corner_radius ? s->corner_radius(win) : 0.0f; }

void zh_surface_done(uint32_t win, uint32_t generation) {
    zh_window *w = window_at(win);
    if (!w) return;
    zh_lock_acquire();
    w->surface_done = generation;
    zh_cond_broadcast(&g_settled);
    zh_lock_release();
}

void zh_presented(uint32_t win, uint32_t w_px, uint32_t h_px) {
    zh_window *w = window_at(win);
    if (!w) return;
    zh_lock_acquire();
    w->shown_w = w_px;
    w->shown_h = h_px;
    zh_cond_broadcast(&g_settled);
    zh_lock_release();
    const zh_system *s = system_of(win);
    if (s && s->presented) s->presented(win);
}

void zh_screen(uint32_t win, float *f, size_t fn, uint32_t *u, size_t un) {
    zh_window *w = window_at(win);
    if (!w || fn < 8u || un < 3u) return;
    zh_lock_acquire();
    zh_screen_info s = w->screen;
    zh_lock_release();
    f[0] = s.scale;
    memcpy(f + 1, s.safe, sizeof s.safe);
    f[5] = s.keyboard; f[6] = s.text_scale; f[7] = s.corner;
    if (fn >= 11u) memcpy(f + 8, s.caption, sizeof s.caption);
    u[0] = s.w_px; u[1] = s.h_px; u[2] = s.flags;
}

void zh_set_frames(uint32_t win, int32_t on) { const zh_system *s = system_of(win); if (s && s->frames) s->frames(win, on); }
void zh_set_back(uint32_t win, int32_t on) { const zh_system *s = system_of(win); if (s && s->back) s->back(win, on); }
void zh_set_ground(uint32_t win, uint32_t rgb) {
    const zh_system *s = system_of(win);
    if (!s || !s->ground || g_windows[win].ground == rgb) return;
    g_windows[win].ground = rgb;
    s->ground(win, rgb);
}
void zh_set_cursor(uint32_t win, int32_t kind) { const zh_system *s = system_of(win); if (s && s->cursor) s->cursor(win, kind); }
int32_t zh_park(uint32_t win, uint64_t iosurface, uint32_t w, uint32_t h, uint32_t mode) {
    const zh_system *s = system_of(win);
    return (s && s->park) ? s->park(win, iosurface, w, h, mode) : 0;
}

void zh_set_editor(uint32_t win, const uint32_t *u, size_t un, const float *f, size_t fn, const uint8_t *text, size_t text_len) {
    const zh_system *s = system_of(win);
    if (un < 8u || fn < 4u || !s || !s->editor) return;
    zh_editor e = {
        .active = u[0], .version = u[1], .seen = u[2], .kind = u[3], .enter = u[4], .traits = u[5], .sel_from = u[6], .sel_to = u[7],
        .caret = { f[0], f[1], f[2], f[3] }, .text = (const char *)text, .text_len = (uint32_t)text_len,
    };
    s->editor(win, &e);
}

void zh_set_ax(uint32_t win, const uint8_t *packed, size_t packed_len, const uint32_t *dropped, size_t dropped_count, int32_t layout_changed, uint32_t focus_index, uint32_t focus_generation) {
    const zh_system *s = system_of(win);
    if (s && s->ax) s->ax(win, packed, packed_len, dropped, dropped_count, layout_changed, focus_index, focus_generation);
}

uint64_t zh_caps(void) { const zh_system *s = current_system(); return s ? s->caps : 0u; }
uint64_t zh_uses(void) { const zh_system *s = current_system(); return s ? s->uses : UINT64_MAX; }

int64_t zh_unix_ms(void) {
    struct timespec t;
#ifdef _WIN32
    timespec_get(&t, TIME_UTC);
#else
    clock_gettime(CLOCK_REALTIME, &t);
#endif
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void zh_log(const uint8_t *text, size_t len) {
    // On Android the errors of a program go to the log, see host_android.c.
    fprintf(stderr, "zrowui: %.*s\n", (int)len, (const char *)text);
#if defined(__APPLE__)
    os_log_error(OS_LOG_DEFAULT, "zrowui: %{public}.*s", (int)len, (const char *)text);
#endif
}

int32_t zh_ask(uint64_t id, const uint8_t *json, size_t len) {
    const zh_system *s = current_system();
    return s && s->ask ? s->ask(id, (const char *)json, len) : ZH_UNAVAILABLE;
}

#if defined(__APPLE__) && !TARGET_OS_IPHONE
extern void zh_apple_pick_cancel_all(void);
extern void zh_apple_pick_window_closing(void *native_window);
extern void zh_apple_pick_test_hidden(int on);
#endif

int32_t zh_poll_answer(uint64_t *id, uint32_t *status, uint8_t *out, size_t cap, uint32_t *len) {
    if (!id || !status || !len) return 0;
    *id = 0;
    *status = 0;
    *len = 0;
    const zh_system *s = load_system();
    if (s && s->poll_answers) s->poll_answers();
    zh_lock_acquire();
    for (uint32_t i = 0; i < g_len; i++) {
        uint32_t idx = (g_head + i) % g_cap;
        zh_event *e = &g_ring[idx];
        if (e->kind != ZH_EV_ANSWER) continue;
        *id = (uint64_t)e->u[0] | ((uint64_t)e->u[1] << 32);
        *status = e->u[2];
        *len = e->text_len;
        if (e->text_len > cap) {
            zh_lock_release();
            return 2;
        }
        if (e->text_len && out) memcpy(out, e->text, e->text_len);
        zh_event popped = *e;
        for (uint32_t j = i; j + 1u < g_len; j++) {
            g_ring[(g_head + j) % g_cap] = g_ring[(g_head + j + 1u) % g_cap];
        }
        g_len--;
        zh_lock_release();
        free(popped.text);
        return 1;
    }
    zh_lock_release();
    return 0;
}

uint64_t zh_window_native(uint64_t win_id) {
    const zh_system *s = current_system();
    return s && s->window_native ? s->window_native(win_id) : 0u;
}

void zh_panels_cancel_all(void) {
#if defined(__APPLE__) && !TARGET_OS_IPHONE
    zh_apple_pick_cancel_all();
#endif
    const zh_system *s = load_system();
    if (s && s->cancel_panels) s->cancel_panels();
}

void zh_panels_window_closing(uint64_t native_window) {
    if (!native_window) return;
#if defined(__APPLE__) && !TARGET_OS_IPHONE
    zh_apple_pick_window_closing((void *)(uintptr_t)native_window);
#endif
}

void zh_panels_test_hidden(int32_t on) {
#if defined(__APPLE__) && !TARGET_OS_IPHONE
    zh_apple_pick_test_hidden(on != 0);
#else
    (void)on;
#endif
}

int32_t zh_info(uint32_t what, uint8_t *out, size_t cap, uint32_t *len) {
    char buf[4096];
    const zh_system *s = current_system();
    int32_t n = s && s->info ? s->info(what, buf, sizeof buf) : 0;
    if (n < 0) n = 0;
    *len = (uint32_t)n;
    if (out && cap && n) memcpy(out, buf, cap < (size_t)n ? cap : (size_t)n);
    return 0;
}

void zh_wake(void) {
    zh_lock_acquire();
    g_woken = 1;
    nudge();
    zh_lock_release();
}

uint64_t zh_wake_fn_ptr(void) { return (uint64_t)(uintptr_t)&zh_wake; }
uint64_t zh_u32_ptr(const uint32_t *buf, size_t len) { (void)len; return (uint64_t)(uintptr_t)buf; }

int32_t zh_cpu_boot_enabled(void) {
    const zh_system *s = current_system();
    return s && s->cpu_boot_enabled ? s->cpu_boot_enabled() : 0;
}

int32_t zh_cpu_boot_present(uint32_t w, uint32_t h, const float *clear_4, size_t clear_len,
                            uint64_t instances_ptr, uint32_t instance_count,
                            const uint32_t *batches_7, size_t batches_len,
                            const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                            const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h) {
    const zh_system *s = current_system();
    if (!s || !s->cpu_boot_present) return 0;
    return s->cpu_boot_present(w, h, clear_4, clear_len, instances_ptr, instance_count,
                               batches_7, batches_len, mask_px, mask_len, mask_w, mask_h,
                               color_px, color_len, color_w, color_h);
}

void zh_cpu_boot_retire(void) {
    const zh_system *s = current_system();
    if (s && s->cpu_boot_retire) s->cpu_boot_retire();
}

void zh_cpu_boot_resume(void) {
    const zh_system *s = current_system();
    if (s && s->cpu_boot_resume) s->cpu_boot_resume();
}

int32_t zh_cpu_boot_raster_rgba(uint8_t *out_rgba, size_t out_len, uint32_t w, uint32_t h,
                                const float *clear_4, size_t clear_len,
                                uint64_t instances_ptr, uint32_t instance_count,
                                const uint32_t *batches_7, size_t batches_len,
                                const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                                const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h) {
    if (!out_rgba || !clear_4 || clear_len < 4u || (batches_len % 7u) != 0u) return 0;
    if (w == 0u || h == 0u) return 0;
    if ((uint64_t)w > UINT32_MAX / 4u || (uint64_t)w * (uint64_t)h > SIZE_MAX / 4u) return 0;
    if (out_len < (size_t)w * (size_t)h * 4u) return 0;
    if (instance_count > 0u && instances_ptr == 0u) return 0;
    if (batches_len / 7u > (size_t)UINT32_MAX) return 0;
    return zh_cpu_boot_raster(out_rgba, w * 4u, w, h, 1,
                              clear_4[0], clear_4[1], clear_4[2], clear_4[3],
                              (const void *)(uintptr_t)instances_ptr, instance_count,
                              batches_7, (uint32_t)(batches_len / 7u),
                              mask_px, mask_len, mask_w, mask_h,
                              color_px, color_len, color_w, color_h);
}

// ---- The camera ----

enum { PICTURES_KEPT = 3 };
static zh_picture g_next, g_shown[PICTURES_KEPT];
static uint32_t g_shown_at;

static void drop(zh_picture p) { if (p.drop) p.drop(&p); }

void zh_put_picture(const zh_picture *p) {
    zh_lock_acquire();
    zh_picture old = g_next;
    g_next = *p;
    push_once_locked(0, ZH_EV_PICTURE, NULL, 0);
    nudge();
    zh_lock_release();
    drop(old);
}

uint64_t zh_take_picture(uint32_t *size, size_t n) {
    if (n < 2u) return 0;
    zh_lock_acquire();
    zh_picture next = g_next;
    g_next = (zh_picture){ 0 };
    if (!next.live[0]) {
        zh_lock_release();
        return 0;
    }
    g_shown_at = (g_shown_at + 1u) % PICTURES_KEPT;
    zh_picture *at = &g_shown[g_shown_at], old = *at;
    *at = next;
#if defined(__APPLE__)
    uint64_t handle = (uint64_t)(uintptr_t)at->live;
#else
    uint64_t handle = (uint64_t)(uintptr_t)at->live[0];
#endif
    zh_lock_release();
    drop(old);
    size[0] = next.w;
    size[1] = next.h;
    return handle;
}

void zh_drop_pictures(void) {
    zh_picture saved[PICTURES_KEPT + 1];
    zh_lock_acquire();
    saved[0] = g_next;
    g_next = (zh_picture){ 0 };
    for (uint32_t i = 0; i < PICTURES_KEPT; i++) {
        saved[i + 1] = g_shown[i];
        g_shown[i] = (zh_picture){ 0 };
    }
    zh_lock_release();
    for (uint32_t i = 0; i < PICTURES_KEPT + 1; i++) drop(saved[i]);
}

static zh_lock_t g_frame_lock = ZH_LOCK_INIT;
#ifdef _WIN32
static zh_cond_t g_frame_more = ZH_COND_INIT;
#endif
static uint8_t *g_frame;
static uint32_t g_frame_w, g_frame_h, g_frame_waits;
static uint64_t g_frame_number;

int zh_wants_frame(void) {
    zh_lock_on(&g_frame_lock);
    int some = g_frame_waits > 0;
    zh_lock_off(&g_frame_lock);
    return some;
}

void zh_put_frame(const uint8_t *rgba, uint32_t w, uint32_t h) {
    size_t n = (size_t)w * h * 4u;
    zh_lock_on(&g_frame_lock);
    uint8_t *to = realloc(g_frame, n);
    if (to) {
        memcpy(to, rgba, n);
        g_frame = to;
        g_frame_w = w;
        g_frame_h = h;
        g_frame_number++;
        zh_cond_broadcast(&g_frame_more);
    }
    zh_lock_off(&g_frame_lock);
}

uint64_t zh_frame_wait(uint64_t after, uint32_t timeout_ms, uint32_t *size, size_t n) {
    if (n < 2u) return 0;
    zh_deadline_t until = after_ms(timeout_ms);
    int rc = 0;
    zh_lock_on(&g_frame_lock);
    g_frame_waits++;
    while (g_frame_number <= after && rc == 0) rc = zh_cond_wait_on(&g_frame_more, &g_frame_lock, until);
    g_frame_waits--;
    uint64_t number = g_frame_number > after ? g_frame_number : 0;
    size[0] = g_frame_w;
    size[1] = g_frame_h;
    zh_lock_off(&g_frame_lock);
    return number;
}

int32_t zh_frame_read(uint64_t number, uint8_t *out, size_t cap) {
    zh_lock_on(&g_frame_lock);
    size_t n = (size_t)g_frame_w * g_frame_h * 4u;
    int same = number == g_frame_number && g_frame && cap >= n;
    if (same) memcpy(out, g_frame, n);
    zh_lock_off(&g_frame_lock);
    return same ? ZH_OK : ZH_UNAVAILABLE;
}

// ---- A finger that is played ----

typedef struct zh_way { uint32_t n; float at[][4]; } zh_way;
static int g_playing;

#ifdef _WIN32
static DWORD WINAPI play_way(LPVOID arg) {
#else
static void *play_way(void *arg) {
#endif
    zh_way *w = arg;
    uint64_t begun = zh_now_ns();
    for (uint32_t i = 0; i < w->n; i++) {
        uint64_t due = begun + (uint64_t)((double)w->at[i][0] * 1e6), now = zh_now_ns();
        if (due > now) {
#ifdef _WIN32
            DWORD ms = (DWORD)((due - now) / 1000000ull);
            if (ms > 0u) Sleep(ms);
#else
            nanosleep(&(struct timespec){ .tv_sec = (time_t)((due - now) / 1000000000ull), .tv_nsec = (long)((due - now) % 1000000000ull) }, NULL);
#endif
        }
        zh_push_touch(ZH_FIRST, (uint32_t)w->at[i][1], 1u, w->at[i][2], w->at[i][3], 0.0f, zh_now_ns());
    }
    free(w);
    zh_lock_acquire();
    g_playing = 0;
    zh_lock_release();
    zh_wake();
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int32_t zh_play(const float *rows, size_t n) {
    uint32_t count = (uint32_t)(n / 4u);
    zh_way *w = count ? malloc(sizeof *w + count * sizeof w->at[0]) : NULL;
    if (!w) return ZH_UNAVAILABLE;
    w->n = count;
    memcpy(w->at, rows, count * sizeof w->at[0]);
    zh_lock_acquire();
    int busy = g_playing;
    g_playing = 1;
    zh_lock_release();
#ifdef _WIN32
    if (busy) {
        free(w);
        return ZH_UNAVAILABLE;
    }
    HANDLE h = CreateThread(NULL, 0, play_way, w, 0, NULL);
    if (!h) {
        free(w);
        zh_lock_acquire();
        g_playing = 0;
        zh_lock_release();
        return ZH_UNAVAILABLE;
    }
    CloseHandle(h);
#else
    pthread_t t;
    if (busy || pthread_create(&t, NULL, play_way, w) != 0) {
        free(w);
        if (!busy) {
            zh_lock_acquire();
            g_playing = 0;
            zh_lock_release();
        }
        return ZH_UNAVAILABLE;
    }
    pthread_detach(t);
#endif
    return ZH_OK;
}

int32_t zh_playing(void) {
    zh_lock_acquire();
    int on = g_playing;
    zh_lock_release();
    return on;
}

typedef struct zh_start { int32_t (*main)(void); int32_t (*enter)(void); void (*leave)(void); void (*ended)(int32_t); } zh_start;

#ifdef _WIN32
static DWORD WINAPI app_thread(LPVOID arg) {
#else
static void *app_thread(void *arg) {
#endif
    zh_start s = *(zh_start *)arg;
    free(arg);
#ifdef __APPLE__
    pthread_setname_np("zrowui.app");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined(_WIN32)
    typedef HRESULT (WINAPI *set_desc_fn)(HANDLE, PCWSTR);
    set_desc_fn set_desc = (set_desc_fn)(uintptr_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetThreadDescription");
    if (set_desc) (void)set_desc(GetCurrentThread(), L"zrowui.app");
#else
    pthread_setname_np(pthread_self(), "zrowui.app");
#endif
    if (s.enter) s.enter();
    int32_t code = s.main();
    if (s.leave) s.leave();
    zh_stop();
    if (s.ended) s.ended(code);
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int zh_start_app(int32_t (*app_main)(void), int32_t (*enter)(void), void (*leave)(void), void (*ended)(int32_t code)) {
    static int started;
    zh_lock_acquire();
    if (started) { zh_lock_release(); return 0; }
    started = 1;
    zh_lock_release();
    zh_start *s = malloc(sizeof *s);
    if (!s) return -1;
    *s = (zh_start){ app_main, enter, leave, ended };
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 16u << 20, app_thread, s, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!h) {
        free(s);
        return -1;
    }
    CloseHandle(h);
    return 0;
#else
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 16u << 20);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    int rc = pthread_create(&t, &a, app_thread, s);
    pthread_attr_destroy(&a);
    if (rc) free(s);
    return rc;
#endif
}

#endif
#endif
