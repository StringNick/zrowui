#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // clock_gettime and syscall, which -std=c11 hides
#endif
#ifndef __wasm__
#include "abi_handles.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef SRWLOCK zr_mutex_t;
typedef CONDITION_VARIABLE zr_cond_t;
#define ZR_MUTEX_INITIALIZER SRWLOCK_INIT

static inline void zr_mutex_init(zr_mutex_t *m) { InitializeSRWLock(m); }
static inline void zr_mutex_lock(zr_mutex_t *m) { AcquireSRWLockExclusive(m); }
static inline void zr_mutex_unlock(zr_mutex_t *m) { ReleaseSRWLockExclusive(m); }
static inline void zr_cond_init(zr_cond_t *cv) { InitializeConditionVariable(cv); }
static inline int zr_cond_timedwait_ms(zr_cond_t *cv, zr_mutex_t *m, uint32_t ms) {
    return SleepConditionVariableSRW(cv, m, ms, 0) ? 0 : 1;
}
static inline void zr_cond_broadcast(zr_cond_t *cv) { WakeAllConditionVariable(cv); }
#else
#include <errno.h>
#include <pthread.h>
#include <time.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

typedef pthread_mutex_t zr_mutex_t;
typedef pthread_cond_t zr_cond_t;
#define ZR_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER

static inline void zr_mutex_init(zr_mutex_t *m) { pthread_mutex_init(m, NULL); }
static inline void zr_mutex_lock(zr_mutex_t *m) { pthread_mutex_lock(m); }
static inline void zr_mutex_unlock(zr_mutex_t *m) { pthread_mutex_unlock(m); }
static inline void zr_cond_init(zr_cond_t *cv) { pthread_cond_init(cv, NULL); }
static inline int zr_cond_timedwait_ms(zr_cond_t *cv, zr_mutex_t *m, uint32_t ms) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(ms / 1000u);
    ts.tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    int rc = pthread_cond_timedwait(cv, m, &ts);
    return (rc == ETIMEDOUT) ? 1 : 0;
}
static inline void zr_cond_broadcast(zr_cond_t *cv) { pthread_cond_broadcast(cv); }
#endif

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define ZR_CTX_MAGIC 0x5A524F5755494354ULL
#define ZR_MAX_CTX_SLOTS 256u
#define ZR_MAX_PDF_SLOTS 256u
#define ZR_APP_COUNTERS_CAP 65536u
#define ZR_ST_OK 0
#define ZR_ST_INVALID_ARG 1
#define ZR_ST_STALE_HANDLE 5
#define ZR_ST_BUSY 9
#define ZR_ST_INTERNAL 23

typedef struct ZrCtxSlot {
    _Atomic uint64_t magic;
    uint32_t index;
    _Atomic uint32_t generation;
    _Atomic uint64_t engine_box_raw;
    uint64_t queue_box_raw;
    _Atomic uint64_t creator_tid;
    zr_mutex_t mu;
    zr_mutex_t queue_mu;
    zr_cond_t drain_cv;
    uint32_t active_queue_ops;
    _Atomic uint32_t destroyed;
    _Atomic uint32_t poisoned;
    _Atomic uint32_t queue_poisoned;
    _Atomic uint32_t live_nodes;
    _Atomic uint32_t loop_stop;
    _Atomic uint32_t loop_stop_reason;
    _Atomic uint32_t loop_stop_signal;
    uint32_t quit_handler;
    uint64_t worker_tid;
    uint32_t worker_clean;
    _Atomic uint32_t in_use;
} ZrCtxSlot;

typedef struct ZrPdfSlot {
    uint32_t generation;
    uint32_t in_use;
    uint64_t doc_box_raw;
} ZrPdfSlot;

static zr_mutex_t g_ctx_table_mu = ZR_MUTEX_INITIALIZER;
static ZrCtxSlot g_ctx_slots[ZR_MAX_CTX_SLOTS];
static _Atomic uint32_t g_ctx_inited = 0;

static zr_mutex_t g_pdf_table_mu = ZR_MUTEX_INITIALIZER;
static ZrPdfSlot g_pdf_slots[ZR_MAX_PDF_SLOTS];

static zr_mutex_t g_ext_loader_mu = ZR_MUTEX_INITIALIZER;
static uint64_t g_ext_loader_box = 0;

static _Atomic uint32_t g_reload_pending = 0;

static zr_mutex_t g_app_counters_mu = ZR_MUTEX_INITIALIZER;
static uint8_t g_app_counters[ZR_APP_COUNTERS_CAP];
static uint32_t g_app_counters_len = 0;

static _Thread_local uint64_t t_attached_ctx_tok = 0;
static _Thread_local uint32_t t_active_queue_slot_idx1 = 0;
static _Thread_local uint32_t t_active_queue_gen = 0;

static inline uint64_t zr_encode_ctx_token(uint32_t slot_index, uint32_t generation) {
    if (sizeof(uintptr_t) >= 8u) {
        return ((uint64_t)generation << 32u) | (uint64_t)(slot_index + 1u);
    }
    return (uint64_t)(((generation & 0xFFFFu) << 16u) | ((slot_index + 1u) & 0xFFFFu));
}

