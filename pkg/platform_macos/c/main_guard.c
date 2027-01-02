// Says when and where the main thread was held up. The clock is the run loop's (`stall.m`): busy from the moment it wakes until it waits again,
// so work an app does between two `zl_pump_step` calls counts.
//
// Single owner per fact:
// - The main thread alone counts finished stalls and writes `stalls`, `longest_ms`, `last_ms`, `last_seq`, and `last` when a turn ends (or at stop).
// - The watcher thread alone walks the live stack of the current turn (into `pending_*`) and writes to stderr. Nothing that can block runs on main.
// - If a hang finishes before the watcher commits a stack for that `since`, main records "(no stack captured)" and wakes the watcher to print it once.
#include "stall.h"
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <mach/mach.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { FRAMES = 48, SHOWN = 14, TEXT = 4096, MISSED_TEXT = 128 };

static _Atomic uint64_t busy_since;    // 0 while it waits
static _Atomic uint32_t stalls;        // finished stalls counted by main (matches last_seq under mu)
static _Atomic uint32_t longest_ms;    // longest finished turn seen by main
static _Atomic uint32_t last_ms;       // duration of the last finished stall (0 before any stall finished)
static _Atomic bool has_unprinted;     // true while `missed_count` > 0 has not yet been flushed to stderr
static uint32_t limit_ms;
static bool to_stderr;
static thread_t main_thread;
static uintptr_t stack_top, stack_low;
static uint64_t walked_for;            // watcher-only: stretch already captured into pending_*

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t pending_since;         // guarded by mu: stretch `pending_text` describes, or 0
static size_t pending_len;             // guarded by mu
static char pending_text[TEXT];        // guarded by mu
static uint32_t last_seq;              // guarded by mu: sequence number (= stalls) of `last`
static uint32_t last_ms_val;           // guarded by mu: exact duration of `last`
static size_t last_len;                // guarded by mu
static char last[TEXT];                // guarded by mu: last finished stall record
static uint32_t missed_ms;             // guarded by mu: exact duration of latest unprinted missed stall
static uint32_t missed_count;          // guarded by mu: number of missed stalls waiting for stderr flush

#ifdef ZR_TEST_HOOKS
static pthread_mutex_t test_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t test_cv = PTHREAD_COND_INITIALIZER;
static _Atomic uint64_t test_clock_ns;    // 0 = real clock
static _Atomic uint32_t test_pause_stage; // 0 = off, 1..3 = on_tick, 4 = on_busy after retiring A before clock, 5 = on_busy after publishing B before ended(A)
static uint32_t test_paused_stage;
static uint32_t test_release_seq;
static uint32_t test_done_seq;

static uint64_t now_ns(void) {
    uint64_t fake = atomic_load_explicit(&test_clock_ns, memory_order_acquire);
    return fake ? fake : clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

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

static void guard_test_reset(void) {
    pthread_mutex_lock(&test_mu);
    atomic_store_explicit(&test_pause_stage, 0u, memory_order_relaxed);
    atomic_store_explicit(&test_clock_ns, 0u, memory_order_release);
    test_paused_stage = 0;
    test_release_seq += 1;
    pthread_cond_broadcast(&test_cv);
    pthread_mutex_unlock(&test_mu);
}
#else
static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
#endif

static void record_ended(uint64_t was, uint32_t ms, bool can_wake) {
    bool wake = false;
    pthread_mutex_lock(&mu);
    if (pending_since == was) {
        memcpy(last, pending_text, pending_len + 1);
        last_len = pending_len;
        pending_since = 0;
        pending_len = 0;
    } else {
        int n = snprintf(last, sizeof last, "zrowui: the main thread was held for %u ms (no stack captured)\n", ms);
        if (n < 0) n = 0;
        if ((size_t)n >= sizeof last) n = (int)(sizeof last - 1);
        last[n] = 0;
        last_len = (size_t)n;
        if (to_stderr && can_wake) {
            // Keep missed count separate from `last` so a later caught stall neither drops misses nor prints twice.
            missed_ms = ms;
            if (missed_count < UINT32_MAX) missed_count += 1u;
            atomic_store_explicit(&has_unprinted, true, memory_order_release);
            wake = true;
        }
    }
    uint32_t seq = atomic_load_explicit(&stalls, memory_order_relaxed) + 1u;
    last_seq = seq;
    last_ms_val = ms;
    atomic_store_explicit(&last_ms, ms, memory_order_release);
    atomic_store_explicit(&stalls, seq, memory_order_release);
    pthread_mutex_unlock(&mu);
    if (wake) zs_wake();
}

static void ended(uint64_t was, uint64_t now, bool can_wake) {
    if (!was) return;
    uint32_t ms = (uint32_t)((now - was) / 1000000u);
    if (ms > atomic_load_explicit(&longest_ms, memory_order_relaxed)) {
        atomic_store_explicit(&longest_ms, ms, memory_order_relaxed);
    }
    if (ms >= limit_ms) record_ended(was, ms, can_wake);
}

static void on_busy(void *u) {
    (void)u;
    // Retire the previous stretch before reading the clock so a preemption cannot let the watcher report
    // a turn that main later records as short, nor count the same pause again inside the next turn.
    uint64_t was = atomic_exchange(&busy_since, 0);
#ifdef ZR_TEST_HOOKS
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 4u) test_pause_here(4u);
#endif
    uint64_t now = now_ns();
    atomic_store(&busy_since, now);
#ifdef ZR_TEST_HOOKS
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 5u) test_pause_here(5u);
#endif
    ended(was, now, true);
}

