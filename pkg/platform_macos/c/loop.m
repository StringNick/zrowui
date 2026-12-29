// See loop.h. Objective-C with ARC; all AppKit use is on the main thread.
#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/task_policy.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "loop.h"
#include "prewarm.h"
#include "services.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool running;
static _Atomic bool pump_mode;
static bool app_launched;
static bool deferred_activate;
static id<NSObject> inspect_activity;
static uint32_t inspect_activity_refs;

enum { ZL_WAKE_SUBTYPE = 0x5A57 };
static const NSInteger zl_wake_magic = 0x5A523357;

void zl_inspect_activity(int active) {
    pthread_mutex_lock(&lock);
    if (active) {
        if (inspect_activity_refs == 0) {
            @autoreleasepool {
                inspect_activity = [NSProcessInfo.processInfo
                    beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
                                      reason:@"zrowui inspector"];
            }
        }
        inspect_activity_refs += 1;
    } else if (inspect_activity_refs > 0) {
        inspect_activity_refs -= 1;
        if (inspect_activity_refs == 0 && inspect_activity != nil) {
            id<NSObject> token = inspect_activity;
            inspect_activity = nil;
            pthread_mutex_unlock(&lock);
            @autoreleasepool {
                [NSProcessInfo.processInfo endActivity:token];
            }
            return;
        }
    }
    pthread_mutex_unlock(&lock);
}

int zl_inspect_activity_active(void) {
    pthread_mutex_lock(&lock);
    const int active = inspect_activity != nil && inspect_activity_refs > 0;
    pthread_mutex_unlock(&lock);
    return active;
}
typedef struct {
    dispatch_source_t source;  // nil: the slot is free
    dispatch_group_t done;     // entered at creation, left by the cancel handler: confirms this watch's cancel
    bool armed;                // armed == resumed. A new or disarmed source is suspended; a cancelled one is resumed only to be cancelled
    bool cancelling;           // set by cancel and teardown; from then on the handler never suspends the source
    bool unconfirmed;          // a cancel did not finish in time; counted in watch_unconfirmed until it does
} zl_watch_slot;
typedef struct zl_run_record {
    zl_host host;
    // Guarded by `lock`: while false no source is signalled and no request is queued.
    bool accepting;
    uint32_t pending_mask;  // bit per trigger reason
    uint32_t pending_signal;
    _Atomic bool wake_pending;
    // Main thread only: set when a trigger decided to leave. An already-signalled wake must not drain
    // after that: ready_exit has no refill, so post-leave drains would empty the flood and delay exit
    // until it is gone (ExitWaitedForFlood), while grace/second_signal refill 1-for-1 and hide it.
    bool leaving;
    bool pump_woke;
    _Atomic bool pump_wake_posted;
    _Atomic uint32_t c_wake_signals, c_wake_runs, c_off_main;
    CFRunLoopSourceRef wake_source, trigger_source;
    CFRunLoopTimerRef deadline_timer, grace_timer, after_timer;
    dispatch_queue_t io_queue;
    dispatch_group_t cancellations;
    dispatch_source_t signal_sources[2];
    struct sigaction previous_signals[2];
    zl_watch_slot watches[ZL_WATCH_SLOTS];
    _Atomic uint64_t watch_ready;  // bit per slot: an event fired and the owner has not taken it yet
    uint32_t watch_unconfirmed;    // guarded by `lock`; while > 0 teardown reports LOOP_RESULT_TEARDOWN_FAILED
} zl_run_record;
static zl_run_record run;

// Owner wake trace (ZROWUI_WAKE_TRACE=<file>, docs/CONTRACT.md "Loop and lifecycle", owner wake): one record per wake request, wake run and
// display link tick, written to the file when the loop ends. Diagnostics only: off (the variable unset) it costs one load and a branch per
// record point. The ring is allocated once, the first time a run finds the variable, and never freed: a producer thread still inside
// zl_wake after the loop ended must not write into freed memory. Records past its capacity are counted, not kept.
enum { ZL_TRACE_CAP = 1 << 16 };
typedef struct {
    uint64_t t, cpu;  // CLOCK_UPTIME_RAW ns (the zrowui_clock_ns base); thread CPU ns for tick records, else 0
    uint32_t kind;
} zl_trace_rec;
static zl_trace_rec *_Atomic trace_ring;
static _Atomic uint32_t trace_len;