static inline int zr_unpack_ctx_token(const uint8_t *ctx_ptr, uint32_t *out_idx, uint32_t *out_gen) {
    if (!ctx_ptr) return 0;
    uint64_t tok = (uint64_t)(uintptr_t)ctx_ptr;
    uint32_t idx1 = 0u;
    uint32_t gen = 0u;
    if (sizeof(uintptr_t) >= 8u) {
        idx1 = (uint32_t)(tok & 0xFFFFFFFFULL);
        gen = (uint32_t)(tok >> 32u);
    } else {
        idx1 = (uint32_t)(tok & 0xFFFFULL);
        gen = (uint32_t)((tok >> 16u) & 0xFFFFULL);
    }
    if (idx1 == 0u || idx1 > ZR_MAX_CTX_SLOTS || gen == 0u) return 0;
    *out_idx = idx1 - 1u;
    *out_gen = gen;
    return 1;
}

static void zr_init_table_locked(void) {
    if (atomic_load_explicit(&g_ctx_inited, memory_order_relaxed)) return;
    for (uint32_t i = 0; i < ZR_MAX_CTX_SLOTS; i++) {
        atomic_init(&g_ctx_slots[i].magic, 0);
        g_ctx_slots[i].index = i;
        atomic_init(&g_ctx_slots[i].generation, 1u);
        atomic_init(&g_ctx_slots[i].engine_box_raw, 0);
        atomic_init(&g_ctx_slots[i].creator_tid, 0);
        atomic_init(&g_ctx_slots[i].destroyed, 0u);
        atomic_init(&g_ctx_slots[i].poisoned, 0u);
        atomic_init(&g_ctx_slots[i].queue_poisoned, 0u);
        atomic_init(&g_ctx_slots[i].live_nodes, 0u);
        atomic_init(&g_ctx_slots[i].loop_stop, 0u);
        atomic_init(&g_ctx_slots[i].loop_stop_reason, 0u);
        atomic_init(&g_ctx_slots[i].loop_stop_signal, 0u);
        atomic_init(&g_ctx_slots[i].in_use, 0u);
        zr_mutex_init(&g_ctx_slots[i].mu);
        zr_mutex_init(&g_ctx_slots[i].queue_mu);
        zr_cond_init(&g_ctx_slots[i].drain_cv);
    }
    atomic_store_explicit(&g_ctx_inited, 1u, memory_order_release);
}

// Returns: 1 = live slot matches generation, -1 = stale handle, 0 = invalid token.
static int zr_decode_ctx_handle(const uint8_t *ctx_ptr, ZrCtxSlot **out_slot) {
    if (out_slot) *out_slot = NULL;
    if (!ctx_ptr || !atomic_load_explicit(&g_ctx_inited, memory_order_acquire)) return 0;
    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!zr_unpack_ctx_token(ctx_ptr, &idx, &gen)) return 0;
    ZrCtxSlot *slot = &g_ctx_slots[idx];
    if (out_slot) *out_slot = slot;
    if (!atomic_load_explicit(&slot->in_use, memory_order_acquire)) return -1;
    if (atomic_load_explicit(&slot->magic, memory_order_acquire) != ZR_CTX_MAGIC) return -1;
    if (atomic_load_explicit(&slot->generation, memory_order_acquire) != gen) return -1;
    return 1;
}

static ZrCtxSlot *zr_slot_from_ptr(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = NULL;
    if (zr_decode_ctx_handle(ctx_ptr, &slot) != 1) return NULL;
    return slot;
}

uint64_t zr_abi_current_tid(void) {
#ifdef _WIN32
    return (uint64_t)GetCurrentThreadId();
#elif defined(__APPLE__)
    uint64_t tid = 0;
    if (pthread_threadid_np(NULL, &tid) == 0) {
        return tid;
    }
    return (uint64_t)(uintptr_t)pthread_self();
#elif defined(__linux__)
    return (uint64_t)syscall(SYS_gettid);
#else
    return (uint64_t)(uintptr_t)pthread_self();
#endif
}

#ifdef _WIN32
static _Atomic int64_t g_qpc_freq = 0;
#endif

uint64_t zr_abi_monotonic_ns(void) {
#ifdef _WIN32
    int64_t freq = atomic_load_explicit(&g_qpc_freq, memory_order_acquire);
    if (freq <= 0) {
        LARGE_INTEGER f;
        if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) return 0;
        freq = f.QuadPart;
        atomic_store_explicit(&g_qpc_freq, freq, memory_order_release);
    }
    LARGE_INTEGER now;
    if (!QueryPerformanceCounter(&now) || now.QuadPart <= 0) return 0;
    uint64_t count = (uint64_t)now.QuadPart;
    uint64_t f = (uint64_t)freq;
#ifdef __SIZEOF_INT128__
    return (uint64_t)(((__uint128_t)count * 1000000000ULL) / f);
#else
    uint64_t sec = count / f;
    uint64_t rem = count % f;
    uint64_t ns;
    if (rem <= UINT64_MAX / 1000000000ULL) {
        ns = (rem * 1000000000ULL) / f;
    } else {
        ns = (uint64_t)(((double)rem * 1000000000.0) / (double)f);
    }
    return sec * 1000000000ULL + ns;
