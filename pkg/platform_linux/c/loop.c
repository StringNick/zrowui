// GLib mechanism only. Lifecycle policy and the bounded transaction slice live in loop.zig.
// Load the stable public C functions, not private GLib structs: cross-building needs only libc.
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "loop.h"

// Linux-only parts of the loop (declared here and in loop.zig; the shared header is the macOS shim's).
enum { ZL_DISPLAY_LOST = 8 };       // wire.LoopReason.display_lost: the Wayland display source lost its connection
enum { ZL_DISPLAY_PRIORITY = 0 };   // G_PRIORITY_DEFAULT: below the lifecycle sources (-100), with the wake source
// The libwayland-client functions the display source calls (loaded by wayland/lib.zig; `display` is a `struct wl_display *`).
typedef struct zl_display_fns {
    int (*get_fd)(void *display);
    int (*prepare_read)(void *display);
    int (*read_events)(void *display);
    void (*cancel_read)(void *display);
    int (*dispatch_pending)(void *display);
    int (*flush)(void *display);
} zl_display_fns;
ZL_HIDDEN int zl_display_attach(void *display, const zl_display_fns *fns);
ZL_HIDDEN void zl_display_detach(void);
ZL_HIDDEN int zl_display_attached(void);
ZL_HIDDEN int zl_main_post(uint32_t delay_ms, void (*work)(void *), void *ctx);

typedef struct GMainContext GMainContext;
typedef struct GMainLoop GMainLoop;
typedef struct GSource GSource;
typedef int (*Callback)(void *);
typedef int (*FdCallback)(int, unsigned, void *);
// GLib's public `GSourceFuncs` (stable since GLib 2.0; the two closure members are unused here).
typedef struct {
    int (*prepare)(GSource *, int *timeout);
    int (*check)(GSource *);
    int (*dispatch)(GSource *, Callback, void *);
    void (*finalize)(GSource *);
    void (*closure_callback)(void);
    void (*closure_marshal)(void);
} GSourceFuncs;
#define GLIB_FUNCTIONS(X) \
    X(GMainContext *, g_main_context_default, (void)) \
    X(int, g_main_context_acquire, (GMainContext *)) \
    X(void, g_main_context_release, (GMainContext *)) \
    X(GMainLoop *, g_main_loop_new, (GMainContext *, int)) \
    X(void, g_main_loop_run, (GMainLoop *)) \
    X(void, g_main_loop_quit, (GMainLoop *)) \
    X(void, g_main_loop_unref, (GMainLoop *)) \
    X(GSource *, g_unix_fd_source_new, (int, unsigned)) \
    X(GSource *, g_unix_signal_source_new, (int)) \
    X(GSource *, g_timeout_source_new, (unsigned)) \
    X(void, g_source_set_priority, (GSource *, int)) \
    X(void, g_source_set_callback, (GSource *, Callback, void *, void (*)(void *))) \
    X(unsigned, g_source_attach, (GSource *, GMainContext *)) \
    X(void, g_source_destroy, (GSource *)) \
    X(void, g_source_unref, (GSource *)) \
    X(GSource *, g_source_new, (GSourceFuncs *, unsigned)) \
    X(void *, g_source_add_unix_fd, (GSource *, int, unsigned)) \
    X(void, g_source_modify_unix_fd, (GSource *, void *, unsigned)) \
    X(void, g_source_remove_unix_fd, (GSource *, void *)) \
    X(unsigned, g_source_query_unix_fd, (GSource *, void *)) \
    X(GSource *, g_idle_source_new, (void)) \
    X(int, g_source_remove, (unsigned)) \
    X(unsigned, g_unix_signal_add_full, (int, int, Callback, void *, void (*)(void *)))
#ifdef ZR_TEST_HOOKS
// TEST ONLY: what `zl_timer_test_fire` needs to dispatch a timer without waiting for it.
#define GLIB_TEST_FUNCTIONS(X) \
    X(void, g_source_set_ready_time, (GSource *, int64_t)) \
    X(int, g_main_context_iteration, (GMainContext *, int))
