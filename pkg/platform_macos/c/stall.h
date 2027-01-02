// macOS main-loop stall watchdog shim. Mechanism only: two CFRunLoopObservers on the main run loop (the first sees after-waiting and before-timers, the latter fires on
// every iteration even when no wait happened; the second sees before-waiting; one iteration is the busy stretch) and one timer thread that calls `on_tick` every `period_ms`. What a stall is, and what is
// said about it, lives in core/stall.zig (platform-free); the Zig side (platform/macos/stall.zig) binds the two. No JS runs here.
#ifndef ZROWUI_STALL_H
#define ZROWUI_STALL_H
#include <stdint.h>

typedef struct zs_hooks {
    void *user;
    void (*on_busy)(void *user);  // main thread: a loop iteration begins (the loop left its wait, or BeforeTimers fired)
    void (*on_idle)(void *user);  // main thread: the loop is about to wait
    void (*on_tick)(void *user);  // the timer thread (NOT main)
    void (*on_stale)(void *user); // main thread, optional: a run-loop source signalled by zs_signal_stale (stale windows to report)
    uint32_t period_ms;
    uint32_t rest_after;           // 0, or: after this many ticks without work the thread sleeps until the main thread is busy again
} zs_hooks;

enum { ZSTALL_OK = 0, ZSTALL_NOT_MAIN = -1, ZSTALL_RUNNING = -2, ZSTALL_FAILED = -3 };

// Main thread. Returns 1 while a watchdog or MainGuard is active in this process, 0 otherwise.
__attribute__((visibility("hidden"))) int zs_is_running(void);
// Main thread. Installs the observers and starts the thread. One watchdog per process at a time (ZSTALL_RUNNING).
// The hooks (and `user`) must stay valid until zs_stop returns.
__attribute__((visibility("hidden"))) int zs_start(const zs_hooks *hooks);
// Main thread. Removes the observers, stops the thread and JOINS it; no hook runs afterwards. Idempotent; returns ZSTALL_OK when nothing runs.
__attribute__((visibility("hidden"))) int zs_stop(void);
// Any thread while the watchdog runs (the timer thread calls it from on_tick): signals the run-loop source that makes the main thread call on_stale,
// and wakes the main run loop. A no-op without on_stale or after zs_stop began. Never blocks.
__attribute__((visibility("hidden"))) void zs_signal_stale(void);
// Main thread while the watchdog runs: wakes the resting timer thread so `on_tick` runs once even when `busy` is false.
__attribute__((visibility("hidden"))) void zs_wake(void);

#endif