#endif
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

uint64_t zr_abi_ctx_alloc(uint64_t engine_box_raw, uint64_t queue_box_raw) {
    if (engine_box_raw == 0 || queue_box_raw == 0) return 0;
    zr_mutex_lock(&g_ctx_table_mu);
    zr_init_table_locked();
    ZrCtxSlot *chosen = NULL;
    for (uint32_t i = 0; i < ZR_MAX_CTX_SLOTS; i++) {
        if (!atomic_load_explicit(&g_ctx_slots[i].in_use, memory_order_relaxed)) {
            chosen = &g_ctx_slots[i];
            break;
        }
    }
    if (!chosen) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return 0;
    }
    zr_mutex_lock(&chosen->mu);
    uint32_t gen = atomic_load_explicit(&chosen->generation, memory_order_relaxed);
    if (gen == 0u) {
        gen = 1u;
        atomic_store_explicit(&chosen->generation, gen, memory_order_relaxed);
    }
    atomic_store_explicit(&chosen->engine_box_raw, engine_box_raw, memory_order_release);
    chosen->queue_box_raw = queue_box_raw;
    atomic_store_explicit(&chosen->creator_tid, zr_abi_current_tid(), memory_order_release);
    chosen->active_queue_ops = 0;
    atomic_store_explicit(&chosen->loop_stop, 0u, memory_order_release);
    atomic_store_explicit(&chosen->loop_stop_reason, 0u, memory_order_release);
    atomic_store_explicit(&chosen->loop_stop_signal, 0u, memory_order_release);
    chosen->quit_handler = 0;
    chosen->worker_tid = 0;
    chosen->worker_clean = 0;
    atomic_store_explicit(&chosen->destroyed, 0u, memory_order_release);
    atomic_store_explicit(&chosen->poisoned, 0u, memory_order_release);
    atomic_store_explicit(&chosen->queue_poisoned, 0u, memory_order_release);
    atomic_store_explicit(&chosen->live_nodes, 0u, memory_order_release);
    atomic_store_explicit(&chosen->magic, ZR_CTX_MAGIC, memory_order_release);
    atomic_store_explicit(&chosen->in_use, 1u, memory_order_release);
    uint64_t tok = zr_encode_ctx_token(chosen->index, gen);
    zr_mutex_unlock(&chosen->mu);
    zr_mutex_unlock(&g_ctx_table_mu);
    return tok;
}

int32_t zr_abi_ctx_engine_box_checked(const uint8_t *ctx_ptr, uint64_t *out_box) {
    if (out_box) *out_box = 0;
    ZrCtxSlot *slot = NULL;
    int dec = zr_decode_ctx_handle(ctx_ptr, &slot);
    if (dec == 0) return ZR_ST_INVALID_ARG;
    if (dec < 0) return ZR_ST_STALE_HANDLE;
    // Lock-free fast path on creator thread: only the creator thread can destroy this slot.
    if (atomic_load_explicit(&slot->creator_tid, memory_order_acquire) == zr_abi_current_tid()) {
        if (atomic_load_explicit(&slot->destroyed, memory_order_acquire)) return ZR_ST_STALE_HANDLE;
        if (atomic_load_explicit(&slot->poisoned, memory_order_acquire)) return ZR_ST_INTERNAL;
        uint64_t raw = atomic_load_explicit(&slot->engine_box_raw, memory_order_acquire);
        if (raw == 0) return ZR_ST_STALE_HANDLE;
        if (out_box) *out_box = raw;
        return ZR_ST_OK;
    }
    zr_mutex_lock(&g_ctx_table_mu);
    dec = zr_decode_ctx_handle(ctx_ptr, &slot);
    if (dec == 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return ZR_ST_INVALID_ARG;
    }
    if (dec < 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return ZR_ST_STALE_HANDLE;
    }
    zr_mutex_lock(&slot->mu);
    int32_t st = ZR_ST_OK;
    uint64_t raw = 0;
    if (atomic_load_explicit(&slot->destroyed, memory_order_relaxed)) {
        st = ZR_ST_STALE_HANDLE;
    } else if (atomic_load_explicit(&slot->poisoned, memory_order_relaxed)) {
        st = ZR_ST_INTERNAL;
    } else {
        raw = atomic_load_explicit(&slot->engine_box_raw, memory_order_relaxed);
        if (raw == 0) st = ZR_ST_STALE_HANDLE;
    }
    zr_mutex_unlock(&slot->mu);
    zr_mutex_unlock(&g_ctx_table_mu);
    if (out_box) *out_box = raw;
    return st;
}

uint64_t zr_abi_ctx_engine_box(const uint8_t *ctx_ptr) {
    uint64_t raw = 0;
    return (zr_abi_ctx_engine_box_checked(ctx_ptr, &raw) == ZR_ST_OK) ? raw : 0;
}

void zr_abi_ctx_mark_poisoned(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (!slot) return;
    atomic_store_explicit(&slot->poisoned, 1u, memory_order_release);
}

void zr_abi_ctx_set_live_nodes(const uint8_t *ctx_ptr, uint32_t live_nodes) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (!slot) return;
    if (atomic_load_explicit(&slot->destroyed, memory_order_acquire)) return;
    atomic_store_explicit(&slot->live_nodes, live_nodes, memory_order_release);
}