#else
#define GLIB_TEST_FUNCTIONS(X)
#endif
#define DECLARE(ret, name, args) static ret (*name) args;
GLIB_FUNCTIONS(DECLARE)
GLIB_TEST_FUNCTIONS(DECLARE)
#undef DECLARE
#ifdef ZR_TEST_HOOKS
// TEST ONLY (unit-test builds): the soname GLib is loaded from. A test points it at a missing one to see the refusal, then restores it.
const char *zl_glib_soname = "libglib-2.0.so.0";
#define GLIB_SONAME zl_glib_soname
#else
#define GLIB_SONAME "libglib-2.0.so.0"
#endif
static pthread_mutex_t glib_lock = PTHREAD_MUTEX_INITIALIZER;
static bool glib_available;
// Loads GLib once it can: a failed load (no library, a missing symbol) is not remembered, so a later run retries it.
static bool load_glib(void) {
    pthread_mutex_lock(&glib_lock);
    if (!glib_available) {
        void *image = dlopen(GLIB_SONAME, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
        bool complete = image != NULL;
#define LOAD(ret, name, args) \
        if (complete) { *(void **)(&name) = dlsym(image, #name); complete = name != NULL; }
        GLIB_FUNCTIONS(LOAD)
        GLIB_TEST_FUNCTIONS(LOAD)
#undef LOAD
        if (complete) glib_available = true; // retained: no callback can outlive the image
        else if (image) dlclose(image);
    }
    bool available = glib_available;
    pthread_mutex_unlock(&glib_lock);
    return available;
}
#ifdef ZR_TEST_HOOKS
// TEST ONLY: forgets a completed load, so the next run loads GLib from `zl_glib_soname` again (the image itself stays pinned).
void zl_glib_test_forget(void) {
    pthread_mutex_lock(&glib_lock);
    glib_available = false;
    pthread_mutex_unlock(&glib_lock);
}
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool running, accepting, leaving, wake_pending;
static uint32_t pending_mask, pending_signal;
static zl_host host;
static zl_counters counts;
static GMainContext *context;
static GMainLoop *loop;
static GSource *wake_source, *trigger_source;
static GSource *deadline_source, *grace_source, *after_source, *sigint_source;
static unsigned sigterm_source_id;
static int wake_fd = -1, trigger_fd = -1;

int zl_is_main(void) { return (pid_t)syscall(SYS_gettid) == getpid(); }
static void note_main(void) { if (!zl_is_main()) counts.off_main_calls++; }
static void dispose(GSource **s) {
    if (!*s) return;
    g_source_destroy(*s);
    g_source_unref(*s);
    *s = NULL;
}
static bool signal_fd(int fd) {
    const uint64_t one = 1;
    ssize_t n;
    do { n = write(fd, &one, sizeof one); } while (n < 0 && errno == EINTR);
    return n == sizeof one || (n < 0 && errno == EAGAIN);
}
static void consume_fd(int fd) {
    uint64_t value;
    ssize_t n;
    do { n = read(fd, &value, sizeof value); } while (n < 0 && errno == EINTR);
}
static void fire(uint32_t reason, uint32_t arg) {
    note_main();
    if (!leaving && host.on_trigger(host.user, reason, arg)) {
        leaving = true;
        g_main_loop_quit(loop);
    }
}
static int wake_ready(int fd, unsigned condition, void *data) {
    (void)condition; (void)data;
    note_main();
    pthread_mutex_lock(&lock);
    consume_fd(fd);
    wake_pending = false; // before drain: a concurrent submit must schedule another slice
    pthread_mutex_unlock(&lock);
    if (!leaving) {
        counts.wake_runs++;
        host.on_wake(host.user);
    }
    return 1;
}
static int trigger_ready(int fd, unsigned condition, void *data) {
    (void)condition; (void)data;
    note_main();
    pthread_mutex_lock(&lock);
    consume_fd(fd);
    uint32_t mask = pending_mask, sig = pending_signal;
    pending_mask = 0;
    pthread_mutex_unlock(&lock);
    static const uint32_t order[] = {3, 4, ZL_SIGNAL, ZL_STOP_REQUESTED, ZL_RELOAD}; // a reload last: the weakest reason
    for (unsigned i = 0; i < sizeof order / sizeof order[0]; i++)
        if (mask & (1u << order[i])) fire(order[i], order[i] == ZL_SIGNAL ? sig : 0);
    return 1;
}
static GSource *fd_source(int fd, unsigned condition, int priority, FdCallback cb) {
    GSource *s = g_unix_fd_source_new(fd, condition);
    if (!s) return NULL;
    // GLib's documented G_SOURCE_FUNC conversion, without depending on its headers.
    union { Callback generic; FdCallback fd; } callback = { .fd = cb };
    g_source_set_priority(s, priority);
    g_source_set_callback(s, callback.generic, NULL, NULL);
    if (!g_source_attach(s, context)) { dispose(&s); return NULL; }
    return s;
}
static int deadline_ready(void *data) { (void)data; fire(ZL_DEADLINE, 0); return 0; }
static int grace_ready(void *data) { (void)data; fire(ZL_GRACE_ELAPSED, 0); return 0; }
static int after_ready(void *data) {
    (void)data;
    note_main();
    dispose(&after_source);
    if (running && !leaving) host.on_wake(host.user); // outside a run (the default context iterated by other work) there is no host to wake
    return 0;
}
static GSource *timer_source(uint32_t ms, Callback cb) {
    GSource *s = g_timeout_source_new(ms);
    if (!s) return NULL;
    // Lifecycle timers outrank a continuously re-woken transaction flood.
    g_source_set_priority(s, -100);
    g_source_set_callback(s, cb, NULL, NULL);
    if (!g_source_attach(s, context)) { dispose(&s); return NULL; }
    return s;
}
static int signal_ready(void *data) {
    zl_trigger(host.user, ZL_SIGNAL, (uint32_t)(uintptr_t)data);
    return 1;
}
static int sigterm_ready(void *data) {
    (void)data;
    sigterm_source_id = 0;
    zl_trigger(host.user, ZL_SIGNAL, SIGTERM);
    return 0; // G_SOURCE_REMOVE: GLib finalizes this one-shot watch so a second SIGTERM hits SIG_DFL immediately
}

int zl_wake(void) {
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (accepting) {
        if (wake_pending) rc = 0;
        else if (signal_fd(wake_fd)) {
            wake_pending = true;
            counts.wake_signals++;
            rc = 0;
        }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}
int zl_trigger(void *user, uint32_t reason, uint32_t arg) {
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (accepting && user == host.user && reason < 32) {
        pending_mask |= 1u << reason;
        if (reason == ZL_SIGNAL) pending_signal = arg;
        if (signal_fd(trigger_fd)) rc = 0;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}
int zl_trigger_any(uint32_t reason) {
    pthread_mutex_lock(&lock);
    void *user = accepting ? host.user : NULL;
    pthread_mutex_unlock(&lock);
    return user ? zl_trigger(user, reason, 0) : -1; // zl_trigger checks again under the lock
}
void zl_arm_grace(uint32_t ms) {
    if (!zl_is_main() || !running || grace_source) return;
    grace_source = timer_source(ms, grace_ready);
    if (!grace_source) fire(ZL_GRACE_ELAPSED, 0); // allocation failure cannot leave stop unbounded
}
// The one-shot wake (the inspector's settle and screenshot deadlines). As on macOS it may be armed before a run: the source is on the
// default main context (`context` is that context during a run, NULL = the default for g_source_attach otherwise) and wakes the host only
// inside a run; a run's end disposes it.
int zl_after(uint32_t ms) {
    if (!zl_is_main() || !load_glib()) return -1;
    dispose(&after_source);
    after_source = timer_source(ms, after_ready);
    return after_source ? 0 : -1;
}
void zl_after_cancel(void) { if (zl_is_main() && load_glib()) dispose(&after_source); }

// The repeating extension timer (timer.zig): a timeout source on the default main context, which `zl_run` iterates. Main thread only;
// it may be started before a run (it fires once a run iterates the context). NULL when GLib cannot be loaded or the source fails.
GSource *zl_timer_start(uint32_t ms, Callback tick, void *user) {
    if (!zl_is_main() || !load_glib()) return NULL;
    GSource *s = g_timeout_source_new(ms);
    if (!s) return NULL;
    g_source_set_callback(s, tick, user, NULL);
    if (!g_source_attach(s, g_main_context_default())) { dispose(&s); return NULL; }
    return s;
}
// Main thread only, like `zl_timer_start`: the source is dispatched on the main thread, so destroying it elsewhere would race a tick in
// flight. Off the main thread nothing is destroyed and ZL_NOT_MAIN is returned (`timer.zig` treats it as a contract violation).
int zl_timer_stop(GSource *s) {
    if (!zl_is_main()) return ZL_NOT_MAIN;
    if (s) dispose(&s);
    return ZL_OK;
}
// LX11b: a watch of one transfer fd (wayland/transfer.zig) on the default main context: `cb(fd, condition, user)` on every readiness
// until zl_source_drop. Priority G_PRIORITY_DEFAULT, like the display source: a transfer never starves input. Main thread only (the
// engine runs there); NULL off main, without GLib or when the source cannot be made.
GSource *zl_fd_watch(int fd, unsigned condition, FdCallback cb, void *user) {
    if (!zl_is_main() || !load_glib() || !cb) return NULL;
    GSource *s = g_unix_fd_source_new(fd, condition);
    if (!s) return NULL;
    union { Callback generic; FdCallback fd; } callback = { .fd = cb };
    g_source_set_priority(s, 0);
    g_source_set_callback(s, callback.generic, user, NULL);
    if (!g_source_attach(s, g_main_context_default())) { dispose(&s); return NULL; }
    return s;
}
// Main thread: destroys a watch (also from inside its own callback, which GLib allows) and drops the caller's reference.
void zl_source_drop(GSource *s) {
    if (zl_is_main() && s) dispose(&s);
}
#ifdef ZR_TEST_HOOKS
// TEST ONLY (main thread): makes the timer due now and runs one non-blocking iteration of the default context, so a test dispatches
// a tick without waiting for its interval. Returns whether the iteration dispatched anything. The timer's next due time is then one
// interval from now (GLib re-arms a timeout source after dispatch).
int zl_timer_test_fire(GSource *s) {
    if (!zl_is_main() || !load_glib()) return ZL_NOT_MAIN;
    if (s) g_source_set_ready_time(s, 0);
    return g_main_context_iteration(g_main_context_default(), 0);
}
// TEST ONLY: runs `zl_timer_stop` on another thread and returns its result.
static void *stop_off_main(void *s) { return (void *)(intptr_t)zl_timer_stop(s); }
int zl_timer_test_stop_off_main(GSource *s) {
    pthread_t t;
    if (pthread_create(&t, NULL, stop_off_main, s) != 0) return ZL_FAILED;
    void *rc = NULL;
    pthread_join(t, &rc);
    return (int)(intptr_t)rc;
}
#endif

// The Wayland display source (docs/decisions/wayland.md "Loop"). A real GSource, not an fd callback: the Vulkan driver reads the same
// display fd on its own event queue (inside acquire, present and swapchain creation, on this thread), and an event it reads for our
// default queue sits there without the fd becoming readable again. So `prepare` first dispatches whatever is queued (prepare_read fails
// while the default queue holds events), then announces the read and flushes our requests: the flush on leave, the last thing before
// the context polls, so every request a callback of this iteration made is on the wire before the loop sleeps. `check` reads (or
// cancels the announced read), `dispatch` dispatches the default queue. A read, flush or dispatch failure (the compositor died, a
// protocol error) loses the display once: the fd leaves the poll set and the run gets the trigger ZL_DISPLAY_LOST. Main thread only.
enum { G_IO_IN = 1, G_IO_OUT = 4, G_IO_ERR = 8, G_IO_HUP = 16 };
// The size g_source_new allocates: at least sizeof(GSource) (96 bytes on LP64 GLib 2.x), which this file never reads; the display
// state is the static `disp`, so no layout of GLib's struct is assumed.
#define SOURCE_ALLOC_BOUND 256
static struct {
    GSource *source;
    void *tag;
    void *display;
    zl_display_fns f;
    bool reading, lost, reported, want_out;
} disp;
static void display_lose(void) {
    if (disp.reading) { disp.f.cancel_read(disp.display); disp.reading = false; }
    if (!disp.lost) {
        disp.lost = true;
        if (disp.tag) { g_source_remove_unix_fd(disp.source, disp.tag); disp.tag = NULL; }
    }
}
static int display_prepare(GSource *s, int *timeout) {
    (void)s;
    *timeout = -1;
    if (disp.lost) return !disp.reported;
    // A read announced last iteration whose check GLib skipped (a higher-priority source was ready): cancel it, then start over.
    if (disp.reading) { disp.f.cancel_read(disp.display); disp.reading = false; }
    if (disp.f.prepare_read(disp.display) != 0) return 1; // the default queue holds events another reader queued: dispatch them now
    disp.reading = true;
    bool want_out = false;
    if (disp.f.flush(disp.display) < 0) {
        if (errno != EAGAIN) { display_lose(); return 1; }
        want_out = true; // the socket is full: poll for writable too, flush again next iteration
    }
    if (want_out != disp.want_out) {
        disp.want_out = want_out;
        g_source_modify_unix_fd(disp.source, disp.tag, G_IO_IN | G_IO_ERR | G_IO_HUP | (want_out ? G_IO_OUT : 0));
    }
    return 0;
}
static int display_check(GSource *s) {
    if (disp.lost) return !disp.reported;
    unsigned rev = g_source_query_unix_fd(s, disp.tag);
    if (!disp.reading) return 0; // prepare found queued events (already ready) or did not run: nothing was announced
    disp.reading = false;
    if (rev & (G_IO_IN | G_IO_ERR | G_IO_HUP)) {
        if (disp.f.read_events(disp.display) < 0) display_lose();
        return 1;
    }
    disp.f.cancel_read(disp.display);
    return (rev & G_IO_OUT) != 0; // writable again: dispatch, and the next prepare flushes
}
static int display_dispatch(GSource *s, Callback cb, void *data) {
    (void)s; (void)cb; (void)data;
    note_main();
    if (!disp.lost && disp.f.dispatch_pending(disp.display) < 0) display_lose();
    if (disp.lost && !disp.reported) {
        disp.reported = true;
        fire(ZL_DISPLAY_LOST, 0);
    }
    return 1;
}
static GSourceFuncs display_funcs = { display_prepare, display_check, display_dispatch, NULL, NULL, NULL };

int zl_display_attach(void *display, const zl_display_fns *fns) {
    if (!zl_is_main()) return ZL_NOT_MAIN;
    if (!running || !context) return ZL_UNAVAILABLE;
    if (disp.source) return ZL_RUNNING;
    if (!display || !fns) return ZL_FAILED;
    int fd = fns->get_fd(display);
    if (fd < 0) return ZL_FAILED;
    GSource *s = g_source_new(&display_funcs, SOURCE_ALLOC_BOUND);
    if (!s) return ZL_FAILED;
    memset(&disp, 0, sizeof disp);
    disp.source = s;
    disp.display = display;
    disp.f = *fns;
    disp.tag = g_source_add_unix_fd(s, fd, G_IO_IN | G_IO_ERR | G_IO_HUP);
    g_source_set_priority(s, ZL_DISPLAY_PRIORITY);
    if (!disp.tag || !g_source_attach(s, context)) { dispose(&disp.source); memset(&disp, 0, sizeof disp); return ZL_FAILED; }
    return ZL_OK;
}
// Flushes what is still queued (the flush on leave of a run), cancels an announced read and destroys the source. Idempotent.
static void display_detach(void) {
    if (!disp.source) return;
    if (disp.reading) disp.f.cancel_read(disp.display);
    if (!disp.lost) (void)disp.f.flush(disp.display);
    dispose(&disp.source);
    memset(&disp, 0, sizeof disp);
}
void zl_display_detach(void) { if (zl_is_main()) display_detach(); }
int zl_display_attached(void) { return disp.source != NULL && !disp.lost; }

// Owner-loop readiness watches (ZT2; macOS loop.h ZL_WATCH_*): one-shot GSource slots on the main context, and pidfd_open for
// process exits without reaping the child. All watch callbacks dispatch synchronously on the main thread inside g_main_loop_run.
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
typedef struct {
    GSource *source;
    void *tag;
    int owned_fd;
    unsigned events;
    bool armed;
    bool cancelling;
    bool immediate;
} zl_watch_slot;
static zl_watch_slot watches[ZL_WATCH_SLOTS];
static _Atomic uint64_t watch_ready;

static zl_watch_slot *watch_of_source(GSource *s, uint32_t *out_slot) {
    for (uint32_t i = 0; i < ZL_WATCH_SLOTS; i++) {
        if (watches[i].source == s) {
            if (out_slot) *out_slot = i;
            return &watches[i];
        }
    }
    return NULL;
}
static int watch_prepare(GSource *s, int *timeout) {
    *timeout = -1;
    zl_watch_slot *w = watch_of_source(s, NULL);
    if (!w || !w->armed || w->cancelling) return 0;
    return w->immediate ? 1 : 0;
}
static int watch_check(GSource *s) {
    zl_watch_slot *w = watch_of_source(s, NULL);
    if (!w || !w->armed || w->cancelling) return 0;
    if (w->immediate) return 1;
    return (g_source_query_unix_fd(s, w->tag) & w->events) != 0;
}
static int watch_dispatch(GSource *s, Callback cb, void *data) {
    (void)cb; (void)data;
    note_main();
    uint32_t slot = 0;
    zl_watch_slot *w = watch_of_source(s, &slot);
    if (w && w->armed && !w->cancelling) {
        w->armed = false;
        if (w->tag) g_source_modify_unix_fd(s, w->tag, 0);
        atomic_fetch_or(&watch_ready, (uint64_t)1 << slot);
        zl_wake();
    }
    return 1;
}
static GSourceFuncs watch_funcs = { watch_prepare, watch_check, watch_dispatch, NULL, NULL, NULL };

static void watch_reset_all(void) {
    for (uint32_t i = 0; i < ZL_WATCH_SLOTS; i++) {
        dispose(&watches[i].source);
        if (watches[i].owned_fd >= 0) close(watches[i].owned_fd);
        memset(&watches[i], 0, sizeof watches[i]);
        watches[i].owned_fd = -1;
    }
    atomic_store(&watch_ready, 0);
}

static int watch_create(uint32_t slot, int fd, int owned_fd, unsigned events, bool immediate) {
    pthread_mutex_lock(&lock);
    bool is_accepting = accepting;
    GMainContext *ctx = context;
    pthread_mutex_unlock(&lock);
    if (!is_accepting || !ctx) {
        if (owned_fd >= 0) close(owned_fd);
        return ZL_WATCH_NO_LOOP;
    }
    if (watches[slot].source) {
        if (owned_fd >= 0) close(owned_fd);
        return ZL_WATCH_BUSY;
    }
    GSource *s = g_source_new(&watch_funcs, SOURCE_ALLOC_BOUND);
    if (!s) {
        if (owned_fd >= 0) close(owned_fd);
        return ZL_WATCH_BAD_TARGET;
    }
    void *tag = NULL;
    if (!immediate) {
        tag = g_source_add_unix_fd(s, fd, 0);
        if (!tag) {
            dispose(&s);
            if (owned_fd >= 0) close(owned_fd);
            return ZL_WATCH_BAD_TARGET;
        }
    }
    g_source_set_priority(s, 0);
    g_source_set_callback(s, NULL, NULL, NULL);
    if (!g_source_attach(s, ctx)) {
        dispose(&s);
        if (owned_fd >= 0) close(owned_fd);
        return ZL_WATCH_BAD_TARGET;
    }
    watches[slot] = (zl_watch_slot){
        .source = s,
        .tag = tag,
        .owned_fd = owned_fd,
        .events = events,
        .armed = false,
        .cancelling = false,
        .immediate = immediate,
    };
    return ZL_WATCH_OK;
}

ZL_HIDDEN int zl_watch_fd(uint32_t slot, int32_t fd, uint32_t want_write) {
    if (!zl_is_main()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS || fd < 0 || fcntl(fd, F_GETFD) == -1) return ZL_WATCH_BAD_TARGET;
    unsigned events = (want_write ? G_IO_OUT : G_IO_IN) | G_IO_ERR | G_IO_HUP;
    return watch_create(slot, fd, -1, events, false);
}

ZL_HIDDEN int zl_watch_proc(uint32_t slot, int32_t pid) {
    if (!zl_is_main()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS || pid <= 0) return ZL_WATCH_BAD_TARGET;
    int pfd = (int)syscall(SYS_pidfd_open, pid, 0u);
    if (pfd >= 0) {
        fcntl(pfd, F_SETFD, FD_CLOEXEC);
        return watch_create(slot, pfd, pfd, G_IO_IN | G_IO_ERR | G_IO_HUP, false);
    }
    if (errno == ESRCH) return watch_create(slot, -1, -1, 0, true);
    return ZL_WATCH_BAD_TARGET;
}

ZL_HIDDEN int zl_watch_arm(uint32_t slot) {
    if (!zl_is_main()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS) return ZL_WATCH_BAD_TARGET;
    pthread_mutex_lock(&lock);
    bool is_accepting = accepting;
    pthread_mutex_unlock(&lock);
    zl_watch_slot *w = &watches[slot];
    if (!is_accepting) return ZL_WATCH_NO_LOOP;
    if (!w->source) return ZL_WATCH_NOT_WATCHING;
    if (w->cancelling) return ZL_WATCH_BUSY;
    if (!w->armed) {
        w->armed = true;
        if (w->immediate) {
            atomic_fetch_or(&watch_ready, (uint64_t)1 << slot);
            zl_wake();
        } else if (w->tag) {
            g_source_modify_unix_fd(w->source, w->tag, w->events);
        }
    }
    return ZL_WATCH_OK;
}

ZL_HIDDEN int zl_watch_cancel_begin(uint32_t slot) {
    if (!zl_is_main()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS) return ZL_WATCH_BAD_TARGET;
    zl_watch_slot *w = &watches[slot];
    if (w->source && !w->cancelling) {
        w->cancelling = true;
        w->armed = false;
        if (w->tag) g_source_modify_unix_fd(w->source, w->tag, 0);
    }
    return ZL_WATCH_OK;
}

ZL_HIDDEN uint64_t zl_watch_cancel_wait(uint64_t slots) {
    if (!zl_is_main()) return slots;
    uint64_t stuck = 0;
    for (uint32_t slot = 0; slot < ZL_WATCH_SLOTS; slot++) {
        const uint64_t bit = (uint64_t)1 << slot;
        if (!(slots & bit)) continue;
        zl_watch_slot *w = &watches[slot];
        if (!w->source) continue;
        if (!w->cancelling) {
            stuck |= bit;
            continue;
        }
        dispose(&w->source);
        if (w->owned_fd >= 0) close(w->owned_fd);
        memset(w, 0, sizeof *w);
        w->owned_fd = -1;
        atomic_fetch_and(&watch_ready, ~bit);
    }
    return stuck;
}

ZL_HIDDEN uint64_t zl_watch_ready_mask(void) { return atomic_load(&watch_ready); }

ZL_HIDDEN int zl_watch_take(uint32_t slot) {
    if (slot >= ZL_WATCH_SLOTS) return 0;
    const uint64_t bit = (uint64_t)1 << slot;
    return (atomic_fetch_and(&watch_ready, ~bit) & bit) != 0;
}

// The main queue (platform/linux/main_queue.zig): one-shot work on the default main context from any thread. g_source_attach is
// thread-safe and wakes the context's owner (GLib's own eventfd wakeup) when another thread has acquired it, so a post from a Worker
// or a GPU completion thread runs at the main thread's next iteration: inside zl_run, or in any other iteration of the default context
// on the main thread. Priority G_PRIORITY_DEFAULT, like the window's own sources: posts do not wait behind idle work.
typedef struct { void (*work)(void *); void *ctx; } Post;
static int run_post(void *data) {
    Post *p = data;
    note_main();
    p->work(p->ctx);
    return 0; // one shot
}
int zl_main_post(uint32_t delay_ms, void (*work)(void *), void *ctx) {
    if (!work || !load_glib()) return ZL_UNAVAILABLE;
    Post *p = malloc(sizeof *p);
    if (!p) return ZL_FAILED;
    p->work = work;
    p->ctx = ctx;
    GSource *s = delay_ms ? g_timeout_source_new(delay_ms) : g_idle_source_new();
    if (!s) { free(p); return ZL_FAILED; }
    g_source_set_priority(s, 0);
    g_source_set_callback(s, run_post, p, free);
    unsigned id = g_source_attach(s, g_main_context_default());
    g_source_unref(s); // the context holds it until it ran (and freed `p` through the destroy notify)
    return id ? ZL_OK : ZL_FAILED;
}

int zl_run(const zl_host *h, zl_counters *out) {
    if (!zl_is_main()) return ZL_NOT_MAIN;
    if (!load_glib()) return ZL_UNAVAILABLE;
    pthread_mutex_lock(&lock);
    if (running) { pthread_mutex_unlock(&lock); return ZL_RUNNING; }
    running = true;
    host = *h;
    memset(&counts, 0, sizeof counts);
    pending_mask = pending_signal = 0;
    wake_pending = leaving = false;
    pthread_mutex_unlock(&lock);
    int rc = ZL_UNAVAILABLE;
    context = g_main_context_default();
    bool acquired = g_main_context_acquire(context) != 0;
    if (!acquired) goto cleanup;
    loop = g_main_loop_new(context, 0);
    if (!loop) goto cleanup;
    wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    trigger_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wake_fd < 0 || trigger_fd < 0) goto cleanup;
    wake_source = fd_source(wake_fd, 1 /* G_IO_IN */, 0, wake_ready);
    trigger_source = fd_source(trigger_fd, 1, -100, trigger_ready);
    if (!wake_source || !trigger_source) goto cleanup;
    if (h->deadline_ms) {
        deadline_source = timer_source(h->deadline_ms, deadline_ready);
        if (!deadline_source) goto cleanup;
    }
    if (h->handle_signals) {
        sigint_source = g_unix_signal_source_new(SIGINT);
        if (!sigint_source) goto cleanup;
        g_source_set_priority(sigint_source, -100);
        g_source_set_callback(sigint_source, signal_ready, (void *)(uintptr_t)SIGINT, NULL);
        if (!g_source_attach(sigint_source, context)) goto cleanup;

        // SIGTERM is one-shot through g_unix_signal_add_full (no retained ref, G_SOURCE_REMOVE in sigterm_ready):
        // first SIGTERM starts a bounded clean stop, second SIGTERM terminates immediately via SIG_DFL.
        sigterm_source_id = g_unix_signal_add_full(-100, SIGTERM, sigterm_ready, NULL, NULL);
        if (!sigterm_source_id) goto cleanup;
    }
    pthread_mutex_lock(&lock);
    accepting = true;
    pthread_mutex_unlock(&lock);
    for (uint32_t i = 0; i < ZL_WATCH_SLOTS; i++) {
        memset(&watches[i], 0, sizeof watches[i]);
        watches[i].owned_fd = -1;
    }
    atomic_store(&watch_ready, 0);
    if (host.on_ready(host.user)) { rc = ZL_FAILED; goto cleanup; }
    zl_wake();
    g_main_loop_run(loop);
    display_detach(); // the flush on leave: requests the last callbacks made reach the compositor before the run ends
    host.on_stopped(host.user);
    rc = ZL_OK;
cleanup:
    watch_reset_all();
    display_detach();
    pthread_mutex_lock(&lock);
    accepting = false;
    pthread_mutex_unlock(&lock);
    // Every callback is on this acquired context: destroy joins them synchronously,
    // unlike dispatch cancellation there are no outstanding I/O handler epilogues.
    dispose(&wake_source); dispose(&trigger_source);
    dispose(&deadline_source); dispose(&grace_source); dispose(&after_source);
    dispose(&sigint_source);
    if (sigterm_source_id) {
        g_source_remove(sigterm_source_id);
        sigterm_source_id = 0;
    }
    if (wake_fd >= 0) close(wake_fd);
    if (trigger_fd >= 0) close(trigger_fd);
    wake_fd = trigger_fd = -1;
    if (loop) g_main_loop_unref(loop);
    loop = NULL;
    if (acquired) g_main_context_release(context);
    context = NULL;
    pthread_mutex_lock(&lock);
    if (out) *out = counts;
    memset(&host, 0, sizeof host);
    running = false;
    pthread_mutex_unlock(&lock);
    return rc;
}