ZL_HIDDEN void zl_trace(uint32_t kind) {
    zl_trace_rec *ring = atomic_load_explicit(&trace_ring, memory_order_acquire);
    if (!ring) return;
    uint32_t i = atomic_fetch_add_explicit(&trace_len, 1, memory_order_relaxed);
    if (i >= ZL_TRACE_CAP) return;
    const bool tick = kind == ZL_TRACE_TICK_ENTER || kind == ZL_TRACE_TICK_EXIT;
    ring[i] = (zl_trace_rec){ .t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), .cpu = tick ? clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) : 0, .kind = kind };
}

static void trace_begin(void) {
    if (!getenv("ZROWUI_WAKE_TRACE")) {
        atomic_store(&trace_ring, NULL);
        return;
    }
    static zl_trace_rec *storage;
    if (!storage) storage = calloc(ZL_TRACE_CAP, sizeof *storage);
    atomic_store(&trace_len, 0);
    atomic_store_explicit(&trace_ring, storage, memory_order_release);  // NULL when calloc failed: no trace
}

// After the loop: stop recording, then write "kind t_ns cpu_ns" lines (kinds in loop.h) and a last "dropped n" line.
static void trace_end(void) {
    zl_trace_rec *ring = atomic_exchange(&trace_ring, NULL);
    const char *path = getenv("ZROWUI_WAKE_TRACE");
    if (!ring || !path) return;
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "zrowui: ZROWUI_WAKE_TRACE: cannot open %s\n", path);
        return;
    }
    uint32_t n = atomic_load(&trace_len);
    const uint32_t kept = n < ZL_TRACE_CAP ? n : ZL_TRACE_CAP;
    // A producer that took an index just before the exchange may still be writing it: its record reads as kind 0 or stale, never out of bounds.
    for (uint32_t i = 0; i < kept; i++)
        fprintf(f, "%u %llu %llu\n", ring[i].kind, (unsigned long long)ring[i].t, (unsigned long long)ring[i].cpu);
    fprintf(f, "dropped %u\n", n - kept);
    fclose(f);
}

static const int signal_numbers[2] = {SIGINT, SIGTERM};

static void note_main(void) {
    if (!pthread_main_np()) atomic_fetch_add(&run.c_off_main, 1);
}

static NSEvent *cached_wake_event = nil;

static void post_wake_event(void) {
    if (!cached_wake_event) {
        cached_wake_event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                               location:NSZeroPoint
                                          modifierFlags:0
                                              timestamp:0
                                           windowNumber:0
                                                context:nil
                                                subtype:(short)ZL_WAKE_SUBTYPE
                                                  data1:zl_wake_magic
                                                  data2:0];
    }
    if (cached_wake_event) [NSApp postEvent:cached_wake_event atStart:NO];
}

static void pump_notify_main(void) {
    if (!atomic_load_explicit(&pump_mode, memory_order_relaxed)) return;
    run.pump_woke = true;
    if (!atomic_exchange(&run.pump_wake_posted, true)) post_wake_event();
}

static void leave_loop(void) {
    zs_services_stop();  // menu tracking and open panels would outlive -[NSApplication stop:]; a no-op when none started
    // -[NSApplication stop:] only takes effect after the next event: post one so it does at once.
    [NSApp stop:nil];
    NSEvent *e = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                   timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0];
    [NSApp postEvent:e atStart:YES];
}

static void fire(uint32_t reason, uint32_t arg) {
    if (run.host.on_trigger && run.host.on_trigger(run.host.user, reason, arg)) {
        run.leaving = true; // suppress further wake drains; the loop is exiting, the flood stays queued
        if (atomic_load_explicit(&pump_mode, memory_order_relaxed)) {
            pump_notify_main();
        } else {
            leave_loop();
        }
    }
}

static void wake_perform(void *info) {
    (void)info;
    note_main();
    zl_trace(ZL_TRACE_WAKE_RUN);
    atomic_store(&run.wake_pending, false);  // before draining: a submit during the drain signals again
    if (run.leaving) return; // after the leave decision: no drain, the flood stays queued for the owner
    atomic_fetch_add(&run.c_wake_runs, 1);
    if (run.host.on_wake) run.host.on_wake(run.host.user);
    pump_notify_main();
    zl_trace(ZL_TRACE_WAKE_DONE);
}

static void trigger_perform(void *info) {
    (void)info;
    note_main();
    pthread_mutex_lock(&lock);
    uint32_t mask = run.pending_mask, sig = run.pending_signal;
    run.pending_mask = 0;
    pthread_mutex_unlock(&lock);
    // Order: Worker exit and signals before a plain stop request, a reload last (the weakest reason).
    static const uint32_t order[] = {3, 4, ZL_SIGNAL, ZL_STOP_REQUESTED, ZL_RELOAD};
    for (unsigned i = 0; i < sizeof order / sizeof order[0]; i++)
        if (mask & (1u << order[i])) fire(order[i], order[i] == ZL_SIGNAL ? sig : 0);
}