uint32_t zr_abi_ctx_live_nodes(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (!slot) return 0u;
    if (atomic_load_explicit(&slot->destroyed, memory_order_acquire)) return 0u;
    return atomic_load_explicit(&slot->live_nodes, memory_order_acquire);
}

int32_t zr_abi_ctx_is_creator(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (!slot) return 0;
    if (atomic_load_explicit(&slot->destroyed, memory_order_acquire)) return 0;
    return (atomic_load_explicit(&slot->creator_tid, memory_order_acquire) == zr_abi_current_tid()) ? 1 : 0;
}

// Acquires a serialized lease on `queue_box_raw` so a worker thread can call
// `try_box_ticket` -> `box_open` -> `Queue.share()` -> `box_restore` without racing another worker.
// Caller MUST pair every non-zero return with `zr_abi_ctx_end_queue(ctx_ptr)`.
// Detects leaked TLS queue locks from a prior Blood trap on the same thread and recovers instead of deadlocking.
uint64_t zr_abi_ctx_begin_queue(const uint8_t *ctx_ptr) {
    if (t_active_queue_slot_idx1 != 0u && t_active_queue_slot_idx1 <= ZR_MAX_CTX_SLOTS) {
        // Prior Blood trap unwound via setjmp without calling zr_abi_ctx_end_queue on this thread.
        ZrCtxSlot *leaked = &g_ctx_slots[t_active_queue_slot_idx1 - 1u];
        t_active_queue_slot_idx1 = 0u;
        t_active_queue_gen = 0u;
        atomic_store_explicit(&leaked->queue_poisoned, 1u, memory_order_release);
        zr_mutex_unlock(&leaked->queue_mu);
        zr_mutex_lock(&leaked->mu);
        if (leaked->active_queue_ops > 0u) {
            leaked->active_queue_ops -= 1u;
            if (leaked->active_queue_ops == 0u && atomic_load_explicit(&leaked->destroyed, memory_order_relaxed)) {
                zr_cond_broadcast(&leaked->drain_cv);
            }
        }
        zr_mutex_unlock(&leaked->mu);
    }
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (!slot) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return 0;
    }
    zr_mutex_lock(&slot->mu);
    if (atomic_load_explicit(&slot->destroyed, memory_order_relaxed) ||
        atomic_load_explicit(&slot->queue_poisoned, memory_order_relaxed) ||
        slot->queue_box_raw == 0) {
        zr_mutex_unlock(&slot->mu);
        zr_mutex_unlock(&g_ctx_table_mu);
        return 0;
    }
    slot->active_queue_ops += 1;
    uint64_t qraw = slot->queue_box_raw;
    uint32_t sidx1 = slot->index + 1u;
    uint32_t sgen = atomic_load_explicit(&slot->generation, memory_order_relaxed);
    zr_mutex_unlock(&slot->mu);
    zr_mutex_unlock(&g_ctx_table_mu);
    zr_mutex_lock(&slot->queue_mu);
    t_active_queue_slot_idx1 = sidx1;
    t_active_queue_gen = sgen;
    return qraw;
}

void zr_abi_ctx_end_queue(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (!slot) {
        if (t_active_queue_slot_idx1 != 0u && t_active_queue_slot_idx1 <= ZR_MAX_CTX_SLOTS) {
            slot = &g_ctx_slots[t_active_queue_slot_idx1 - 1u];
        } else {
            return;
        }
    }
    t_active_queue_slot_idx1 = 0u;
    t_active_queue_gen = 0u;
    zr_mutex_unlock(&slot->queue_mu);
    zr_mutex_lock(&slot->mu);
    if (slot->active_queue_ops > 0) {
        slot->active_queue_ops -= 1;
        if (slot->active_queue_ops == 0 && atomic_load_explicit(&slot->destroyed, memory_order_relaxed)) {
            zr_cond_broadcast(&slot->drain_cv);
        }
    }
    zr_mutex_unlock(&slot->mu);
}

int32_t zr_abi_ctx_begin_destroy(uint8_t *ctx_ptr, uint64_t *out_engine_box, uint64_t *out_queue_box) {
    if (!out_engine_box || !out_queue_box) return 0;
    *out_engine_box = 0;
    *out_queue_box = 0;
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = NULL;
    int dec = zr_decode_ctx_handle(ctx_ptr, &slot);
    if (dec == 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return 0; // INVALID_ARG
    }
    if (dec < 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return -2; // STALE_HANDLE
    }
    zr_mutex_lock(&slot->mu);
    if (atomic_load_explicit(&slot->destroyed, memory_order_relaxed)) {
        zr_mutex_unlock(&slot->mu);
        zr_mutex_unlock(&g_ctx_table_mu);
        return -2; // STALE_HANDLE
    }
    if (atomic_load_explicit(&slot->creator_tid, memory_order_relaxed) != zr_abi_current_tid()) {
        zr_mutex_unlock(&slot->mu);
        zr_mutex_unlock(&g_ctx_table_mu);
        return -1; // BUSY (wrong thread)
    }
    atomic_store_explicit(&slot->destroyed, 1u, memory_order_release);
    atomic_store_explicit(&slot->live_nodes, 0u, memory_order_release);
    zr_mutex_unlock(&g_ctx_table_mu);
    // Bounded drain wait (max 2000ms) so a trapped foreign worker can never deadlock main-thread destroy.
    uint32_t waited_ms = 0u;
    while (slot->active_queue_ops > 0 && waited_ms < 2000u) {
        if (zr_cond_timedwait_ms(&slot->drain_cv, &slot->mu, 100u) != 0) {
            waited_ms += 100u;
        }
    }
    *out_engine_box = atomic_load_explicit(&slot->engine_box_raw, memory_order_relaxed);
    *out_queue_box = (slot->active_queue_ops == 0) ? slot->queue_box_raw : 0;
    atomic_store_explicit(&slot->engine_box_raw, 0, memory_order_release);
    slot->queue_box_raw = 0;
    zr_mutex_unlock(&slot->mu);
    return 1;
}

