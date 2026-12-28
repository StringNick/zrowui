// macOS main-thread loop shim (H2 step 3a). Mechanism only: NSApplication run loop, a CFRunLoopSource
// wake, signal sources, timers (the event stream needs no write-ready source since events v16: its reader frees room itself). Policy (which trigger stops, whom to tell) lives in
// core/lifecycle.zig and platform/macos/loop.zig. No menus. The window (W1) is window.{h,m}, opened from on_ready.
#ifndef ZROWUI_LOOP_H
#define ZROWUI_LOOP_H
#include <stdbool.h>
#include <stdint.h>

// Trigger reasons are the numeric values of wire.LoopReason.
enum { ZL_STOP_REQUESTED = 1, ZL_SIGNAL = 2, ZL_DEADLINE = 5, ZL_GRACE_ELAPSED = 6, ZL_RELOAD = 7 };

typedef struct zl_host {
    void *user;
    // Main thread, after every source exists and requests are accepted, right before the loop runs. Nonzero = failed:
    // the loop does not run, on_stopped is not called, and zl_run tears the sources down and returns ZL_FAILED.
    int (*on_ready)(void *user);
    // Main thread, right after the loop stopped (before the sources are torn down): the window is closed here.
    void (*on_stopped)(void *user);
    // Main thread: the wake source fired.
    void (*on_wake)(void *user);
    // Main thread: a trigger fired. Return 1 to leave the loop.
    int (*on_trigger)(void *user, uint32_t reason, uint32_t arg);
    uint32_t handle_signals;  // nonzero: SIGINT and SIGTERM become ZL_SIGNAL triggers while running
    uint32_t deadline_ms;     // nonzero: ZL_DEADLINE trigger after this long
} zl_host;

typedef struct zl_counters {
    uint32_t wake_signals;    // zl_wake calls that actually signalled the source
    uint32_t wake_runs;       // on_wake invocations
    uint32_t off_main_calls;  // main-thread callbacks that ran elsewhere (a guard, not evidence of correctness)
    uint32_t teardown_failed; // a source cancel handler did not finish in time: do not unload the library
} zl_counters;

enum { ZL_OK = 0, ZL_NOT_MAIN = -1, ZL_RUNNING = -2, ZL_UNAVAILABLE = -3, ZL_FAILED = -4 };

// Safe before [NSApplication sharedApplication]. Registers default NSUserDefaults once per process so AppKit skips
// window restoration stalls and update-cycle deferral.
void zl_register_launch_defaults(void);

// Main thread only. Promotes the main thread to QOS_CLASS_USER_INTERACTIVE and sets TASK_FOREGROUND_APPLICATION (once per process).
void zl_promote_foreground(void);

// Main thread only. Blocks until a callback returned 1 from on_trigger. ZL_UNAVAILABLE: no window-server
// session (nothing was started). One loop per process at a time.
int zl_run(const zl_host *host, zl_counters *out);

// Persistent main-thread AppKit pump API (for interactive desktop apps).
// Unlike calling zl_run repeatedly with a short deadline_ms, zs_services_stop() is NOT called between
// steps, keeping NSOpenPanel sheets, NSMenu tracking, live resize, and signal sources intact.
int zl_pump_begin(const zl_host *host);
// Same as zl_pump_begin, but defers [NSApp finishLaunching] until zl_ensure_launched() or the first zl_pump_step().
int zl_pump_begin_deferred_launch(const zl_host *host);
void zl_ensure_launched(void);
int zl_is_launched(void);
void zl_defer_activate(void);
bool zl_is_pump_mode(void);
int zl_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke);
int zl_pump_end(zl_counters *out);

// Any thread; no-ops (return nonzero) while no loop for `user` is accepting requests.
int zl_wake(void);
int zl_trigger(void *user, uint32_t reason, uint32_t arg);
// Any thread: `reason` for whichever loop is accepting requests (the development reload, whose requester holds no context). Nonzero when none is.
int zl_trigger_any(uint32_t reason);

// Main thread, from on_trigger: arms the one-shot grace timer (ZL_GRACE_ELAPSED).
void zl_arm_grace(uint32_t ms);