static void deadline_fired(CFRunLoopTimerRef t, void *info) {
    (void)t; (void)info;
    note_main();
    fire(ZL_DEADLINE, 0);
}

static void grace_fired(CFRunLoopTimerRef t, void *info) {
    (void)t; (void)info;
    note_main();
    fire(ZL_GRACE_ELAPSED, 0);
}

// AI0c: one-shot "wake the owner after ms" for the inspector's absolute settle deadline. It is not a recurring poll. Outside a running loop it
// still returns success (a headless test may arm it) but firing is a no-op instead of touching the loop's host.
static void after_fired(CFRunLoopTimerRef t, void *info) {
    (void)info;
    run.after_timer = NULL;
    CFRelease(t);
    if (!running || !run.accepting) return;
    note_main();
    if (run.host.on_wake) run.host.on_wake(run.host.user);
    pump_notify_main();
}

int zl_wake(void) {
    if (atomic_exchange(&run.wake_pending, true)) {  // one pending signal is enough: its run clears the flag BEFORE it drains
        zl_trace(ZL_TRACE_WAKE_LATCHED);
        return 0;
    }
    // Nobody to call and already on the owner: the pump only has to turn once more. A host with an `on_wake` is called from the loop, never
    // from inside its own call.
    if (atomic_load_explicit(&pump_mode, memory_order_relaxed) && pthread_main_np() && !run.host.on_wake) {
        if (run.accepting && !run.leaving) {
            atomic_fetch_add(&run.c_wake_signals, 1);
            zl_trace(ZL_TRACE_WAKE_SIGNALLED);
            zl_trace(ZL_TRACE_WAKE_RUN);
            atomic_store(&run.wake_pending, false);
            atomic_fetch_add(&run.c_wake_runs, 1);
            pump_notify_main();
            zl_trace(ZL_TRACE_WAKE_DONE);
            return 0;
        }
        atomic_store(&run.wake_pending, false);
        return -1;
    }
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (run.accepting) {
        atomic_fetch_add(&run.c_wake_signals, 1);
        zl_trace(ZL_TRACE_WAKE_SIGNALLED);
        CFRunLoopSourceSignal(run.wake_source);
        CFRunLoopWakeUp(CFRunLoopGetMain());
        rc = 0;
    } else {
        // Not signalled (before the loop accepts, or after it stopped): the flag must not stay set, or the wake that
        // zl_run raises once it accepts, and every later one, would be swallowed above and nothing would ever drain.
        // Whoever returned 0 on seeing our flag did so before the loop accepted, which that first wake covers.
        atomic_store(&run.wake_pending, false);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int zl_trigger(void *user, uint32_t reason, uint32_t arg) {
    pthread_mutex_lock(&lock);
    int rc = -1;
    if (run.accepting && run.host.user == user && reason < 32) {
        run.pending_mask |= 1u << reason;
        if (reason == ZL_SIGNAL) run.pending_signal = arg;
        CFRunLoopSourceSignal(run.trigger_source);
        CFRunLoopWakeUp(CFRunLoopGetMain());
        rc = 0;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int zl_trigger_any(uint32_t reason) {
    pthread_mutex_lock(&lock);
    void *user = run.accepting ? run.host.user : NULL;
    pthread_mutex_unlock(&lock);
    // zl_trigger checks again under the lock that the loop of `user` still accepts.
    return user ? zl_trigger(user, reason, 0) : -1;
}

void zl_arm_grace(uint32_t ms) {
    if (!pthread_main_np() || run.grace_timer) return;
    run.grace_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + ms / 1000.0, 0, 0, 0, grace_fired, NULL);
    if (run.grace_timer) CFRunLoopAddTimer(CFRunLoopGetMain(), run.grace_timer, kCFRunLoopCommonModes);
}

int zl_after(uint32_t ms) {
    if (!pthread_main_np()) return -1;
    if (run.after_timer) {
        CFRunLoopTimerInvalidate(run.after_timer);
        CFRelease(run.after_timer);
        run.after_timer = NULL;
    }
    run.after_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + (double)ms / 1000.0, 0, 0, 0, after_fired, NULL);
    if (!run.after_timer) return -1;
    CFRunLoopAddTimer(CFRunLoopGetMain(), run.after_timer, kCFRunLoopCommonModes);
    return 0;
}

void zl_after_cancel(void) {
    if (!pthread_main_np() || !run.after_timer) return;
    CFRunLoopTimerInvalidate(run.after_timer);
    CFRelease(run.after_timer);
    run.after_timer = NULL;
}

static void ignore_signal(int number) {
    (void)number;  // see install_signals
}

static void install_signals(void) {
    for (unsigned i = 0; i < 2; i++) {
        const int number = signal_numbers[i];
        // A no-op HANDLER rather than SIG_IGN: the dispatch source still sees the signal, the default action
        // (terminate) is suppressed, and exec resets handlers to default, so children spawned meanwhile do not
        // inherit an ignored SIGINT/SIGTERM (SIG_IGN would survive exec).
        struct sigaction quiet;
        memset(&quiet, 0, sizeof quiet);
        quiet.sa_handler = ignore_signal;
        quiet.sa_flags = SA_RESTART;
        sigemptyset(&quiet.sa_mask);
        sigaction(number, &quiet, &run.previous_signals[i]);
        // The handler block is an ordinary queue block, not an async-signal-context handler, so it may take locks.
        run.signal_sources[i] = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, (uintptr_t)number, 0, run.io_queue);
        dispatch_group_enter(run.cancellations);
        dispatch_source_set_event_handler(run.signal_sources[i], ^{
            zl_trigger(run.host.user, ZL_SIGNAL, (uint32_t)number);
        });
        dispatch_source_set_cancel_handler(run.signal_sources[i], ^{
            dispatch_group_leave(run.cancellations);
        });
        dispatch_resume(run.signal_sources[i]);
    }
}

// ZT2 readiness watches. The extension layer (src/ext/io.zig) owns the slots and their tokens; the shim owns only the dispatch
// sources. A handler touches its own slot and the atomic ready word, then wakes the loop; the owner takes the bit on its drain.
// One-shot: a source suspends itself when it fires and waits for zl_watch_arm. Each cancel handler also leaves `cancellations`,
// so teardown waits for every watch like it waits for the signal and write sources.
static const int64_t watch_cancel_timeout_ns = 2 * NSEC_PER_SEC;
_Static_assert(ZL_WATCH_SLOTS == 64, "the ready word has one bit per slot");

static void watch_fired(uint32_t slot) {  // io_queue
    pthread_mutex_lock(&lock);
    zl_watch_slot *w = &run.watches[slot];
    atomic_fetch_or(&run.watch_ready, (uint64_t)1 << slot);
    if (w->armed && !w->cancelling) {  // one-shot: the owner re-arms once it has taken this event
        w->armed = false;
        dispatch_suspend(w->source);
    }
    pthread_mutex_unlock(&lock);
    zl_wake();  // after the bit: the drain that takes it runs after this wake, or after a wake already pending
}

// Caller holds `lock`. libdispatch never runs the cancel handler of a suspended source, so a suspended one is resumed first.
static void watch_begin_cancel_locked(zl_watch_slot *w) {
    if (w->cancelling) return;
    w->cancelling = true;
    if (!w->armed) {
        w->armed = true;
        dispatch_resume(w->source);
    }
    dispatch_source_cancel(w->source);
}

// Caller holds `lock`, once the cancel handler has run. Clearing the bit keeps an event that fired for the cancelled watch
// from reaching the watch that takes the slot next.
static void watch_release_locked(uint32_t slot) {
    zl_watch_slot *w = &run.watches[slot];
    if (w->unconfirmed) {
        w->unconfirmed = false;
        run.watch_unconfirmed--;
    }
    atomic_fetch_and(&run.watch_ready, ~((uint64_t)1 << slot));
    w->source = nil;
    w->done = nil;
    w->armed = false;
    w->cancelling = false;
}

static int watch_start(uint32_t slot, dispatch_source_type_t type, uintptr_t handle, unsigned long mask) {
    int rc = ZL_WATCH_OK;
    pthread_mutex_lock(&lock);
    if (!run.accepting || !run.io_queue) {
        rc = ZL_WATCH_NO_LOOP;
    } else if (run.watches[slot].source) {
        rc = ZL_WATCH_BUSY;  // occupied, or cancelled but not confirmed yet
    } else {
        dispatch_source_t source = dispatch_source_create(type, handle, mask, run.io_queue);
        if (!source) {
            rc = ZL_WATCH_BAD_TARGET;
        } else {
            dispatch_group_t done = dispatch_group_create();
            dispatch_group_t all = run.cancellations;  // captured now: the global is nil once the loop has ended
            dispatch_group_enter(done);
            dispatch_group_enter(all);
            dispatch_source_set_event_handler(source, ^{ watch_fired(slot); });
            dispatch_source_set_cancel_handler(source, ^{
                dispatch_group_leave(done);
                dispatch_group_leave(all);
            });
            run.watches[slot].source = source;
            run.watches[slot].done = done;  // created suspended: disarmed until zl_watch_arm
        }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

ZL_HIDDEN int zl_watch_fd(uint32_t slot, int32_t fd, uint32_t want_write) {
    if (!pthread_main_np()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS || fd < 0 || fcntl(fd, F_GETFD) == -1) return ZL_WATCH_BAD_TARGET;
    return watch_start(slot, want_write ? DISPATCH_SOURCE_TYPE_WRITE : DISPATCH_SOURCE_TYPE_READ, (uintptr_t)fd, 0);
}

ZL_HIDDEN int zl_watch_proc(uint32_t slot, int32_t pid) {
    if (!pthread_main_np()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS || pid <= 0) return ZL_WATCH_BAD_TARGET;
    return watch_start(slot, DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)pid, DISPATCH_PROC_EXIT);
}

ZL_HIDDEN int zl_watch_arm(uint32_t slot) {
    if (!pthread_main_np()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS) return ZL_WATCH_BAD_TARGET;
    int rc = ZL_WATCH_OK;
    pthread_mutex_lock(&lock);
    zl_watch_slot *w = &run.watches[slot];
    if (!run.accepting) {
        rc = ZL_WATCH_NO_LOOP;
    } else if (!w->source) {
        rc = ZL_WATCH_NOT_WATCHING;
    } else if (w->cancelling) {
        rc = ZL_WATCH_BUSY;
    } else if (!w->armed) {
        w->armed = true;
        dispatch_resume(w->source);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

// Starts the cancel of a live slot and returns at once: its handler delivers no event for the watch from now on. A free slot has
// nothing to cancel, so the call succeeds.
ZL_HIDDEN int zl_watch_cancel_begin(uint32_t slot) {
    if (!pthread_main_np()) return ZL_WATCH_NOT_MAIN;
    if (slot >= ZL_WATCH_SLOTS) return ZL_WATCH_BAD_TARGET;
    pthread_mutex_lock(&lock);
    if (run.watches[slot].source) watch_begin_cancel_locked(&run.watches[slot]);
    pthread_mutex_unlock(&lock);
    return ZL_WATCH_OK;
}

// One wait for the begun cancels in `slots`. The deadline is taken once for the whole call, so N stuck watches cost one bound, not N.
// A slot whose cancel is confirmed is released. A slot is returned (stays busy, counted as unconfirmed until a later wait or teardown
// confirms it, so the loop reports teardown failed meanwhile) when its cancel is not confirmed in time, or was never begun.
ZL_HIDDEN uint64_t zl_watch_cancel_wait(uint64_t slots) {
    if (!pthread_main_np()) return slots;
    const dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, watch_cancel_timeout_ns);
    uint64_t stuck = 0;
    for (uint32_t slot = 0; slot < ZL_WATCH_SLOTS; slot++) {
        const uint64_t bit = (uint64_t)1 << slot;
        if (!(slots & bit)) continue;
        pthread_mutex_lock(&lock);
        zl_watch_slot *w = &run.watches[slot];
        if (!w->source) {  // free: nothing to confirm
            pthread_mutex_unlock(&lock);
            continue;
        }
        if (!w->cancelling) {  // live but never begun: no cancel handler is going to confirm it
            pthread_mutex_unlock(&lock);
            stuck |= bit;
            continue;
        }
        dispatch_group_t done = w->done;
        pthread_mutex_unlock(&lock);
        // Waits without the lock: the handler takes it.
        if (dispatch_group_wait(done, deadline) != 0) {
            pthread_mutex_lock(&lock);
            if (!run.watches[slot].unconfirmed) {
                run.watches[slot].unconfirmed = true;
                run.watch_unconfirmed++;
            }
            pthread_mutex_unlock(&lock);
            stuck |= bit;
            continue;
        }
        pthread_mutex_lock(&lock);
        watch_release_locked(slot);
        pthread_mutex_unlock(&lock);
    }
    return stuck;
}

ZL_HIDDEN uint64_t zl_watch_ready_mask(void) { return atomic_load(&run.watch_ready); }

ZL_HIDDEN int zl_watch_take(uint32_t slot) {
    if (slot >= ZL_WATCH_SLOTS) return 0;
    const uint64_t bit = (uint64_t)1 << slot;
    return (atomic_fetch_and(&run.watch_ready, ~bit) & bit) != 0;
}

// Teardown, caller holds `lock`: cancels every live watch, so each cancel handler leaves `cancellations`.
static void watch_teardown_begin_locked(void) {
    for (uint32_t i = 0; i < ZL_WATCH_SLOTS; i++)
        if (run.watches[i].source) watch_begin_cancel_locked(&run.watches[i]);
}

// Teardown, after the bounded wait on `cancellations`: frees each slot whose cancel handler ran and counts the others as unconfirmed.
static void watch_teardown_end(void) {
    pthread_mutex_lock(&lock);
    for (uint32_t i = 0; i < ZL_WATCH_SLOTS; i++) {
        zl_watch_slot *w = &run.watches[i];
        if (!w->source) continue;
        if (dispatch_group_wait(w->done, DISPATCH_TIME_NOW) == 0) {
            watch_release_locked(i);
        } else if (!w->unconfirmed) {
            w->unconfirmed = true;
            run.watch_unconfirmed++;
        }
    }
    pthread_mutex_unlock(&lock);
}

// Cancels every source, waits ONCE for all cancel handlers (bounded), joins the queue, restores dispositions.
// Returns 0, or -1 if a cancel handler did not finish in time (reported to the caller; do not unload).
static int teardown_sources(void) {
    pthread_mutex_lock(&lock);
    watch_teardown_begin_locked();  // ZT2: every readiness watch is cancelled with the others
    pthread_mutex_unlock(&lock);
    if (run.host.handle_signals)
        for (unsigned i = 0; i < 2; i++) dispatch_source_cancel(run.signal_sources[i]);
    int rc = dispatch_group_wait(run.cancellations, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) == 0 ? 0 : -1;
    watch_teardown_end();  // frees the watches whose cancel finished, counts the rest
    if (rc == 0) dispatch_sync(run.io_queue, ^{});  // join the handler epilogues
    if (run.host.handle_signals) {
        // Known limits (CONTRACT): this overwrites a handler installed for these signals while the loop ran, and a
        // signal arriving after the cancel and before the restore is dropped.
        for (unsigned i = 0; i < 2; i++) {
            sigaction(signal_numbers[i], &run.previous_signals[i], NULL);
            run.signal_sources[i] = nil;
        }
    }
    pthread_mutex_lock(&lock);
    if (run.watch_unconfirmed != 0) rc = -1;  // a stuck watch: the library must not unload
    pthread_mutex_unlock(&lock);
    return rc;
}

// Accessory until a window is shown (zw_show) or a menu bar is installed (services): a tray-only app has no Dock icon. A shown window or a
// menu makes the app regular (matching standard AppKit desktop behavior); an accessory app's windows are not managed as windows. Only the first call of the
// process sets it (the first loop run, or the prewarm before it): a later run (a `zrowui dev` reload generation) keeps the policy the previous
// one left, so the Dock icon and the menu bar do not go away and come back on every save (H2).
void zl_register_launch_defaults(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSMutableDictionary<NSString *, id> *defs = [NSMutableDictionary dictionary];
        if (!getenv("ZROWUI_APPKIT_RESTORES")) {
            defs[@"ApplePersistenceIgnoreState"] = @YES;
        }
        defs[@"NSApplicationUpdateCycleEnabled"] = @NO;
        // The words of a command line are the app's own; AppKit would take them for files to open.
        defs[@"NSTreatUnknownArgumentsAsOpen"] = @"NO";
        [[NSUserDefaults standardUserDefaults] registerDefaults:defs];
    });
}

void zl_app_init(void) {
    zl_register_launch_defaults();
    [NSApplication sharedApplication];
    static bool policy_set = false;
    if (!policy_set) {
        policy_set = true;
        if (NSApp.activationPolicy == NSApplicationActivationPolicyProhibited) {
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        }
    }
}

static void loop_setup_sources(const zl_host *h) {
    run.host = *h;
    run.pending_mask = 0;
    run.leaving = false;
    run.pump_woke = false;
    atomic_store(&run.pump_wake_posted, false);
    atomic_store(&run.wake_pending, false);
    atomic_store(&run.c_wake_signals, 0);
    atomic_store(&run.c_wake_runs, 0);
    atomic_store(&run.c_off_main, 0);
    trace_begin();

    zl_app_init();

    CFRunLoopSourceContext wctx;
    memset(&wctx, 0, sizeof wctx);
    wctx.perform = wake_perform;
    run.wake_source = CFRunLoopSourceCreate(NULL, 0, &wctx);
    CFRunLoopSourceContext tctx;
    memset(&tctx, 0, sizeof tctx);
    tctx.perform = trigger_perform;
    // Lifecycle triggers precede a ready drain source, including a continuously re-signalled flood.
    // This is ordering between callbacks, never preemption of an atomic transaction.
    run.trigger_source = CFRunLoopSourceCreate(NULL, -1, &tctx);
    CFRunLoopAddSource(CFRunLoopGetMain(), run.wake_source, kCFRunLoopCommonModes);
    CFRunLoopAddSource(CFRunLoopGetMain(), run.trigger_source, kCFRunLoopCommonModes);

    run.io_queue = dispatch_queue_create("zrowui.loop.io", DISPATCH_QUEUE_SERIAL);
    run.cancellations = dispatch_group_create();
    if (run.host.handle_signals) install_signals();
    if (run.host.deadline_ms) {
        run.deadline_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + run.host.deadline_ms / 1000.0, 0, 0, 0,
                                                  deadline_fired, NULL);
        CFRunLoopAddTimer(CFRunLoopGetMain(), run.deadline_timer, kCFRunLoopCommonModes);
    }

    pthread_mutex_lock(&lock);
    run.accepting = true;
    pthread_mutex_unlock(&lock);
}