void zr_abi_ctx_finish_destroy(uint8_t *ctx_ptr) {
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (slot) {
        zr_mutex_lock(&slot->mu);
        atomic_store_explicit(&slot->magic, 0, memory_order_release);
        atomic_store_explicit(&slot->in_use, 0u, memory_order_release);
        atomic_store_explicit(&slot->poisoned, 0u, memory_order_release);
        atomic_store_explicit(&slot->queue_poisoned, 0u, memory_order_release);
        uint32_t next_gen = atomic_load_explicit(&slot->generation, memory_order_relaxed) + 1u;
        if (next_gen == 0u) next_gen = 1u;
        atomic_store_explicit(&slot->generation, next_gen, memory_order_release);
        zr_mutex_unlock(&slot->mu);
    }
    zr_mutex_unlock(&g_ctx_table_mu);
}

void zr_abi_ext_loader_lock(void) { zr_mutex_lock(&g_ext_loader_mu); }
uint64_t zr_abi_ext_loader_get(void) { return g_ext_loader_box; }
void zr_abi_ext_loader_set(uint64_t raw_box) { g_ext_loader_box = raw_box; }
void zr_abi_ext_loader_unlock(void) { zr_mutex_unlock(&g_ext_loader_mu); }

int32_t zr_abi_ctx_worker_attach(const uint8_t *ctx_ptr) {
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = NULL;
    int dec = zr_decode_ctx_handle(ctx_ptr, &slot);
    if (dec == 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return ZR_ST_INVALID_ARG;
    }
    if (dec < 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return ZR_ST_STALE_HANDLE;
    }
    zr_mutex_lock(&slot->mu);
    if (atomic_load_explicit(&slot->destroyed, memory_order_relaxed)) {
        zr_mutex_unlock(&slot->mu);
        zr_mutex_unlock(&g_ctx_table_mu);
        return 16; // SHUTDOWN
    }
    uint64_t tid = zr_abi_current_tid();
    if (slot->worker_tid != 0 && slot->worker_tid != tid) {
        zr_mutex_unlock(&slot->mu);
        zr_mutex_unlock(&g_ctx_table_mu);
        return ZR_ST_BUSY;
    }
    slot->worker_tid = tid;
    slot->worker_clean = 0;
    t_attached_ctx_tok = (uint64_t)(uintptr_t)ctx_ptr;
    zr_mutex_unlock(&slot->mu);
    zr_mutex_unlock(&g_ctx_table_mu);
    return 0;
}

int32_t zr_abi_ctx_worker_detach(void) {
    uint64_t tok = t_attached_ctx_tok;
    if (tok == 0) return 0;
    t_attached_ctx_tok = 0;
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = zr_slot_from_ptr((const uint8_t *)(uintptr_t)tok);
    if (slot) {
        zr_mutex_lock(&slot->mu);
        if (slot->worker_tid == zr_abi_current_tid()) {
            slot->worker_tid = 0;
        }
        zr_mutex_unlock(&slot->mu);
    }
    zr_mutex_unlock(&g_ctx_table_mu);
    return 0;
}

int32_t zr_abi_ctx_worker_clean_exit(const uint8_t *ctx_ptr) {
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = NULL;
    int dec = zr_decode_ctx_handle(ctx_ptr, &slot);
    if (dec == 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return ZR_ST_INVALID_ARG;
    }
    if (dec < 0) {
        zr_mutex_unlock(&g_ctx_table_mu);
        return ZR_ST_STALE_HANDLE;
    }
    zr_mutex_lock(&slot->mu);
    slot->worker_clean = 1;
    zr_mutex_unlock(&slot->mu);
    zr_mutex_unlock(&g_ctx_table_mu);
    return 0;
}

uint64_t zr_abi_pdf_alloc(uint64_t doc_box_raw) {
    if (doc_box_raw == 0) return 0;
    zr_mutex_lock(&g_pdf_table_mu);
    for (uint32_t i = 0; i < ZR_MAX_PDF_SLOTS; i++) {
        if (!g_pdf_slots[i].in_use) {
            if (g_pdf_slots[i].generation == 0) g_pdf_slots[i].generation = 1;
            g_pdf_slots[i].in_use = 1;
            g_pdf_slots[i].doc_box_raw = doc_box_raw;
            uint64_t packed = (uint64_t)i | ((uint64_t)g_pdf_slots[i].generation << 32u);
            zr_mutex_unlock(&g_pdf_table_mu);
            return packed;
        }
    }
    zr_mutex_unlock(&g_pdf_table_mu);
    return 0;
}

