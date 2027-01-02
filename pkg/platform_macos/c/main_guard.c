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
static _Atomic uint64_t told_for;      // the stretch already counted (by on_tick or ended)
static uint32_t limit_ms;
static bool to_stderr;
static thread_t main_thread;
static uintptr_t stack_top, stack_low;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t last_for;              // guarded by mu: stretch `last` describes
static bool last_has_stack;            // guarded by mu: whether `last` holds a captured stack
static uint64_t ended_for;             // guarded by mu: last ended stretch >= limit_ms (or already told)
static uint32_t ended_ms;              // guarded by mu: exact duration of `ended_for`
static char last[TEXT];

// Deterministic test hooks (`zmb_guard_test_*`): off (0) unless a test enables them.
static pthread_mutex_t test_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t test_cv = PTHREAD_COND_INITIALIZER;
static _Atomic uint32_t test_pause_stage; // 0 = off, 1 = before busy_since load, 2 = before busy_since check after walk, 3 = before commit
static uint32_t test_paused_stage;
static uint32_t test_release_seq;
static uint32_t test_done_seq;

static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

static bool test_pause_here(uint32_t stage) {
    bool paused = false;
    pthread_mutex_lock(&test_mu);
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == stage) {
        paused = true;
        test_paused_stage = stage;
        uint32_t gen = test_release_seq;
        pthread_cond_broadcast(&test_cv);
        while (test_release_seq == gen && atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == stage) {
            pthread_cond_wait(&test_cv, &test_mu);
        }
        test_paused_stage = 0;
    }
    pthread_mutex_unlock(&test_mu);
    return paused;
}

static void test_mark_done(void) {
    pthread_mutex_lock(&test_mu);
    test_done_seq += 1;
    pthread_cond_broadcast(&test_cv);
    pthread_mutex_unlock(&test_mu);
}

static void record_ended(uint64_t was, uint32_t ms) {
    bool missed = false;
    char text[128];
    size_t len = 0;
    pthread_mutex_lock(&mu);
    ended_for = was;
    ended_ms = ms;
    if (atomic_load(&told_for) == was) {
        // `on_tick` already counted this stretch; store its exact final duration.
        atomic_store(&last_ms, ms);
    } else if (ms >= limit_ms) {
        // `on_tick` did not finish (or did not run) before the turn ended: count it on the main thread so it is never lost.
        len = (size_t)snprintf(text, sizeof text, "zrowui: the main thread was held for %u ms (no stack captured)\n", ms);
        if (len >= sizeof text) len = sizeof text - 1;
        text[len] = 0;
        memcpy(last, text, len + 1);
        last_for = was;
        last_has_stack = false;
        atomic_store(&last_ms, ms);
        atomic_store(&told_for, was);
        atomic_fetch_add(&stalls, 1);
        missed = true;
    }
    pthread_mutex_unlock(&mu);
    if (missed && to_stderr) fputs(text, stderr);
}

static void ended(uint64_t was, uint64_t now) {
    if (!was) return;
    uint32_t ms = (uint32_t)((now - was) / 1000000u);
    if (ms > atomic_load_explicit(&longest_ms, memory_order_relaxed)) {
        atomic_store_explicit(&longest_ms, ms, memory_order_relaxed);
    }
    if (ms >= limit_ms || atomic_load(&told_for) == was) record_ended(was, ms);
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
    bool did_pause = false;
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 1u) {
        did_pause = test_pause_here(1u);
    }
    uint64_t since = atomic_load(&busy_since);
    if (!since || since == atomic_load(&told_for)) goto out;
    uint64_t ms = (now_ns() - since) / 1000000u;
    if (ms < limit_ms) goto out;
    uintptr_t at[FRAMES];
    int n = walk(at);
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 2u) {
        did_pause = test_pause_here(2u) || did_pause;
    }
    // It went on while we looked: the frames may belong to another turn; `ended` still counts the stretch.
    if (atomic_load(&busy_since) != since) goto out;
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 3u) {
        did_pause = test_pause_here(3u) || did_pause;
    }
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
    bool emit = false;
    pthread_mutex_lock(&mu);
    if (atomic_load(&told_for) == since) {
        // `ended` already counted this stretch without a stack. Upgrade `last` only if it still describes `since`,
        // keeping `stalls` and the exact `last_ms` untouched.
        if (last_for == since && !last_has_stack) {
            memcpy(last, text, len + 1);
            last_has_stack = true;
            emit = true;
        }
    } else if (atomic_load(&busy_since) == since) {
        memcpy(last, text, len + 1);
        last_for = since;
        last_has_stack = true;
        atomic_store(&last_ms, 0);
        atomic_store(&told_for, since);
        // Handle the narrow `on_busy` preemption window where `ended` ran before `told_for` was stored.
        if (atomic_load(&busy_since) != since) {
            atomic_store(&last_ms, ended_for == since ? ended_ms : (uint32_t)ms);
        }
        atomic_fetch_add(&stalls, 1);
        emit = true;
    }
    pthread_mutex_unlock(&mu);
    if (emit && to_stderr) fputs(text, stderr);
out:
    if (did_pause) test_mark_done();
}

static void guard_test_reset(void) {
    pthread_mutex_lock(&test_mu);
    atomic_store_explicit(&test_pause_stage, 0u, memory_order_relaxed);
    test_release_seq += 1;
    pthread_cond_broadcast(&test_cv);
    pthread_mutex_unlock(&test_mu);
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
    last_for = 0;
    last_has_stack = false;
    ended_for = 0;
    ended_ms = 0;
    pthread_mutex_unlock(&mu);
    guard_test_reset();
    uint32_t period = threshold_ms / 4;
    zs_hooks h = { .on_busy = on_busy, .on_idle = on_idle, .on_tick = on_tick, .period_ms = period < 2 ? 2 : period > 250 ? 250 : period, .rest_after = 1 };
    return zs_start(&h);
}

int32_t zmb_guard_stop(void) {
    guard_test_reset();
    return zs_stop();
}

void zmb_guard_test_pause(uint32_t stage) {
    pthread_mutex_lock(&test_mu);
    atomic_store_explicit(&test_pause_stage, stage, memory_order_relaxed);
    if (stage == 0u) {
        test_release_seq += 1;
        pthread_cond_broadcast(&test_cv);
    }
    pthread_mutex_unlock(&test_mu);
}

int32_t zmb_guard_test_is_paused(uint32_t stage) {
    pthread_mutex_lock(&test_mu);
    int32_t hit = test_paused_stage == stage ? 1 : 0;
    pthread_mutex_unlock(&test_mu);
    return hit;
}

int32_t zmb_guard_test_release_and_wait(uint32_t timeout_ms) {
    uint64_t deadline = now_ns() + (uint64_t)timeout_ms * 1000000u;
    pthread_mutex_lock(&test_mu);
    uint32_t before = test_done_seq;
    atomic_store_explicit(&test_pause_stage, 0u, memory_order_relaxed);
    test_release_seq += 1;
    pthread_cond_broadcast(&test_cv);
    while (test_done_seq == before) {
        uint64_t now = now_ns();
        if (now >= deadline) break;
        uint64_t rem = deadline - now;
        struct timespec rel = { .tv_sec = (time_t)(rem / 1000000000u), .tv_nsec = (long)(rem % 1000000000u) };
        pthread_cond_timedwait_relative_np(&test_cv, &test_mu, &rel);
    }
    int32_t done = test_done_seq != before ? 1 : 0;
    pthread_mutex_unlock(&test_mu);
    return done;
}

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