static void loop_teardown_and_finish(bool ready_failed, zl_counters *out) {
    pthread_mutex_lock(&lock);
    run.accepting = false;  // nothing signals a source from here on
    pthread_mutex_unlock(&lock);
    const bool teardown_failed = teardown_sources() != 0;
    if (run.deadline_timer) {
        CFRunLoopTimerInvalidate(run.deadline_timer);
        CFRelease(run.deadline_timer);
        run.deadline_timer = NULL;
    }
    if (run.grace_timer) {
        CFRunLoopTimerInvalidate(run.grace_timer);
        CFRelease(run.grace_timer);
        run.grace_timer = NULL;
    }
    zl_after_cancel();
    CFRunLoopSourceInvalidate(run.wake_source);
    CFRelease(run.wake_source);
    run.wake_source = NULL;
    CFRunLoopSourceInvalidate(run.trigger_source);
    CFRelease(run.trigger_source);
    run.trigger_source = NULL;
    run.io_queue = nil;
    run.cancellations = nil;

    trace_end();
    if (out) {
        out->wake_signals = atomic_load(&run.c_wake_signals);
        out->wake_runs = atomic_load(&run.c_wake_runs);
        out->off_main_calls = atomic_load(&run.c_off_main);
        out->teardown_failed = teardown_failed;
    }
    pthread_mutex_lock(&lock);
    running = false;
    atomic_store_explicit(&pump_mode, false, memory_order_release);
    memset(&run.host, 0, sizeof run.host);
    pthread_mutex_unlock(&lock);
    (void)ready_failed;
}