uint64_t zr_abi_pdf_get(uint32_t index, uint32_t generation) {
    if (index >= ZR_MAX_PDF_SLOTS || generation == 0) return 0;
    zr_mutex_lock(&g_pdf_table_mu);
    uint64_t raw = (g_pdf_slots[index].in_use && g_pdf_slots[index].generation == generation)
        ? g_pdf_slots[index].doc_box_raw
        : 0;
    zr_mutex_unlock(&g_pdf_table_mu);
    return raw;
}

uint64_t zr_abi_pdf_remove(uint32_t index, uint32_t generation) {
    if (index >= ZR_MAX_PDF_SLOTS || generation == 0) return 0;
    zr_mutex_lock(&g_pdf_table_mu);
    uint64_t raw = 0;
    if (g_pdf_slots[index].in_use && g_pdf_slots[index].generation == generation) {
        raw = g_pdf_slots[index].doc_box_raw;
        g_pdf_slots[index].doc_box_raw = 0;
        g_pdf_slots[index].in_use = 0;
        g_pdf_slots[index].generation += 1;
        if (g_pdf_slots[index].generation == 0) g_pdf_slots[index].generation = 1;
    }
    zr_mutex_unlock(&g_pdf_table_mu);
    return raw;
}

uint32_t zr_abi_pdf_live_count(void) {
    zr_mutex_lock(&g_pdf_table_mu);
    uint32_t n = 0;
    for (uint32_t i = 0; i < ZR_MAX_PDF_SLOTS; i++) {
        if (g_pdf_slots[i].in_use) n += 1;
    }
    zr_mutex_unlock(&g_pdf_table_mu);
    return n;
}

void zr_abi_reload_request(uint32_t kind) {
    atomic_store_explicit(&g_reload_pending, kind == 0 ? 1u : kind, memory_order_release);
}

uint32_t zr_abi_reload_take(void) {
    return atomic_exchange_explicit(&g_reload_pending, 0u, memory_order_acq_rel);
}

void zr_abi_loop_stop_request(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (slot) {
        atomic_store_explicit(&slot->loop_stop, 1u, memory_order_release);
    }
}

int32_t zr_abi_loop_stop_pending(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (!slot) return 0;
    return atomic_load_explicit(&slot->loop_stop, memory_order_acquire) ? 1 : 0;
}

static int32_t zr_loop_on_trigger_cb(void *user, uint32_t reason, uint32_t arg) {
    ZrCtxSlot *slot = zr_slot_from_ptr((const uint8_t *)user);
    if (slot) {
        atomic_store_explicit(&slot->loop_stop_reason, reason, memory_order_release);
        atomic_store_explicit(&slot->loop_stop_signal, arg, memory_order_release);
    }
    return 1; // Leave the platform loop cleanly.
}

static void zr_loop_on_wake_cb(void *user) {
    (void)user;
}

uint64_t zr_abi_loop_on_trigger_fn(void) {
    return (uint64_t)(uintptr_t)&zr_loop_on_trigger_cb;
}

uint64_t zr_abi_loop_on_wake_fn(void) {
    return (uint64_t)(uintptr_t)&zr_loop_on_wake_cb;
}

void zr_abi_loop_reset_outcome(const uint8_t *ctx_ptr) {
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (slot) {
        atomic_store_explicit(&slot->loop_stop_reason, 0u, memory_order_release);
        atomic_store_explicit(&slot->loop_stop_signal, 0u, memory_order_release);
    }
}

void zr_abi_loop_take_outcome(const uint8_t *ctx_ptr, uint32_t *out_reason, uint32_t *out_signal) {
    if (out_reason) *out_reason = 0u;
    if (out_signal) *out_signal = 0u;
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (slot) {
        if (out_reason) *out_reason = atomic_exchange_explicit(&slot->loop_stop_reason, 0u, memory_order_acq_rel);
        if (out_signal) *out_signal = atomic_exchange_explicit(&slot->loop_stop_signal, 0u, memory_order_acq_rel);
    }
}

void zr_abi_quit_handler_set(const uint8_t *ctx_ptr, uint32_t enabled) {
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    if (slot) {
        zr_mutex_lock(&slot->mu);
        slot->quit_handler = enabled ? 1u : 0u;
        zr_mutex_unlock(&slot->mu);
    }
    zr_mutex_unlock(&g_ctx_table_mu);
}

uint32_t zr_abi_quit_handler_get(const uint8_t *ctx_ptr) {
    zr_mutex_lock(&g_ctx_table_mu);
    ZrCtxSlot *slot = zr_slot_from_ptr(ctx_ptr);
    uint32_t v = 0;
    if (slot) {
        zr_mutex_lock(&slot->mu);
        v = slot->quit_handler;
        zr_mutex_unlock(&slot->mu);
    }
    zr_mutex_unlock(&g_ctx_table_mu);
    return v;
}

