// Deterministic tests for pkg/platform_macos/c/main_guard.c + stall.m.
// Compiled with -DZR_TEST_HOOKS by tools/check_main_guard.sh so test hooks never ship.
#import <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern int32_t zmb_guard_start(uint32_t threshold_ms, uint32_t say);
extern int32_t zmb_guard_stop(void);
extern void zmb_guard_seen(uint32_t *out_stalls, uint32_t *out_longest_ms);
extern uint32_t zmb_guard_last_ms(void);
extern size_t zmb_guard_last(uint8_t *out, size_t len);
extern int32_t zmb_guard_take_last(uint32_t after_seq, uint32_t *out_seq, uint32_t *out_ms, uint8_t *out, size_t cap, uint64_t *out_len);

extern void zmb_guard_test_init(uint32_t threshold_ms, uint32_t say);
extern void zmb_guard_test_set_clock(uint64_t ns);
extern void zmb_guard_test_on_busy(void);
extern void zmb_guard_test_on_idle(void);
extern void zmb_guard_test_run_tick(void);
extern void zmb_guard_test_pause(uint32_t stage);
extern int32_t zmb_guard_test_wait_paused(uint32_t stage, uint32_t timeout_ms);
extern void zmb_guard_test_release(void);
extern int32_t zmb_guard_test_release_and_wait(uint32_t timeout_ms);

static const uint64_t MS = 1000000ULL;

static int fail_count = 0;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stdout, __VA_ARGS__); \
        fputc('\n', stdout); \
        fflush(stdout); \
        fail_count++; \
    } \
} while (0)

static uint64_t mono_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

static int saved_stderr_fd = -1;
static int cap_pipe[2] = { -1, -1 };

static void begin_stderr_capture(void) {
    fflush(stderr);
    saved_stderr_fd = dup(STDERR_FILENO);
    CHECK(saved_stderr_fd >= 0, "dup stderr failed");
    CHECK(pipe(cap_pipe) == 0, "pipe failed");
    int flags = fcntl(cap_pipe[0], F_GETFL, 0);
    fcntl(cap_pipe[0], F_SETFL, flags | O_NONBLOCK);
    CHECK(dup2(cap_pipe[1], STDERR_FILENO) >= 0, "dup2 stderr failed");
}