// The thread that draws goes before work in the background. The Finder and the Dock start an application that way; one started from a terminal
// gets the priority of a tool, below the threads of a compiler, and then drops frames whenever something builds.
void zl_promote_foreground(void) {
    if (!pthread_main_np()) return;
    static _Atomic bool promoted = false;
    if (atomic_exchange_explicit(&promoted, true, memory_order_relaxed)) return;
    zl_register_launch_defaults();
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    task_category_policy_data_t policy = { .role = TASK_FOREGROUND_APPLICATION };
    (void)task_policy_set(mach_task_self(), TASK_CATEGORY_POLICY, (task_policy_t)&policy, TASK_CATEGORY_POLICY_COUNT);
}

static void raise_main_thread(void) {
    zl_promote_foreground();
}

int zl_run(const zl_host *h, zl_counters *out) {
    bool ready_failed = false;
    if (!pthread_main_np()) return ZL_NOT_MAIN;
    pthread_mutex_lock(&lock);
    if (running) {
        pthread_mutex_unlock(&lock);
        return ZL_RUNNING;
    }
    running = true;
    atomic_store_explicit(&pump_mode, false, memory_order_release);
    pthread_mutex_unlock(&lock);

    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session) {
        pthread_mutex_lock(&lock);
        running = false;
        pthread_mutex_unlock(&lock);
        return ZL_UNAVAILABLE;
    }
    CFRelease(session);
    raise_main_thread();

    @autoreleasepool {
        loop_setup_sources(h);
        ready_failed = run.host.on_ready && run.host.on_ready(run.host.user) != 0;
        if (!ready_failed) {
            app_launched = true;
            zl_wake();  // whatever was queued before the loop existed
            [NSApp run];
            if (run.host.on_stopped) run.host.on_stopped(run.host.user);  // the window goes before the sources it may still reference
        }
        loop_teardown_and_finish(ready_failed, out);
    }
    return ready_failed ? ZL_FAILED : ZL_OK;
}