int32_t zr_abi_app_counters_set(const uint8_t *ptr, size_t len) {
    if (!ptr && len > 0) return 1;
    if (len > ZR_APP_COUNTERS_CAP) return 7;
    zr_mutex_lock(&g_app_counters_mu);
    if (len > 0) memcpy(g_app_counters, ptr, len);
    g_app_counters_len = (uint32_t)len;
    zr_mutex_unlock(&g_app_counters_mu);
    return 0;
}

int32_t zr_abi_app_counters_get(uint8_t *out_ptr, uint32_t cap, uint32_t *out_len) {
    if (!out_len) return 1;
    zr_mutex_lock(&g_app_counters_mu);
    uint32_t n = g_app_counters_len;
    *out_len = n;
    if (n > cap) {
        zr_mutex_unlock(&g_app_counters_mu);
        return 7; // LIMIT
    }
    if (n > 0) {
        if (!out_ptr) {
            zr_mutex_unlock(&g_app_counters_mu);
            return 1;
        }
        memcpy(out_ptr, g_app_counters, n);
    }
    zr_mutex_unlock(&g_app_counters_mu);
    return 0;
}

const uint8_t *zr_abi_addr_to_ptr(uint64_t addr) {
    return (const uint8_t *)(uintptr_t)addr;
}

uint8_t *zr_abi_addr_to_mut_ptr(uint64_t addr) {
    return (uint8_t *)(uintptr_t)addr;
}

uint64_t zr_abi_ptr_to_addr(const uint8_t *ptr) {
    return (uint64_t)(uintptr_t)ptr;
}

uint64_t zr_abi_mut_ptr_to_addr(uint8_t *ptr) {
    return (uint64_t)(uintptr_t)ptr;
}

const uint8_t *zr_abi_slice_ptr(const uint8_t *src, size_t len) {
    (void)len;
    return src;
}

uint8_t *zr_abi_slice_mut_ptr(uint8_t *src, size_t len) {
    (void)len;
    return src;
}

int32_t zr_abi_read_u32(const uint8_t *ptr, uint32_t byte_off, uint32_t *out_val) {
    if (!ptr || !out_val) return 1;
    uint32_t v = 0;
    memcpy(&v, ptr + byte_off, sizeof(v));
    *out_val = v;
    return 0;
}

int32_t zr_abi_read_u64(const uint8_t *ptr, uint32_t byte_off, uint64_t *out_val) {
    if (!ptr || !out_val) return 1;
    uint64_t v = 0;
    memcpy(&v, ptr + byte_off, sizeof(v));
    *out_val = v;
    return 0;
}

int32_t zr_abi_write_u8(uint8_t *ptr, uint32_t byte_off, uint8_t val) {
    if (!ptr) return 1;
    ptr[byte_off] = val;
    return 0;
}

int32_t zr_abi_write_u16(uint8_t *ptr, uint32_t byte_off, uint16_t val) {
    if (!ptr) return 1;
    memcpy(ptr + byte_off, &val, sizeof(val));
    return 0;
}

int32_t zr_abi_write_u32(uint8_t *ptr, uint32_t byte_off, uint32_t val) {
    if (!ptr) return 1;
    memcpy(ptr + byte_off, &val, sizeof(val));
    return 0;
}

int32_t zr_abi_write_i32(uint8_t *ptr, uint32_t byte_off, int32_t val) {
    if (!ptr) return 1;
    memcpy(ptr + byte_off, &val, sizeof(val));
    return 0;
}

int32_t zr_abi_write_u64(uint8_t *ptr, uint32_t byte_off, uint64_t val) {
    if (!ptr) return 1;
    memcpy(ptr + byte_off, &val, sizeof(val));
    return 0;
}

int32_t zr_abi_write_f32(uint8_t *ptr, uint32_t byte_off, float val) {
    if (!ptr) return 1;
    memcpy(ptr + byte_off, &val, sizeof(val));
    return 0;
}

int32_t zr_abi_write_f64(uint8_t *ptr, uint32_t byte_off, double val) {
    if (!ptr) return 1;
    memcpy(ptr + byte_off, &val, sizeof(val));
    return 0;
}

#define ZR_MAX_MEDIA_HANDLES 64u
typedef struct ZrMediaSlot {
    uint64_t ctx_addr;
    uint32_t idx;
    uint32_t gen;
    uint32_t is_stream;
    uint32_t in_use;
    uint64_t raw_handle;
} ZrMediaSlot;
static zr_mutex_t g_media_mu = ZR_MUTEX_INITIALIZER;
static ZrMediaSlot g_media_slots[ZR_MAX_MEDIA_HANDLES];

int32_t zr_abi_media_put(const uint8_t *ctx_ptr, uint32_t idx, uint32_t gen, uint32_t is_stream, uint64_t raw_handle) {
    if (!ctx_ptr || raw_handle == 0) return 1;
    uint64_t caddr = (uint64_t)(uintptr_t)ctx_ptr;
    zr_mutex_lock(&g_media_mu);
    for (uint32_t i = 0; i < ZR_MAX_MEDIA_HANDLES; i++) {
        if (!g_media_slots[i].in_use) {
            g_media_slots[i].ctx_addr = caddr;
            g_media_slots[i].idx = idx;
            g_media_slots[i].gen = gen;
            g_media_slots[i].is_stream = is_stream ? 1u : 0u;
            g_media_slots[i].raw_handle = raw_handle;
            g_media_slots[i].in_use = 1u;
            zr_mutex_unlock(&g_media_mu);
            return 0;
        }
    }
    zr_mutex_unlock(&g_media_mu);
    return 7; // LIMIT
}