static void on_idle(void *u) {
    (void)u;
    uint64_t was = atomic_exchange(&busy_since, 0);
    if (was) ended(was, now_ns(), true);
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

// Writes directly to STDERR_FILENO in pieces no larger than PIPE_BUF without blocking or mutating O_NONBLOCK.
// Drops the rest if the descriptor is not writable, errored, or closed. Watcher thread only.
// Between poll and write another writer can fill the pipe or the reader can close it, so the watcher may block once like any other stderr write in the process.
static bool write_stderr_nonblock(const char *buf, size_t len) {
    size_t chunk_cap = PIPE_BUF > 0 ? (size_t)PIPE_BUF : 512u;
    size_t off = 0;
    while (off < len) {
        struct pollfd pfd = { .fd = STDERR_FILENO, .events = POLLOUT, .revents = 0 };
        int pr = poll(&pfd, 1, 0);
        if (pr <= 0) return false;
        if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) || !(pfd.revents & POLLOUT)) return false;
        size_t chunk = len - off;
        if (chunk > chunk_cap) chunk = chunk_cap;
        ssize_t w = write(STDERR_FILENO, buf + off, chunk);
        if (w <= 0) return false;
        off += (size_t)w;
    }
    return true;
}

static size_t format_missed(char *buf, size_t cap, uint32_t ms, uint32_t count) {
    int n;
    if (count > 1u) {
        n = snprintf(buf, cap, "zrowui: the main thread was held for %u ms (no stack captured), and %u more before it\n",
                     ms, count - 1u);
    } else {
        n = snprintf(buf, cap, "zrowui: the main thread was held for %u ms (no stack captured)\n", ms);
    }
    if (n < 0) return 0;
    if ((size_t)n >= cap) n = (int)(cap - 1);
    return (size_t)n;
}

static bool take_missed_locked(uint32_t *out_ms, uint32_t *out_count) {
    if (!missed_count) return false;
    *out_ms = missed_ms;
    *out_count = missed_count;
    missed_ms = 0;
    missed_count = 0;
    atomic_store_explicit(&has_unprinted, false, memory_order_release);
    return true;
}

static void flush_missed_stderr(void) {
    if (!atomic_load_explicit(&has_unprinted, memory_order_acquire)) return;
    uint32_t m_ms = 0, m_count = 0;
    pthread_mutex_lock(&mu);
    bool got = take_missed_locked(&m_ms, &m_count);
    pthread_mutex_unlock(&mu);
    if (got && to_stderr) {
        char buf[MISSED_TEXT];
        size_t n = format_missed(buf, sizeof buf, m_ms, m_count);
        if (n) (void)write_stderr_nonblock(buf, n);
    }
}

static void on_tick(void *u) {
    (void)u;
    flush_missed_stderr();
#ifdef ZR_TEST_HOOKS
    bool did_pause = false;
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 1u) {
        did_pause = test_pause_here(1u);
    }
#endif
    uint64_t since = atomic_load(&busy_since);
    if (!since || since == walked_for) goto flush_and_out;
    uint64_t ms = (now_ns() - since) / 1000000u;
    if (ms < limit_ms) goto flush_and_out;
    uintptr_t at[FRAMES];
    int n = walk(at);
#ifdef ZR_TEST_HOOKS
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 2u) {
        did_pause = test_pause_here(2u) || did_pause;
    }
#endif
    // The turn ended while we looked: its frames may belong to another turn; main counts it in `ended`.
    if (atomic_load(&busy_since) != since) goto flush_and_out;
#ifdef ZR_TEST_HOOKS
    if (atomic_load_explicit(&test_pause_stage, memory_order_relaxed) == 3u) {
        did_pause = test_pause_here(3u) || did_pause;
    }
