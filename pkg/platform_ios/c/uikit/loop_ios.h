#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*zr_ios_work_fn)(void *ctx);

// Installs the main CFRunLoopSource and records the calling UI thread.
void zr_ios_loop_register_main(zr_ios_work_fn wake_cb);
// Signals the main CFRunLoopSource from any thread. Returns 1 if signaled, 0 if unregistered.
int zr_ios_loop_wake(void);
// Dispatches work asynchronously on the main dispatch queue (any thread).
void zr_ios_main_async(void *ctx, zr_ios_work_fn work);
// Dispatches work on the main dispatch queue after delay_ns nanoseconds (any thread).
void zr_ios_main_after(uint64_t delay_ns, void *ctx, zr_ios_work_fn work);
// Arms or cancels a one-shot timer on the main CFRunLoop firing wake_cb after ms milliseconds.
int zr_ios_loop_after(uint32_t ms, zr_ios_work_fn cb);
void zr_ios_loop_after_cancel(void);
// Arms or cancels a one-shot deadline timer on the main CFRunLoop.
void zr_ios_loop_deadline_arm(uint32_t ms, zr_ios_work_fn cb);
void zr_ios_loop_deadline_cancel(void);
// Pumps the current CFRunLoop briefly (used only when run() executes on the main thread directly).
void zr_ios_loop_pump_once(double seconds);

#ifdef __cplusplus
}
#endif