int32_t zr_abi_media_get(const uint8_t *ctx_ptr, uint32_t idx, uint32_t gen, uint32_t *out_is_stream, uint64_t *out_handle) {
    if (!ctx_ptr || !out_handle) return 0;
    *out_handle = 0;
    if (out_is_stream) *out_is_stream = 0;
    uint64_t caddr = (uint64_t)(uintptr_t)ctx_ptr;
    zr_mutex_lock(&g_media_mu);
    for (uint32_t i = 0; i < ZR_MAX_MEDIA_HANDLES; i++) {
        if (g_media_slots[i].in_use && g_media_slots[i].ctx_addr == caddr &&
            g_media_slots[i].idx == idx && g_media_slots[i].gen == gen) {
            *out_handle = g_media_slots[i].raw_handle;
            if (out_is_stream) *out_is_stream = g_media_slots[i].is_stream;
            zr_mutex_unlock(&g_media_mu);
            return 1;
        }
    }
    zr_mutex_unlock(&g_media_mu);
    return 0;
}

int32_t zr_abi_media_take(const uint8_t *ctx_ptr, uint32_t idx, uint32_t gen, uint32_t *out_is_stream, uint64_t *out_handle) {
    if (!ctx_ptr || !out_handle) return 0;
    *out_handle = 0;
    if (out_is_stream) *out_is_stream = 0;
    uint64_t caddr = (uint64_t)(uintptr_t)ctx_ptr;
    zr_mutex_lock(&g_media_mu);
    for (uint32_t i = 0; i < ZR_MAX_MEDIA_HANDLES; i++) {
        if (g_media_slots[i].in_use && g_media_slots[i].ctx_addr == caddr &&
            g_media_slots[i].idx == idx && g_media_slots[i].gen == gen) {
            *out_handle = g_media_slots[i].raw_handle;
            if (out_is_stream) *out_is_stream = g_media_slots[i].is_stream;
            g_media_slots[i].in_use = 0u;
            g_media_slots[i].raw_handle = 0;
            g_media_slots[i].ctx_addr = 0;
            zr_mutex_unlock(&g_media_mu);
            return 1;
        }
    }
    zr_mutex_unlock(&g_media_mu);
    return 0;
}

int32_t zr_abi_media_drain_ctx(const uint8_t *ctx_ptr, uint32_t *out_is_stream, uint64_t *out_handle) {
    if (!ctx_ptr || !out_handle) return 0;
    *out_handle = 0;
    if (out_is_stream) *out_is_stream = 0;
    uint64_t caddr = (uint64_t)(uintptr_t)ctx_ptr;
    zr_mutex_lock(&g_media_mu);
    for (uint32_t i = 0; i < ZR_MAX_MEDIA_HANDLES; i++) {
        if (g_media_slots[i].in_use && g_media_slots[i].ctx_addr == caddr) {
            *out_handle = g_media_slots[i].raw_handle;
            if (out_is_stream) *out_is_stream = g_media_slots[i].is_stream;
            g_media_slots[i].in_use = 0u;
            g_media_slots[i].raw_handle = 0;
            g_media_slots[i].ctx_addr = 0;
            zr_mutex_unlock(&g_media_mu);
            return 1;
        }
    }
    zr_mutex_unlock(&g_media_mu);
    return 0;
}

int32_t zr_abi_zero(uint8_t *ptr, uint32_t byte_len) {
    if (!ptr && byte_len > 0) return 1;
    if (byte_len > 0) memset(ptr, 0, byte_len);
    return 0;
}

int32_t zr_abi_copy_in(const uint8_t *src, uint32_t len, uint8_t *dst, size_t dst_len) {
    if (len == 0) return 0;
    if (!src || !dst || len > dst_len) return 1;
    memcpy(dst, src, len);
    return 0;
}

int32_t zr_abi_copy_out(const uint8_t *src, size_t src_len, uint8_t *dst, uint32_t dst_cap) {
    if (src_len == 0) return 0;
    if (!src || !dst || src_len > dst_cap) return 1;
    memcpy(dst, src, src_len);
    return 0;
}

int32_t zr_abi_copy_in_u32(const uint8_t *src, uint32_t word_count, uint32_t *dst, size_t dst_words) {
    if (word_count == 0) return 0;
    if (!src || !dst || word_count > dst_words) return 1;
    memcpy(dst, src, (size_t)word_count * sizeof(uint32_t));
    return 0;
}

int32_t zr_abi_copy_out_f32(const float *src, size_t src_floats, uint8_t *dst, uint32_t dst_floats) {
    if (src_floats == 0) return 0;
    if (!src || !dst || src_floats > dst_floats) return 1;
    memcpy(dst, src, src_floats * sizeof(float));
    return 0;
}
#endif