static size_t read_captured_stderr(char *buf, size_t cap) {
    fflush(stderr);
    size_t total = 0;
    while (total < cap - 1) {
        ssize_t n = read(cap_pipe[0], buf + total, cap - 1 - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    buf[total] = 0;
    return total;
}

static void end_stderr_capture(void) {
    fflush(stderr);
    if (saved_stderr_fd >= 0) {
        dup2(saved_stderr_fd, STDERR_FILENO);
        close(saved_stderr_fd);
        saved_stderr_fd = -1;
    }
    if (cap_pipe[0] >= 0) { close(cap_pipe[0]); cap_pipe[0] = -1; }
    if (cap_pipe[1] >= 0) { close(cap_pipe[1]); cap_pipe[1] = -1; }
}

static int count_substr(const char *hay, const char *needle) {
    int c = 0;
    size_t nl = strlen(needle);
    for (const char *p = hay; (p = strstr(p, needle)) != NULL; p += nl) c++;
    return c;
}

static bool wait_stderr_contains(char *buf, size_t cap, const char *needle, uint32_t timeout_ms) {
    size_t total = 0;
    buf[0] = 0;
    uint64_t end = mono_ns() + (uint64_t)timeout_ms * MS;
    while (mono_ns() < end) {
        fflush(stderr);
        if (total < cap - 1) {
            ssize_t n = read(cap_pipe[0], buf + total, cap - 1 - total);
            if (n > 0) {
                total += (size_t)n;
                buf[total] = 0;
            }
        }
        if (strstr(buf, needle)) {
            usleep(10000);
            while (total < cap - 1) {
                ssize_t n = read(cap_pipe[0], buf + total, cap - 1 - total);
                if (n <= 0) break;
                total += (size_t)n;
                buf[total] = 0;
            }
            return true;
        }
        usleep(2000);
    }
    return false;
}

static void fail_restore(void) {
    end_stderr_capture();
    exit(1);
}

static void test_normal_and_missed_tick(void) {
    begin_stderr_capture();
    zmb_guard_test_init(80, 1);
    zmb_guard_test_set_clock(100 * MS);
    zmb_guard_test_on_busy();
    zmb_guard_test_set_clock(110 * MS);
    zmb_guard_test_on_idle();
    uint32_t s = 0, l = 0, seq = 0, ms = 0;
    uint64_t n = 0;
    char buf[4096];
    zmb_guard_seen(&s, &l);
    CHECK(s == 0 && l == 10, "normal turn: s=%u l=%u", s, l);
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf, &n) == 0, "normal turn take should be 0");

    // Missed tick: watcher never runs during the 120ms turn.
    zmb_guard_test_set_clock(200 * MS);
    zmb_guard_test_on_busy();
    zmb_guard_test_set_clock(320 * MS);
    zmb_guard_test_on_idle();
    zmb_guard_seen(&s, &l);
    CHECK(s == 1 && l == 120, "missed turn: s=%u l=%u", s, l);
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "missed take should succeed");
    buf[n] = 0;
    CHECK(seq == 1 && ms == 120 && strstr(buf, "was held for 120 ms (no stack captured)"),
          "missed record mismatch: seq=%u ms=%u buf=[%s]", seq, ms, buf);
    CHECK(zmb_guard_take_last(1, &seq, &ms, (uint8_t *)buf, sizeof buf, &n) == 0, "second take should be 0");
    // Before watcher ticks, stderr is untouched (never printed on main).
    char err[4096];
    read_captured_stderr(err, sizeof err);
    CHECK(err[0] == 0, "main thread printed to stderr: [%s]", err);
    // Next watcher tick prints it exactly once.
    zmb_guard_test_run_tick();
    read_captured_stderr(err, sizeof err);
    CHECK(count_substr(err, "was held for 120 ms (no stack captured)") == 1, "expected 1 missed stderr line, got [%s]", err);
    zmb_guard_test_run_tick();
    read_captured_stderr(err, sizeof err);
    CHECK(err[0] == 0, "missed line printed twice: [%s]", err);
    end_stderr_capture();
}

static void *helper_tick_at_stage5(void *arg) {
    (void)arg;
    if (!zmb_guard_test_wait_paused(5, 2000)) return (void *)1;
    // B (220ms) is published while A (100..220ms) is not yet recorded. Advance clock so B is already 120ms old.
    zmb_guard_test_set_clock(340 * MS);
    zmb_guard_test_run_tick();
    zmb_guard_test_release();
    return NULL;
}