// Main thread. Arms one one-shot wake after `ms` (replacing a pending one); the inspector's settle deadline and bounded recheck use it.
// Not a recurring timer. Returns 0 when armed, nonzero off the main thread.
int zl_after(uint32_t ms);
// Main thread. Cancels the one-shot zl_after timer, if any. Idempotent; after firing the timer is already gone.
void zl_after_cancel(void);

// Any thread: holds an App Nap suppression activity while the inspector bridge is active
// (NSActivityUserInitiatedAllowingIdleSystemSleep), refcounted so nested/consecutive sessions release cleanly.
void zl_inspect_activity(int active);
int zl_inspect_activity_active(void);

// Owner-loop readiness watches (ZT2; docs/decisions/native-extension-seam.md, "Owner-loop readiness"). The extension layer
// (src/ext/io.zig) owns the slots and their tokens; this is only the mechanism. Create, arm and cancel run on the main thread
// (the owner); create and arm need a loop that accepts requests. A watch is one-shot: it suspends itself when it fires and
// delivers nothing until zl_watch_arm. A cancel is two calls: zl_watch_cancel_begin starts it and returns at once, then
// zl_watch_cancel_wait waits, once for the whole set, for the cancels begun. A cancel is confirmed only after its handler ran, so
// no event can run afterwards; an unconfirmed slot stays busy and the loop reports LOOP_RESULT_TEARDOWN_FAILED.
enum { ZL_WATCH_SLOTS = 64 };
// Hidden: only the library's own Zig side calls these, so they stay out of the dylib's export table.
#define ZL_HIDDEN __attribute__((visibility("hidden")))
enum {
    ZL_WATCH_OK = 0,
    ZL_WATCH_NOT_MAIN = -1,
    ZL_WATCH_NO_LOOP = -2,       // no loop accepts requests (create, arm)
    ZL_WATCH_BUSY = -3,          // occupied, or being cancelled (create, arm)
    ZL_WATCH_BAD_TARGET = -4,    // slot out of range, descriptor not open, pid not positive
    ZL_WATCH_NOT_WATCHING = -6,  // arm of a free slot
};
ZL_HIDDEN int zl_watch_fd(uint32_t slot, int32_t fd, uint32_t want_write);  // readable, or writable when want_write != 0
ZL_HIDDEN int zl_watch_proc(uint32_t slot, int32_t pid);                    // exit of pid (NOTE_EXIT); an unknown pid fires at once
ZL_HIDDEN int zl_watch_arm(uint32_t slot);
// Starts the cancel of a live slot and returns at once: its handler delivers no event from now on. A free slot has nothing to cancel.
ZL_HIDDEN int zl_watch_cancel_begin(uint32_t slot);
// One wait, bounded for the whole call (not per slot), for the begun cancels of the slots in `slots` (a bit per slot). Returns the bits
// whose cancel is not confirmed: those slots stay busy until a later wait or teardown confirms them.
ZL_HIDDEN uint64_t zl_watch_cancel_wait(uint64_t slots);
ZL_HIDDEN uint64_t zl_watch_ready_mask(void);  // any thread: bit per slot whose event fired and was not taken yet
ZL_HIDDEN int zl_watch_take(uint32_t slot);    // owner: clears the slot's bit; 1 if it was set


// Owner wake trace (ZROWUI_WAKE_TRACE=<file>; loop.m): diagnostics of when a wake was requested, signalled and run, and when the main
// thread was inside a display link tick. Any thread; a no-op unless a running loop found the variable at its start. The kinds are the
// first column of the file the loop writes when it ends.
enum {
    ZL_TRACE_WAKE_LATCHED = 1,    // zl_wake found a signal already pending (its run, not yet started, drains this request too)
    ZL_TRACE_WAKE_SIGNALLED = 2,  // zl_wake signalled the drain source and woke the main run loop
    ZL_TRACE_WAKE_RUN = 3,        // the drain source's perform started (main thread), before it clears the pending flag
    ZL_TRACE_TICK_ENTER = 4,      // a window's frame callout began: its display link tick, or the keep-drawing timer's (main thread)
    ZL_TRACE_TICK_EXIT = 5,       // ... and returned
    ZL_TRACE_WAKE_DONE = 6,       // the perform's drain (on_wake) returned
};
ZL_HIDDEN void zl_trace(uint32_t kind);
#endif