#endif
    char text[TEXT];
    size_t len = (size_t)snprintf(text, sizeof text, "zrowui: the main thread is held for %llu ms at\n", (unsigned long long)ms);
    if (len >= sizeof text) len = sizeof text - 1;
    for (int i = 0; i < n && i < SHOWN && len < sizeof text - 1; i++) {
        Dl_info d;
        uintptr_t pc = at[i] - (i ? 1 : 0);
        size_t avail = sizeof text - len;
        int w;
        if (!dladdr((void *)pc, &d)) w = snprintf(text + len, avail, "  ?\n");
        else if (d.dli_sname) w = snprintf(text + len, avail, "  %s\n", d.dli_sname);
        else {
            // A stripped build has no names: `atos -o <file> -l <base> ` finds them from the offset.
            const char *file = strrchr(d.dli_fname, '/');
            w = snprintf(text + len, avail, "  %s+0x%llx\n", file ? file + 1 : d.dli_fname, (unsigned long long)(pc - (uintptr_t)d.dli_fbase));
        }
        if (w < 0) break;
        if ((size_t)w >= avail) { len = sizeof text - 1; break; }
        len += (size_t)w;
    }
    text[len] = 0;
    uint32_t m_ms = 0, m_count = 0;
    bool got_missed = false;
    bool live_print = false;
    pthread_mutex_lock(&mu);
    got_missed = take_missed_locked(&m_ms, &m_count);
    if (atomic_load(&busy_since) == since && pending_since != since) {
        memcpy(pending_text, text, len + 1);
        pending_since = since;
        pending_len = len;
        walked_for = since;
        live_print = to_stderr;
    }
    pthread_mutex_unlock(&mu);
    if (got_missed && to_stderr) {
        char missed_buf[MISSED_TEXT];
        size_t missed_n = format_missed(missed_buf, sizeof missed_buf, m_ms, m_count);
        if (missed_n && !write_stderr_nonblock(missed_buf, missed_n)) live_print = false;
    }
    if (live_print) (void)write_stderr_nonblock(text, len);
#ifdef ZR_TEST_HOOKS
    if (did_pause) test_mark_done();
#endif
    return;
flush_and_out:
    flush_missed_stderr();
#ifdef ZR_TEST_HOOKS
    if (did_pause) test_mark_done();
#endif
}

static void guard_reset_state(uint32_t threshold_ms, uint32_t say) {
    if (threshold_ms < 8) threshold_ms = 8;
    pthread_t me = pthread_self();
    main_thread = pthread_mach_thread_np(me);
    stack_top = (uintptr_t)pthread_get_stackaddr_np(me);
    stack_low = stack_top - pthread_get_stacksize_np(me);
    limit_ms = threshold_ms;
    to_stderr = say != 0;
    walked_for = 0;
    atomic_store(&busy_since, 0);
    atomic_store(&stalls, 0);
    atomic_store(&longest_ms, 0);
    atomic_store(&last_ms, 0);
    atomic_store(&has_unprinted, false);
    pthread_mutex_lock(&mu);
    pending_since = 0;
    pending_len = 0;
    pending_text[0] = 0;
    last_seq = 0;
    last_ms_val = 0;
    last_len = 0;
    last[0] = 0;
    missed_ms = 0;
    missed_count = 0;
    pthread_mutex_unlock(&mu);
}

int32_t zmb_guard_start(uint32_t threshold_ms, uint32_t say) {
    if (!pthread_main_np()) return ZSTALL_NOT_MAIN;
    if (zs_is_running()) return ZSTALL_RUNNING;
    guard_reset_state(threshold_ms, say);
#ifdef ZR_TEST_HOOKS
    guard_test_reset();
#endif
    uint32_t period = limit_ms / 4;
    zs_hooks h = { .on_busy = on_busy, .on_idle = on_idle, .on_tick = on_tick, .period_ms = period < 2 ? 2 : period > 250 ? 250 : period, .rest_after = 1 };
    return zs_start(&h);
}

// Closes any running turn before joining the watcher so stopping wait time is never counted as a hang.
// Because the watcher does not wait for output, stopping returns even if nobody reads stderr.
// A stall first discovered at stop is not written to stderr on the main thread.
int32_t zmb_guard_stop(void) {
    if (!pthread_main_np()) return ZSTALL_NOT_MAIN;
    if (!zs_is_running()) return ZSTALL_OK;
    uint64_t was = atomic_exchange(&busy_since, 0);
    if (was) ended(was, now_ns(), false);
#ifdef ZR_TEST_HOOKS
    // Unblock a paused watcher before joining it.
    pthread_mutex_lock(&test_mu);
    atomic_store_explicit(&test_pause_stage, 0u, memory_order_relaxed);
    test_release_seq += 1;
    pthread_cond_broadcast(&test_cv);
    pthread_mutex_unlock(&test_mu);
#endif
    int32_t rc = zs_stop();
#ifdef ZR_TEST_HOOKS
    guard_test_reset();
#endif
    return rc;
}