static void test_b_published_before_a_recorded(void) {
    begin_stderr_capture();
    zmb_guard_test_init(80, 1);
    zmb_guard_test_set_clock(100 * MS);
    zmb_guard_test_on_busy(); // starts A

    zmb_guard_test_pause(5);
    pthread_t th;
    CHECK(pthread_create(&th, NULL, helper_tick_at_stage5, NULL) == 0, "pthread_create failed");
    zmb_guard_test_set_clock(220 * MS);
    zmb_guard_test_on_busy(); // publishes B=220ms, pauses before ended(A=100, 220)
    void *ret = NULL;
    pthread_join(th, &ret);
    CHECK(ret == NULL, "stage 5 helper failed");

    uint32_t s = 0, l = 0, seq = 0, ms = 0;
    uint64_t n = 0;
    char buf[4096];
    zmb_guard_seen(&s, &l);
    CHECK(s == 1 && l == 120, "after A recorded while B pending: s=%u l=%u (want 1,120)", s, l);
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "take A failed");
    buf[n] = 0;
    CHECK(seq == 1 && ms == 120 && strstr(buf, "(no stack captured)"), "record A bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);

    // End B at 341ms (duration 121ms): must take B's pending stack, total stalls == 2 (not 4).
    zmb_guard_test_set_clock(341 * MS);
    zmb_guard_test_on_idle();
    zmb_guard_seen(&s, &l);
    CHECK(s == 2 && l == 121, "after B ended: s=%u l=%u (want 2,121)", s, l);
    CHECK(zmb_guard_take_last(1, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "take B failed");
    buf[n] = 0;
    CHECK(seq == 2 && ms == 121 && strstr(buf, "is held for 120 ms at"), "record B bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);

    // Watcher printed B once during the live tick; next tick flushes A's missed line once and does NOT reprint B.
    zmb_guard_test_run_tick();
    char err[8192];
    read_captured_stderr(err, sizeof err);
    CHECK(count_substr(err, "is held for 120 ms at") == 1, "B stderr count != 1: [%s]", err);
    CHECK(count_substr(err, "was held for 120 ms (no stack captured)") == 1, "A stderr count != 1: [%s]", err);
    zmb_guard_test_run_tick();
    read_captured_stderr(err, sizeof err);
    CHECK(err[0] == 0, "stderr reprinted: [%s]", err);
    end_stderr_capture();
}

static void *helper_tick_at_stage4(void *arg) {
    (void)arg;
    if (!zmb_guard_test_wait_paused(4, 2000)) return (void *)1;
    // Main read now=120ms (20ms into A=100ms), then lost CPU until 270ms before exchanging busy_since.
    zmb_guard_test_set_clock(270 * MS);
    zmb_guard_test_run_tick();
    zmb_guard_test_release();
    return NULL;
}

static void test_preempt_between_now_and_exchange(void) {
    begin_stderr_capture();
    zmb_guard_test_init(80, 1);
    zmb_guard_test_set_clock(100 * MS);
    zmb_guard_test_on_busy(); // starts A

    zmb_guard_test_pause(4);
    pthread_t th;
    CHECK(pthread_create(&th, NULL, helper_tick_at_stage4, NULL) == 0, "pthread_create failed");
    zmb_guard_test_set_clock(120 * MS);
    zmb_guard_test_on_busy(); // reads 120ms, pauses before exchange; after resume ended(100,120)=20ms < 80ms
    void *ret = NULL;
    pthread_join(th, &ret);
    CHECK(ret == NULL, "stage 4 helper failed");

    uint32_t s = 0, l = 0, seq = 0, ms = 0;
    uint64_t n = 0;
    char buf[4096];
    zmb_guard_seen(&s, &l);
    CHECK(s == 0 && l == 20 && zmb_guard_last_ms() == 0, "short A must not count: s=%u l=%u last_ms=%u", s, l, zmb_guard_last_ms());
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf, &n) == 0, "take after short A must be 0");

    // B spans 120..271ms (151ms including the preemption): counted once with exact duration 151ms.
    zmb_guard_test_set_clock(271 * MS);
    zmb_guard_test_on_idle();
    zmb_guard_seen(&s, &l);
    CHECK(s == 1 && l == 151 && zmb_guard_last_ms() == 151, "B bad: s=%u l=%u last_ms=%u", s, l, zmb_guard_last_ms());
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "take B failed");
    buf[n] = 0;
    CHECK(seq == 1 && ms == 151 && strstr(buf, "was held for 151 ms (no stack captured)"),
          "B record bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);
    end_stderr_capture();
}

static void *run_tick_thread(void *arg) {
    (void)arg;
    zmb_guard_test_run_tick();
    return NULL;
}

static void run_tick_from_watcher(void) {
    pthread_t th;
    CHECK(pthread_create(&th, NULL, run_tick_thread, NULL) == 0, "pthread_create tick failed");
    pthread_join(th, NULL);
}

