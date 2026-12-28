// Says when and where the main thread was held up. The clock is the run loop's (`stall.m`): busy from the moment it wakes until it waits again,
// so work an app does between two `zl_pump_step` calls counts. While it is stuck the timer thread stops it for a moment and walks its frames.
#include "stall.h"
#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum { FRAMES = 48, SHOWN = 14, TEXT = 4096 };

static _Atomic uint64_t busy_since;  // 0 while it waits
static _Atomic uint32_t stalls;
static _Atomic uint32_t longest_ms;
static _Atomic uint32_t last_ms;       // how long the last one was in the end, 0 while it lasts
static _Atomic uint64_t told_for;      // the stretch that was told of
static uint32_t limit_ms;
static bool to_stderr;
static thread_t main_thread;
static uintptr_t stack_top, stack_low;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char last[TEXT];

static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

static void ended(uint64_t was, uint64_t now) {
    if (!was) return;
    uint32_t ms = (uint32_t)((now - was) / 1000000u);
    if (ms > atomic_load(&longest_ms)) atomic_store(&longest_ms, ms);
    if (atomic_load(&told_for) == was) atomic_store(&last_ms, ms);
}

static void on_busy(void *u) {
    (void)u;
    // The loop goes round again without having waited: the stretch before ends here.
    uint64_t now = now_ns();
    ended(atomic_exchange(&busy_since, now), now);
}

static void on_idle(void *u) {
    (void)u;
    ended(atomic_exchange(&busy_since, 0), now_ns());
}

// Nothing between suspend and resume may take a lock: the main thread may hold it.
static int walk(uintptr_t *out) {
    int n = 0;
#if defined(__arm64__)
    if (thread_suspend(main_thread) != KERN_SUCCESS) return 0;
    arm_thread_state64_t s;
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    if (thread_get_state(main_thread, ARM_THREAD_STATE64, (thread_state_t)&s, &count) == KERN_SUCCESS) {
        out[n++] = arm_thread_state64_get_pc(s);
        uintptr_t fp = arm_thread_state64_get_fp(s);
        while (n < FRAMES && fp >= stack_low && fp + 16 <= stack_top && (fp & 7) == 0) {
            uintptr_t next = ((uintptr_t *)fp)[0], ret = ((uintptr_t *)fp)[1];
            if (!ret) break;
            out[n++] = ret & 0x00007fffffffffffull;  // without the pointer signature
            if (next <= fp) break;
            fp = next;
        }
    }
    thread_resume(main_thread);
#else
    (void)out;
#endif
    return n;
}

static void on_tick(void *u) {
    (void)u;
    uint64_t since = atomic_load(&busy_since);
    if (!since || since == atomic_load(&told_for)) return;
    uint64_t ms = (now_ns() - since) / 1000000u;
    if (ms < limit_ms) return;
    uintptr_t at[FRAMES];
    int n = walk(at);
    // It went on while we looked: the frames are of something else.
    if (atomic_load(&busy_since) != since) return;
    char text[TEXT];
    size_t len = (size_t)snprintf(text, sizeof text, "zrowui: the main thread is held for %llu ms at\n", (unsigned long long)ms);
    for (int i = 0; i < n && i < SHOWN && len < sizeof text; i++) {
        Dl_info d;
        uintptr_t pc = at[i] - (i ? 1 : 0);
        int w;
        if (!dladdr((void *)pc, &d)) w = snprintf(text + len, sizeof text - len, "  ?\n");
        else if (d.dli_sname) w = snprintf(text + len, sizeof text - len, "  %s\n", d.dli_sname);
        else {
            // A stripped build has no names: `atos -o <file> -l <base> ` finds them from the offset.
            const char *file = strrchr(d.dli_fname, '/');
            w = snprintf(text + len, sizeof text - len, "  %s+0x%llx\n", file ? file + 1 : d.dli_fname, (unsigned long long)(pc - (uintptr_t)d.dli_fbase));
        }
        if (w < 0) break;
        len += (size_t)w;
    }
    if (len >= sizeof text) len = sizeof text - 1;
    text[len] = 0;
    pthread_mutex_lock(&mu);
    memcpy(last, text, len + 1);
    pthread_mutex_unlock(&mu);
    atomic_store(&last_ms, 0);
    atomic_store(&told_for, since);
    atomic_fetch_add(&stalls, 1);
    // It ended before `told_for` was set, so `ended` did not know of it.
    if (atomic_load(&busy_since) != since) atomic_store(&last_ms, (uint32_t)((now_ns() - since) / 1000000u));
    if (to_stderr) fputs(text, stderr);
}

int32_t zmb_guard_start(uint32_t threshold_ms, uint32_t say) {
    if (!pthread_main_np()) return ZSTALL_NOT_MAIN;
    if (zs_is_running()) return ZSTALL_RUNNING;
    if (threshold_ms < 8) threshold_ms = 8;
    pthread_t me = pthread_self();
    main_thread = pthread_mach_thread_np(me);
    stack_top = (uintptr_t)pthread_get_stackaddr_np(me);
    stack_low = stack_top - pthread_get_stacksize_np(me);
    limit_ms = threshold_ms;
    to_stderr = say != 0;
    atomic_store(&told_for, 0);
    atomic_store(&last_ms, 0);
    atomic_store(&busy_since, 0);
    atomic_store(&stalls, 0);
    atomic_store(&longest_ms, 0);
    pthread_mutex_lock(&mu);
    last[0] = 0;
    pthread_mutex_unlock(&mu);
    uint32_t period = threshold_ms / 4;
    zs_hooks h = { .on_busy = on_busy, .on_idle = on_idle, .on_tick = on_tick, .period_ms = period < 2 ? 2 : period > 250 ? 250 : period, .rest_after = 1 };
    return zs_start(&h);
}

int32_t zmb_guard_stop(void) { return zs_stop(); }

// How long the last one was, 0 while it lasts.
uint32_t zmb_guard_last_ms(void) { return atomic_load(&last_ms); }

void zmb_guard_seen(uint32_t *out_stalls, uint32_t *out_longest_ms) {
    if (out_stalls) *out_stalls = atomic_load(&stalls);
    if (out_longest_ms) *out_longest_ms = atomic_load(&longest_ms);
}

size_t zmb_guard_last(uint8_t *out, size_t len) {
    pthread_mutex_lock(&mu);
    size_t n = strlen(last);
    if (n > len) n = len;
    if (n) memcpy(out, last, n);
    pthread_mutex_unlock(&mu);
    return n;
}
