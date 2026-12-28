// Main-thread prewarm shim (prewarm.m): internal to the library, not the C ABI (zrowui_app_prewarm in root.zig is).
#pragma once
#include <stdint.h>

// Main thread: runs the next step (at most one) and writes how many are left (0: all done; later calls do nothing). -1 off the main thread
// (nothing done, `remaining` untouched).
__attribute__((visibility("hidden"))) int zp_prewarm_step(uint32_t *remaining);

// Main thread (loop.m): the process's NSApplication and, once per process, its first activation policy. zl_run and the prewarm both call it.
__attribute__((visibility("hidden"))) void zl_app_init(void);