static void test_caught_hang_single_owner_and_multiple_between_polls(void) {
    begin_stderr_capture();
    zmb_guard_test_init(80, 1);
    zmb_guard_test_set_clock(100 * MS);
    zmb_guard_test_on_busy();
    zmb_guard_test_set_clock(195 * MS);
    run_tick_from_watcher();

    // While the turn still lasts, main has not counted it yet.
    uint32_t s = 0, l = 0, seq = 0, ms = 0;
    uint64_t n = 0;
    char buf[4096];
    zmb_guard_seen(&s, &l);
    CHECK(s == 0 && zmb_guard_last_ms() == 0, "in-flight hang counted early: s=%u last_ms=%u", s, zmb_guard_last_ms());
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf, &n) == 0, "take during hang should be 0");

    // Watcher tick again during same hang must not print twice.
    zmb_guard_test_set_clock(235 * MS);
    run_tick_from_watcher();
    zmb_guard_test_on_idle();
    zmb_guard_seen(&s, &l);
    CHECK(s == 1 && l == 135 && zmb_guard_last_ms() == 135, "caught hang end bad: s=%u l=%u last_ms=%u", s, l, zmb_guard_last_ms());
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "take caught failed");
    buf[n] = 0;
    CHECK(seq == 1 && ms == 135 && strstr(buf, "is held for 95 ms at"), "caught record bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);

    char err[4096];
    read_captured_stderr(err, sizeof err);
    CHECK(count_substr(err, "is held for") == 1, "caught hang printed != 1 time: [%s]", err);

    // Three more hangs before a single take_last: count advances by 3, only the last is returned.
    uint64_t t = 500 * MS;
    uint32_t durs[3] = { 90, 140, 210 };
    for (int i = 0; i < 3; i++) {
        zmb_guard_test_set_clock(t);
        zmb_guard_test_on_busy();
        t += (uint64_t)durs[i] * MS;
        zmb_guard_test_set_clock(t);
        zmb_guard_test_on_idle();
        t += 10 * MS;
    }
    zmb_guard_seen(&s, &l);
    CHECK(s == 4 && l == 210, "multi hang count bad: s=%u l=%u", s, l);
    CHECK(zmb_guard_take_last(1, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "multi take failed");
    buf[n] = 0;
    CHECK(seq == 4 && ms == 210 && strstr(buf, "was held for 210 ms (no stack captured)"),
          "multi record bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);
    end_stderr_capture();
}

static _Atomic bool reader_stop;
static _Atomic int reader_errors;

static void *concurrent_taker(void *arg) {
    (void)arg;
    uint32_t seen = 0;
    char buf[4096];
    while (!atomic_load(&reader_stop)) {
        uint32_t seq = 0, ms = 0;
        uint64_t n = 0;
        if (zmb_guard_take_last(seen, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n)) {
            buf[n] = 0;
            char expected[96];
            snprintf(expected, sizeof expected, "was held for %u ms (no stack captured)", ms);
            if (seq <= seen || ms < 80 || !strstr(buf, expected)) {
                fprintf(stderr, "TORN TAKE: seen=%u seq=%u ms=%u buf=[%s]\n", seen, seq, ms, buf);
                atomic_fetch_add(&reader_errors, 1);
                break;
            }
            seen = seq;
        }
    }
    return NULL;
}

static void test_take_during_publishing(void) {
    zmb_guard_test_init(80, 0);
    atomic_store(&reader_stop, false);
    atomic_store(&reader_errors, 0);
    pthread_t th;
    CHECK(pthread_create(&th, NULL, concurrent_taker, NULL) == 0, "pthread_create failed");
    uint64_t t = 100 * MS;
    for (uint32_t i = 0; i < 4000; i++) {
        uint32_t dur = 80 + (i % 500);
        zmb_guard_test_set_clock(t);
        zmb_guard_test_on_busy();
        t += (uint64_t)dur * MS;
        zmb_guard_test_set_clock(t);
        zmb_guard_test_on_idle();
        t += MS;
    }
    atomic_store(&reader_stop, true);
    pthread_join(th, NULL);
    CHECK(atomic_load(&reader_errors) == 0, "concurrent take observed torn record");
    uint32_t s = 0, l = 0;
    zmb_guard_seen(&s, &l);
    CHECK(s == 4000 && l == 579, "publish count bad: s=%u l=%u", s, l);
}

static void step_cf(double sec) {
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, sec, false);
}

static void test_real_watcher_stages_and_stop_and_wake(void) {
    begin_stderr_capture();

    // Stage 2: watcher paused after walk(), turn ends before busy_since check.
    CHECK(zmb_guard_start(40, 1) == 0, "start stage2 failed");
    zmb_guard_test_pause(2);
    uint64_t t0 = 1000 * MS;
    zmb_guard_test_set_clock(t0);
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopDefaultMode, ^{
        zmb_guard_test_set_clock(t0 + 50 * MS);
        CHECK(zmb_guard_test_wait_paused(2, 2000) == 1, "stage 2 pause not reached");
    });
    CFRunLoopWakeUp(CFRunLoopGetMain());
    step_cf(0.05);
    uint32_t s = 0, l = 0, seq = 0, ms = 0;
    uint64_t n = 0;
    char buf[4096];
    zmb_guard_seen(&s, &l);
    CHECK(s == 1 && l == 50, "stage 2 count bad: s=%u l=%u", s, l);
    CHECK(zmb_guard_test_release_and_wait(2000) == 1, "stage 2 release failed");
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "stage 2 take failed");
    buf[n] = 0;
    CHECK(seq == 1 && ms == 50 && strstr(buf, "was held for 50 ms (no stack captured)"),
          "stage 2 record bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);
    char err[4096];
    CHECK(wait_stderr_contains(err, sizeof err, "was held for 50 ms (no stack captured)", 1000),
          "stage 2 stderr missing: [%s]", err);
    CHECK(count_substr(err, "was held for 50 ms") == 1 && !strstr(err, "is held for"),
          "stage 2 stderr bad: [%s]", err);
    CHECK(zmb_guard_stop() == 0, "stop stage2 failed");

    // Stage 3: watcher paused before locking mu; turn ends, fake clock jumps 120ms while idle.
    read_captured_stderr(err, sizeof err);
    CHECK(zmb_guard_start(40, 1) == 0, "start stage3 failed");
    zmb_guard_test_pause(3);
    t0 = 2000 * MS;
    zmb_guard_test_set_clock(t0);
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopDefaultMode, ^{
        zmb_guard_test_set_clock(t0 + 55 * MS);
        CHECK(zmb_guard_test_wait_paused(3, 2000) == 1, "stage 3 pause not reached");
    });
    CFRunLoopWakeUp(CFRunLoopGetMain());
    step_cf(0.05);
    // CFRunLoopRunInMode fires AfterWaiting as its timer expires before returning; close that 0ms turn before idling.
    zmb_guard_test_on_idle();
    zmb_guard_test_set_clock(t0 + 175 * MS);
    CHECK(zmb_guard_test_release_and_wait(2000) == 1, "stage 3 release failed");
    zmb_guard_seen(&s, &l);
    CHECK(s == 1 && l == 55 && zmb_guard_last_ms() == 55, "stage 3 duration inflated: s=%u l=%u last_ms=%u", s, l, zmb_guard_last_ms());
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "stage 3 take failed");
    buf[n] = 0;
    CHECK(seq == 1 && ms == 55 && strstr(buf, "was held for 55 ms (no stack captured)"),
          "stage 3 record bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);
    CHECK(wait_stderr_contains(err, sizeof err, "was held for 55 ms (no stack captured)", 1000),
          "stage 3 stderr missing: [%s]", err);
    CHECK(count_substr(err, "was held for 55 ms") == 1 && !strstr(err, "is held for"),
          "stage 3 stderr bad: [%s]", err);
    CHECK(zmb_guard_stop() == 0, "stop stage3 failed");

    // Stage 1 + rest_after=1 + zs_wake: missed hang after idle wakes watcher to print once with no further turn.
    read_captured_stderr(err, sizeof err);
    CHECK(zmb_guard_start(80, 1) == 0, "start wake failed");
    for (int i = 0; i < 6; i++) step_cf(0.01);
    zmb_guard_test_pause(1);
    t0 = 3000 * MS;
    zmb_guard_test_set_clock(t0);
    zmb_guard_test_on_busy();
    zmb_guard_test_set_clock(t0 + 130 * MS);
    zmb_guard_test_on_idle();
    zmb_guard_test_release();
    CHECK(wait_stderr_contains(err, sizeof err, "was held for 130 ms (no stack captured)", 1500),
          "zs_wake did not flush missed hang on resting watcher: [%s]", err);
    CHECK(zmb_guard_stop() == 0, "stop wake failed");

    // Active hang when stop() is called is counted at stop with exact duration.
    CHECK(zmb_guard_start(80, 0) == 0, "start stop-test failed");
    zmb_guard_test_pause(1);
    t0 = 4000 * MS;
    zmb_guard_test_set_clock(t0);
    zmb_guard_test_on_busy();
    zmb_guard_test_set_clock(t0 + 165 * MS);
    CHECK(zmb_guard_stop() == 0, "stop during hang failed");
    zmb_guard_seen(&s, &l);
    CHECK(s == 1 && l == 165, "hang at stop not counted: s=%u l=%u", s, l);
    CHECK(zmb_guard_take_last(0, &seq, &ms, (uint8_t *)buf, sizeof buf - 1, &n) == 1, "take after stop failed");
    buf[n] = 0;
    CHECK(seq == 1 && ms == 165 && strstr(buf, "was held for 165 ms (no stack captured)"),
          "stop record bad: seq=%u ms=%u buf=[%s]", seq, ms, buf);

    end_stderr_capture();
}