int zl_is_launched(void) {
    return app_launched ? 1 : 0;
}

bool zl_is_pump_mode(void) {
    return atomic_load_explicit(&pump_mode, memory_order_acquire);
}

void zl_defer_activate(void) {
    deferred_activate = true;
}

void zl_ensure_launched(void) {
    if (!pthread_main_np() || app_launched) return;
    app_launched = true;
    [NSApp finishLaunching];
    if (deferred_activate) {
        deferred_activate = false;
        [NSApp activateIgnoringOtherApps:YES];
    }
}

static int pump_begin_impl(const zl_host *h, bool launch_now) {
    if (!h) return ZL_FAILED;
    if (!pthread_main_np()) return ZL_NOT_MAIN;
    pthread_mutex_lock(&lock);
    if (running) {
        pthread_mutex_unlock(&lock);
        return ZL_RUNNING;
    }
    running = true;
    atomic_store_explicit(&pump_mode, true, memory_order_release);
    pthread_mutex_unlock(&lock);

    if (launch_now) {
        CFDictionaryRef session = CGSessionCopyCurrentDictionary();
        if (!session) {
            pthread_mutex_lock(&lock);
            running = false;
            atomic_store_explicit(&pump_mode, false, memory_order_release);
            pthread_mutex_unlock(&lock);
            return ZL_UNAVAILABLE;
        }
        CFRelease(session);
    }
    raise_main_thread();

    bool ready_failed = false;
    @autoreleasepool {
        loop_setup_sources(h);
        ready_failed = run.host.on_ready && run.host.on_ready(run.host.user) != 0;
        if (ready_failed) {
            loop_teardown_and_finish(true, NULL);
            return ZL_FAILED;
        }
        if (launch_now) {
            zl_ensure_launched();
        }
        zl_wake();
    }
    return ZL_OK;
}