// Duration of the last finished stall, or 0 before any stall has finished.
uint32_t zmb_guard_last_ms(void) { return atomic_load_explicit(&last_ms, memory_order_acquire); }

void zmb_guard_seen(uint32_t *out_stalls, uint32_t *out_longest_ms) {
    if (out_stalls) *out_stalls = atomic_load_explicit(&stalls, memory_order_acquire);
    if (out_longest_ms) *out_longest_ms = atomic_load_explicit(&longest_ms, memory_order_acquire);
}

size_t zmb_guard_last(uint8_t *out, size_t len) {
    pthread_mutex_lock(&mu);
    size_t n = last_len;
    if (n > len) n = len;
    if (out && n) memcpy(out, last, n);
    pthread_mutex_unlock(&mu);
    return n;
}

// Reads the latest finished stall (sequence number, duration, and text) in one locked step when stalls != after_seq.
int32_t zmb_guard_take_last(uint32_t after_seq, uint32_t *out_seq, uint32_t *out_ms, uint8_t *out, size_t cap, uint64_t *out_len) {
    if (atomic_load_explicit(&stalls, memory_order_acquire) == after_seq) return 0;
    pthread_mutex_lock(&mu);
    if (last_seq == after_seq) {
        pthread_mutex_unlock(&mu);
        return 0;
    }
    uint32_t seq = last_seq;
    uint32_t ms = last_ms_val;
    size_t n = last_len;
    if (n > cap) n = cap;
    if (out && n) memcpy(out, last, n);
    pthread_mutex_unlock(&mu);
    if (out_seq) *out_seq = seq;
    if (out_ms) *out_ms = ms;
    if (out_len) *out_len = (uint64_t)n;
    return 1;
}

#ifdef ZR_TEST_HOOKS
void zmb_guard_test_init(uint32_t threshold_ms, uint32_t say) {
    guard_reset_state(threshold_ms, say);
    guard_test_reset();
}
void zmb_guard_test_set_clock(uint64_t ns) { atomic_store_explicit(&test_clock_ns, ns, memory_order_release); }
void zmb_guard_test_on_busy(void) { on_busy(NULL); }
void zmb_guard_test_on_idle(void) { on_idle(NULL); }
void zmb_guard_test_run_tick(void) { on_tick(NULL); }
void zmb_guard_test_pause(uint32_t stage) {
    pthread_mutex_lock(&test_mu);
    atomic_store_explicit(&test_pause_stage, stage, memory_order_relaxed);
    if (stage == 0u) {
        test_release_seq += 1;
        pthread_cond_broadcast(&test_cv);
    }
    pthread_mutex_unlock(&test_mu);
}
int32_t zmb_guard_test_wait_paused(uint32_t stage, uint32_t timeout_ms) {
    uint64_t deadline = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + (uint64_t)timeout_ms * 1000000u;
    pthread_mutex_lock(&test_mu);
    while (test_paused_stage != stage) {
        uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (now >= deadline) break;
        uint64_t rem = deadline - now;
        struct timespec rel = { .tv_sec = (time_t)(rem / 1000000000u), .tv_nsec = (long)(rem % 1000000000u) };
        pthread_cond_timedwait_relative_np(&test_cv, &test_mu, &rel);
    }
    int32_t hit = test_paused_stage == stage ? 1 : 0;
    pthread_mutex_unlock(&test_mu);
    return hit;
}
void zmb_guard_test_release(void) {
    pthread_mutex_lock(&test_mu);
    atomic_store_explicit(&test_pause_stage, 0u, memory_order_relaxed);
    test_release_seq += 1;
    pthread_cond_broadcast(&test_cv);
    pthread_mutex_unlock(&test_mu);
}
int32_t zmb_guard_test_release_and_wait(uint32_t timeout_ms) {
    uint64_t deadline = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + (uint64_t)timeout_ms * 1000000u;
    pthread_mutex_lock(&test_mu);
    uint32_t before = test_done_seq;
    atomic_store_explicit(&test_pause_stage, 0u, memory_order_relaxed);
    test_release_seq += 1;
    pthread_cond_broadcast(&test_cv);
    while (test_done_seq == before) {
        uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (now >= deadline) break;
        uint64_t rem = deadline - now;
        struct timespec rel = { .tv_sec = (time_t)(rem / 1000000000u), .tv_nsec = (long)(rem % 1000000000u) };
        pthread_cond_timedwait_relative_np(&test_cv, &test_mu, &rel);
    }
    int32_t done = test_done_seq != before ? 1 : 0;
    pthread_mutex_unlock(&test_mu);
    return done;
}
#endif