static void test_full_stderr_pipe_does_not_block_main(void) {
    int p[2];
    CHECK(pipe(p) == 0, "pipe failed");
    int wflags = fcntl(p[1], F_GETFL, 0);
    fcntl(p[1], F_SETFL, wflags | O_NONBLOCK);
    char filler[4096];
    memset(filler, 'x', sizeof filler);
    size_t filled = 0;
    while (write(p[1], filler, sizeof filler) > 0) filled += sizeof filler;
    // Switch write end back to blocking so a main-thread fputs() would deadlock immediately.
    fcntl(p[1], F_SETFL, wflags);
    int saved = dup(STDERR_FILENO);
    dup2(p[1], STDERR_FILENO);

    CHECK(zmb_guard_start(80, 1) == 0, "start full-pipe failed");
    uint64_t t0 = 5000 * MS;
    zmb_guard_test_set_clock(t0);
    zmb_guard_test_on_busy();
    zmb_guard_test_set_clock(t0 + 145 * MS);
    uint64_t call0 = mono_ns();
    zmb_guard_test_on_idle();
    uint64_t call_ms = (mono_ns() - call0) / MS;

    // Drain the full pipe so the watcher thread can finish writing and stop cleanly.
    int rflags = fcntl(p[0], F_GETFL, 0);
    fcntl(p[0], F_SETFL, rflags | O_NONBLOCK);
    char tail[256] = {0};
    size_t tail_len = 0;
    char drain[8192];
    size_t skipped = 0;
    uint64_t drain_end = mono_ns() + 1500 * MS;
    bool saw = false;
    while (mono_ns() < drain_end) {
        ssize_t rn = read(p[0], drain, sizeof drain);
        if (rn > 0) {
            skipped += (size_t)rn;
            char window[sizeof tail + sizeof drain + 1];
            memcpy(window, tail, tail_len);
            memcpy(window + tail_len, drain, (size_t)rn);
            window[tail_len + (size_t)rn] = 0;
            if (strstr(window, "was held for 145 ms (no stack captured)")) {
                saw = true;
                break;
            }
            size_t total = tail_len + (size_t)rn;
            tail_len = total < sizeof tail ? total : sizeof tail;
            memcpy(tail, window + total - tail_len, tail_len);
        } else {
            usleep(2000);
        }
    }
    dup2(saved, STDERR_FILENO);
    close(saved);
    close(p[0]);
    close(p[1]);
    CHECK(zmb_guard_stop() == 0, "stop full-pipe failed");
    CHECK(call_ms < 50, "main thread blocked on full stderr pipe: %llu ms (filled=%zu)", (unsigned long long)call_ms, filled);
    CHECK(saw, "missed hang never arrived after draining pipe (skipped=%zu)", skipped);
}

int main(void) {
    alarm(30);
    test_normal_and_missed_tick();
    test_b_published_before_a_recorded();
    test_preempt_between_now_and_exchange();
    test_caught_hang_single_owner_and_multiple_between_polls();
    test_take_during_publishing();
    test_real_watcher_stages_and_stop_and_wake();
    test_full_stderr_pipe_does_not_block_main();
    if (fail_count) {
        fprintf(stderr, "FAILED: %d check(s)\n", fail_count);
        fail_restore();
    }
    printf("main_guard deterministic tests: ALL PASSED\n");
    return 0;
}