int zl_pump_begin(const zl_host *h) {
    return pump_begin_impl(h, true);
}

int zl_pump_begin_deferred_launch(const zl_host *h) {
    return pump_begin_impl(h, false);
}

int zl_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke) {
    if (out_events) *out_events = 0;
    if (out_woke) *out_woke = 0;
    if (!pthread_main_np()) return ZL_NOT_MAIN;
    pthread_mutex_lock(&lock);
    const bool ok = running && atomic_load_explicit(&pump_mode, memory_order_acquire);
    pthread_mutex_unlock(&lock);
    if (!ok) return ZL_FAILED;

    @autoreleasepool {
        zl_ensure_launched();
        static NSDate *distant_past = nil;
        if (!distant_past) distant_past = [NSDate distantPast];
        run.pump_woke = false;
        atomic_store(&run.pump_wake_posted, false);
        NSDate *limit = timeout_ms == 0
            ? distant_past
            : [NSDate dateWithTimeIntervalSinceNow:(double)timeout_ms / 1000.0];
        uint32_t count = 0;
        NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                         untilDate:limit
                                            inMode:NSDefaultRunLoopMode
                                           dequeue:YES];
        while (ev != nil) {
            if (ev.type == NSEventTypeApplicationDefined && ev.subtype == (short)ZL_WAKE_SUBTYPE && ev.data1 == zl_wake_magic) {
                atomic_store(&run.pump_wake_posted, false);
                run.pump_woke = true;
                break;
            } else {
                [NSApp sendEvent:ev];
                count++;
                if (count >= 128) break;
            }
            if (run.leaving) break;
            ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                    untilDate:distant_past
                                       inMode:NSDefaultRunLoopMode
                                      dequeue:YES];
        }
        if (count > 0) [NSApp updateWindows];
        if (out_events) *out_events = count;
        if (out_woke) *out_woke = run.pump_woke ? 1u : 0u;
    }
    return ZL_OK;
}

int zl_pump_end(zl_counters *out) {
    if (!pthread_main_np()) return ZL_NOT_MAIN;
    pthread_mutex_lock(&lock);
    const bool ok = running && atomic_load_explicit(&pump_mode, memory_order_acquire);
    pthread_mutex_unlock(&lock);
    if (!ok) return ZL_FAILED;

    @autoreleasepool {
        run.leaving = true;
        zs_services_stop();
        if (run.host.on_stopped) run.host.on_stopped(run.host.user);
        loop_teardown_and_finish(false, out);
    }
    return ZL_OK;
}
