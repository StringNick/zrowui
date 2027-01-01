#define _GNU_SOURCE
#include "thread_shim.h"

#ifdef __wasm__

extern double host_clock_ms(void);

int32_t zrowui_shim_thread_spawn(
    uint64_t enter_fn,
    uint64_t entry_fn,
    uint64_t leave_fn,
    uint64_t ctx,
    uint64_t stack_bytes,
    uint64_t *out_handle
) {
    (void)enter_fn; (void)entry_fn; (void)leave_fn; (void)ctx; (void)stack_bytes;
    if (out_handle) *out_handle = 0u;
    return -1;
}

int32_t zrowui_shim_thread_join(uint64_t handle, uint64_t *out_ret) {
    (void)handle;
    if (out_ret) *out_ret = 0u;
    return -1;
}

int32_t zrowui_shim_thread_detach(uint64_t handle) { (void)handle; return -1; }
int32_t zrowui_shim_thread_is_main(void) { return 1; }
uint64_t zrowui_shim_thread_self_id(void) { return 1u; }
uint64_t zrowui_shim_monotonic_ns(void) {
    double ms = host_clock_ms();
    return ms > 0.0 ? (uint64_t)(ms * 1000000.0) : 0u;
}

uint64_t zrowui_shim_unfair_lock_create(void) { return 1u; }
void zrowui_shim_unfair_lock_destroy(uint64_t handle) { (void)handle; }
void zrowui_shim_unfair_lock_lock(uint64_t handle) { (void)handle; }
int32_t zrowui_shim_unfair_lock_trylock(uint64_t handle) { (void)handle; return 1; }
void zrowui_shim_unfair_lock_unlock(uint64_t handle) { (void)handle; }

uint64_t zrowui_shim_mutex_create(void) { return 1u; }
void zrowui_shim_mutex_destroy(uint64_t handle) { (void)handle; }
int32_t zrowui_shim_mutex_lock(uint64_t handle) { (void)handle; return 0; }
int32_t zrowui_shim_mutex_trylock(uint64_t handle) { (void)handle; return 0; }
int32_t zrowui_shim_mutex_unlock(uint64_t handle) { (void)handle; return 0; }

uint64_t zrowui_shim_cond_create(void) { return 1u; }
void zrowui_shim_cond_destroy(uint64_t handle) { (void)handle; }
int32_t zrowui_shim_cond_wait(uint64_t cond_handle, uint64_t mutex_handle) {
    (void)cond_handle; (void)mutex_handle; return 0;
}
int32_t zrowui_shim_cond_timedwait_ns(uint64_t cond_handle, uint64_t mutex_handle, uint64_t timeout_ns) {
    (void)cond_handle; (void)mutex_handle; (void)timeout_ns; return 0;
}
int32_t zrowui_shim_cond_signal(uint64_t cond_handle) { (void)cond_handle; return 0; }
int32_t zrowui_shim_cond_broadcast(uint64_t cond_handle) { (void)cond_handle; return 0; }

#else

#include <errno.h>
#include <stdlib.h>

typedef void (*zrowui_thread_hook_fn)(void);
typedef uint64_t (*zrowui_thread_entry_fn)(uint64_t ctx);

typedef struct ZrowuiThreadStart {
    zrowui_thread_hook_fn enter_fn;
    zrowui_thread_entry_fn entry_fn;
    zrowui_thread_hook_fn leave_fn;
    uint64_t ctx;
    uint64_t ret;
} ZrowuiThreadStart;

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>

typedef struct ZrowuiThreadHandle {
    HANDLE handle;
    DWORD tid;
    ZrowuiThreadStart start;
    volatile LONG state; /* 0 = running, 1 = exited, 2 = detached */
} ZrowuiThreadHandle;

static INIT_ONCE g_qpc_init_once = INIT_ONCE_STATIC_INIT;
static LARGE_INTEGER g_qpc_freq;
static INIT_ONCE g_main_tid_once = INIT_ONCE_STATIC_INIT;
static DWORD g_main_tid = 0;

static BOOL CALLBACK win_qpc_init(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    QueryPerformanceFrequency(&g_qpc_freq);
    return TRUE;
}

// Finds the process's earliest live thread without a loader constructor.
// Fails closed (returns 0) on snapshot or access errors so a worker is never cached as main.
static DWORD win_find_main_tid(void) {
    DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    DWORD best_tid = 0;
    ULONGLONG best_ct = ~0ull;
    int incomplete = 0;
    const DWORD need_size = (DWORD)(FIELD_OFFSET(THREADENTRY32, th32OwnerProcessID) + sizeof(te.th32OwnerProcessID));
    if (Thread32First(snap, &te)) {
        do {
            if (te.dwSize < need_size || te.th32OwnerProcessID != pid) {
                te.dwSize = sizeof(te);
                continue;
            }
            HANDLE th = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
            if (th == NULL) {
                if (GetLastError() != ERROR_INVALID_PARAMETER) {
                    incomplete = 1;
                    break;
                }
                te.dwSize = sizeof(te);
                continue;
            }
            FILETIME ct, et, kt, ut;
            if (GetThreadTimes(th, &ct, &et, &kt, &ut)) {
                ULONGLONG t = ((ULONGLONG)ct.dwHighDateTime << 32) | (ULONGLONG)ct.dwLowDateTime;
                if (best_tid == 0 || t < best_ct) {
                    best_ct = t;
                    best_tid = te.th32ThreadID;
                }
            } else {
                incomplete = 1;
                CloseHandle(th);
                break;
            }
            CloseHandle(th);
            te.dwSize = sizeof(te);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return incomplete ? 0 : best_tid;
}

static BOOL CALLBACK win_main_tid_init(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    DWORD tid = win_find_main_tid();
    if (tid == 0) {
        return FALSE;
    }
    g_main_tid = tid;
    return TRUE;
}

static DWORD WINAPI thread_trampoline(LPVOID arg) {
    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)arg;
    if (h->start.enter_fn != NULL) {
        h->start.enter_fn();
    }
    if (h->start.entry_fn != NULL) {
        h->start.ret = h->start.entry_fn(h->start.ctx);
    }
    if (h->start.leave_fn != NULL) {
        h->start.leave_fn();
    }
    if (InterlockedCompareExchange(&h->state, 1, 0) == 2) {
        free(h);
    }
    return 0;
}

int32_t zrowui_shim_thread_spawn(
    uint64_t enter_fn,
    uint64_t entry_fn,
    uint64_t leave_fn,
    uint64_t ctx,
    uint64_t stack_bytes,
    uint64_t *out_handle
) {
    if (out_handle == NULL || entry_fn == 0) {
        return -EINVAL;
    }
    *out_handle = 0;

    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)calloc(1, sizeof(ZrowuiThreadHandle));
    if (h == NULL) {
        return -ENOMEM;
    }
    h->start.enter_fn = (zrowui_thread_hook_fn)(uintptr_t)enter_fn;
    h->start.entry_fn = (zrowui_thread_entry_fn)(uintptr_t)entry_fn;
    h->start.leave_fn = (zrowui_thread_hook_fn)(uintptr_t)leave_fn;
    h->start.ctx = ctx;

    SIZE_T sz = 0;
    if (stack_bytes > 0) {
        size_t min_stack = 64u * 1024u;
        sz = (SIZE_T)((stack_bytes < min_stack) ? min_stack : (size_t)stack_bytes);
    }

    h->handle = CreateThread(NULL, sz, thread_trampoline, h, 0, &h->tid);
    if (h->handle == NULL) {
        DWORD err = GetLastError();
        free(h);
        return -(err != 0 ? (int32_t)err : EIO);
    }

    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

int32_t zrowui_shim_thread_join(uint64_t handle, uint64_t *out_ret) {
    if (handle == 0) {
        return -EINVAL;
    }
    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)(uintptr_t)handle;
    DWORD wr = WaitForSingleObject(h->handle, INFINITE);
    if (wr != WAIT_OBJECT_0) {
        DWORD err = GetLastError();
        return -(err != 0 ? (int32_t)err : EIO);
    }
    CloseHandle(h->handle);
    if (out_ret != NULL) {
        *out_ret = h->start.ret;
    }
    free(h);
    return 0;
}

int32_t zrowui_shim_thread_detach(uint64_t handle) {
    if (handle == 0) {
        return -EINVAL;
    }
    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)(uintptr_t)handle;
    CloseHandle(h->handle);
    h->handle = NULL;
    if (InterlockedCompareExchange(&h->state, 2, 0) == 1) {
        free(h);
    }
    return 0;
}

int32_t zrowui_shim_thread_is_main(void) {
    if (!InitOnceExecuteOnce(&g_main_tid_once, win_main_tid_init, NULL, NULL) || g_main_tid == 0) {
        return 0;
    }
    return (GetCurrentThreadId() == g_main_tid) ? 1 : 0;
}

uint64_t zrowui_shim_thread_self_id(void) {
    return (uint64_t)GetCurrentThreadId();
}

uint64_t zrowui_shim_monotonic_ns(void) {
    InitOnceExecuteOnce(&g_qpc_init_once, win_qpc_init, NULL, NULL);
    LARGE_INTEGER now;
    if (g_qpc_freq.QuadPart <= 0 || !QueryPerformanceCounter(&now)) {
        return 0;
    }
    uint64_t q = (uint64_t)now.QuadPart;
    uint64_t f = (uint64_t)g_qpc_freq.QuadPart;
    return (q / f) * 1000000000ull + ((q % f) * 1000000000ull) / f;
}

typedef struct ZrowuiUnfairLock {
    SRWLOCK lock;
} ZrowuiUnfairLock;

uint64_t zrowui_shim_unfair_lock_create(void) {
    ZrowuiUnfairLock *l = (ZrowuiUnfairLock *)calloc(1, sizeof(ZrowuiUnfairLock));
    if (l == NULL) {
        abort();
    }
    InitializeSRWLock(&l->lock);
    return (uint64_t)(uintptr_t)l;
}

void zrowui_shim_unfair_lock_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    free((ZrowuiUnfairLock *)(uintptr_t)handle);
}

void zrowui_shim_unfair_lock_lock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    AcquireSRWLockExclusive(&((ZrowuiUnfairLock *)(uintptr_t)handle)->lock);
}

int32_t zrowui_shim_unfair_lock_trylock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    return TryAcquireSRWLockExclusive(&((ZrowuiUnfairLock *)(uintptr_t)handle)->lock) ? 1 : 0;
}

void zrowui_shim_unfair_lock_unlock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    ReleaseSRWLockExclusive(&((ZrowuiUnfairLock *)(uintptr_t)handle)->lock);
}

uint64_t zrowui_shim_mutex_create(void) {
    SRWLOCK *m = (SRWLOCK *)calloc(1, sizeof(SRWLOCK));
    if (m == NULL) {
        abort();
    }
    InitializeSRWLock(m);
    return (uint64_t)(uintptr_t)m;
}

void zrowui_shim_mutex_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    free((SRWLOCK *)(uintptr_t)handle);
}

int32_t zrowui_shim_mutex_lock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    AcquireSRWLockExclusive((SRWLOCK *)(uintptr_t)handle);
    return 0;
}

int32_t zrowui_shim_mutex_trylock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    return TryAcquireSRWLockExclusive((SRWLOCK *)(uintptr_t)handle) ? 1 : 0;
}

int32_t zrowui_shim_mutex_unlock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    ReleaseSRWLockExclusive((SRWLOCK *)(uintptr_t)handle);
    return 0;
}

uint64_t zrowui_shim_cond_create(void) {
    CONDITION_VARIABLE *c = (CONDITION_VARIABLE *)calloc(1, sizeof(CONDITION_VARIABLE));
    if (c == NULL) {
        abort();
    }
    InitializeConditionVariable(c);
    return (uint64_t)(uintptr_t)c;
}

void zrowui_shim_cond_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    free((CONDITION_VARIABLE *)(uintptr_t)handle);
}

int32_t zrowui_shim_cond_wait(uint64_t cond_handle, uint64_t mutex_handle) {
    if (cond_handle == 0 || mutex_handle == 0) {
        return -EINVAL;
    }
    if (!SleepConditionVariableSRW(
            (CONDITION_VARIABLE *)(uintptr_t)cond_handle,
            (SRWLOCK *)(uintptr_t)mutex_handle,
            INFINITE,
            0)) {
        DWORD err = GetLastError();
        return -(err != 0 ? (int32_t)err : EIO);
    }
    return 0;
}

int32_t zrowui_shim_cond_timedwait_ns(uint64_t cond_handle, uint64_t mutex_handle, uint64_t timeout_ns) {
    if (cond_handle == 0 || mutex_handle == 0) {
        return -EINVAL;
    }
    uint64_t ms64 = (timeout_ns == 0u) ? 0u : (timeout_ns + 999999ull) / 1000000ull;
    DWORD ms = (ms64 >= (uint64_t)INFINITE) ? (INFINITE - 1u) : (DWORD)ms64;
    if (!SleepConditionVariableSRW(
            (CONDITION_VARIABLE *)(uintptr_t)cond_handle,
            (SRWLOCK *)(uintptr_t)mutex_handle,
            ms,
            0)) {
        DWORD err = GetLastError();
        if (err == ERROR_TIMEOUT) {
            return 1;
        }
        return -(err != 0 ? (int32_t)err : EIO);
    }
    return 0;
}

int32_t zrowui_shim_cond_signal(uint64_t cond_handle) {
    if (cond_handle == 0) {
        return -EINVAL;
    }
    WakeConditionVariable((CONDITION_VARIABLE *)(uintptr_t)cond_handle);
    return 0;
}

int32_t zrowui_shim_cond_broadcast(uint64_t cond_handle) {
    if (cond_handle == 0) {
        return -EINVAL;
    }
    WakeAllConditionVariable((CONDITION_VARIABLE *)(uintptr_t)cond_handle);
    return 0;
}

#else

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <os/lock.h>
#else
#include <sys/syscall.h>
#endif

typedef struct ZrowuiThreadHandle {
    pthread_t tid;
    ZrowuiThreadStart start;
    _Atomic int state; /* 0 = running, 1 = exited, 2 = detached */
} ZrowuiThreadHandle;

static void *thread_trampoline(void *arg) {
    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)arg;
    if (h->start.enter_fn != NULL) {
        h->start.enter_fn();
    }
    if (h->start.entry_fn != NULL) {
        h->start.ret = h->start.entry_fn(h->start.ctx);
    }
    if (h->start.leave_fn != NULL) {
        h->start.leave_fn();
    }
    int expected = 0;
    if (!atomic_compare_exchange_strong_explicit(
            &h->state, &expected, 1, memory_order_acq_rel, memory_order_acquire) &&
        expected == 2) {
        free(h);
    }
    return NULL;
}

int32_t zrowui_shim_thread_spawn(
    uint64_t enter_fn,
    uint64_t entry_fn,
    uint64_t leave_fn,
    uint64_t ctx,
    uint64_t stack_bytes,
    uint64_t *out_handle
) {
    if (out_handle == NULL || entry_fn == 0) {
        return -EINVAL;
    }
    *out_handle = 0;

    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)calloc(1, sizeof(ZrowuiThreadHandle));
    if (h == NULL) {
        return -ENOMEM;
    }
    h->start.enter_fn = (zrowui_thread_hook_fn)(uintptr_t)enter_fn;
    h->start.entry_fn = (zrowui_thread_entry_fn)(uintptr_t)entry_fn;
    h->start.leave_fn = (zrowui_thread_hook_fn)(uintptr_t)leave_fn;
    h->start.ctx = ctx;
    atomic_init(&h->state, 0);

    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (rc != 0) {
        free(h);
        return -rc;
    }
    if (stack_bytes > 0) {
        size_t min_stack = 64u * 1024u;
        size_t sz = (stack_bytes < min_stack) ? min_stack : (size_t)stack_bytes;
        rc = pthread_attr_setstacksize(&attr, sz);
        if (rc != 0) {
            pthread_attr_destroy(&attr);
            free(h);
            return -rc;
        }
    }

    rc = pthread_create(&h->tid, &attr, thread_trampoline, h);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(h);
        return -rc;
    }

    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

int32_t zrowui_shim_thread_join(uint64_t handle, uint64_t *out_ret) {
    if (handle == 0) {
        return -EINVAL;
    }
    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)(uintptr_t)handle;
    int rc = pthread_join(h->tid, NULL);
    if (rc != 0) {
        return -rc;
    }
    if (out_ret != NULL) {
        *out_ret = h->start.ret;
    }
    free(h);
    return 0;
}

int32_t zrowui_shim_thread_detach(uint64_t handle) {
    if (handle == 0) {
        return -EINVAL;
    }
    ZrowuiThreadHandle *h = (ZrowuiThreadHandle *)(uintptr_t)handle;
    pthread_t tid = h->tid;
    int rc = pthread_detach(tid);
    if (rc != 0) {
        return -rc;
    }
    int expected = 0;
    if (!atomic_compare_exchange_strong_explicit(
            &h->state, &expected, 2, memory_order_acq_rel, memory_order_acquire) &&
        expected == 1) {
        free(h);
    }
    return 0;
}

int32_t zrowui_shim_thread_is_main(void) {
#ifdef __APPLE__
    return pthread_main_np() ? 1 : 0;
#elif defined(__linux__)
    return ((pid_t)syscall(SYS_gettid) == getpid()) ? 1 : 0;
#else
    return 0;
#endif
}

uint64_t zrowui_shim_thread_self_id(void) {
#ifdef __APPLE__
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

uint64_t zrowui_shim_monotonic_ns(void) {
#ifdef __APPLE__
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

typedef struct ZrowuiUnfairLock {
#ifdef __APPLE__
    os_unfair_lock lock;
#else
    pthread_mutex_t lock;
#endif
} ZrowuiUnfairLock;

uint64_t zrowui_shim_unfair_lock_create(void) {
    ZrowuiUnfairLock *l = (ZrowuiUnfairLock *)calloc(1, sizeof(ZrowuiUnfairLock));
    if (l == NULL) {
        abort();
    }
#ifdef __APPLE__
    l->lock = OS_UNFAIR_LOCK_INIT;
#else
    if (pthread_mutex_init(&l->lock, NULL) != 0) {
        free(l);
        abort();
    }
#endif
    return (uint64_t)(uintptr_t)l;
}

void zrowui_shim_unfair_lock_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    ZrowuiUnfairLock *l = (ZrowuiUnfairLock *)(uintptr_t)handle;
#ifndef __APPLE__
    pthread_mutex_destroy(&l->lock);
#endif
    free(l);
}

void zrowui_shim_unfair_lock_lock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    ZrowuiUnfairLock *l = (ZrowuiUnfairLock *)(uintptr_t)handle;
#ifdef __APPLE__
    os_unfair_lock_lock(&l->lock);
#else
    pthread_mutex_lock(&l->lock);
#endif
}

int32_t zrowui_shim_unfair_lock_trylock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    ZrowuiUnfairLock *l = (ZrowuiUnfairLock *)(uintptr_t)handle;
#ifdef __APPLE__
    return os_unfair_lock_trylock(&l->lock) ? 1 : 0;
#else
    return (pthread_mutex_trylock(&l->lock) == 0) ? 1 : 0;
#endif
}

void zrowui_shim_unfair_lock_unlock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    ZrowuiUnfairLock *l = (ZrowuiUnfairLock *)(uintptr_t)handle;
#ifdef __APPLE__
    os_unfair_lock_unlock(&l->lock);
#else
    pthread_mutex_unlock(&l->lock);
#endif
}

uint64_t zrowui_shim_mutex_create(void) {
    pthread_mutex_t *m = (pthread_mutex_t *)calloc(1, sizeof(pthread_mutex_t));
    if (m == NULL) {
        abort();
    }
    if (pthread_mutex_init(m, NULL) != 0) {
        free(m);
        abort();
    }
    return (uint64_t)(uintptr_t)m;
}

void zrowui_shim_mutex_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    pthread_mutex_t *m = (pthread_mutex_t *)(uintptr_t)handle;
    pthread_mutex_destroy(m);
    free(m);
}

int32_t zrowui_shim_mutex_lock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    return -pthread_mutex_lock((pthread_mutex_t *)(uintptr_t)handle);
}

int32_t zrowui_shim_mutex_trylock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    int rc = pthread_mutex_trylock((pthread_mutex_t *)(uintptr_t)handle);
    if (rc == 0) {
        return 1;
    }
    if (rc == EBUSY) {
        return 0;
    }
    return -rc;
}

int32_t zrowui_shim_mutex_unlock(uint64_t handle) {
    if (handle == 0) {
        abort();
    }
    return -pthread_mutex_unlock((pthread_mutex_t *)(uintptr_t)handle);
}

uint64_t zrowui_shim_cond_create(void) {
    pthread_cond_t *c = (pthread_cond_t *)calloc(1, sizeof(pthread_cond_t));
    if (c == NULL) {
        abort();
    }
#ifdef __APPLE__
    if (pthread_cond_init(c, NULL) != 0) {
        free(c);
        abort();
    }
#else
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) {
        free(c);
        abort();
    }
    if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) != 0) {
        pthread_condattr_destroy(&attr);
        free(c);
        abort();
    }
    int rc = pthread_cond_init(c, &attr);
    pthread_condattr_destroy(&attr);
    if (rc != 0) {
        free(c);
        abort();
    }
#endif
    return (uint64_t)(uintptr_t)c;
}

void zrowui_shim_cond_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    pthread_cond_t *c = (pthread_cond_t *)(uintptr_t)handle;
    pthread_cond_destroy(c);
    free(c);
}

int32_t zrowui_shim_cond_wait(uint64_t cond_handle, uint64_t mutex_handle) {
    if (cond_handle == 0 || mutex_handle == 0) {
        return -EINVAL;
    }
    return -pthread_cond_wait(
        (pthread_cond_t *)(uintptr_t)cond_handle,
        (pthread_mutex_t *)(uintptr_t)mutex_handle
    );
}

int32_t zrowui_shim_cond_timedwait_ns(uint64_t cond_handle, uint64_t mutex_handle, uint64_t timeout_ns) {
    if (cond_handle == 0 || mutex_handle == 0) {
        return -EINVAL;
    }
#ifdef __APPLE__
    uint64_t max_sec = 1000000000ull;
    uint64_t sec = timeout_ns / 1000000000ull;
    uint64_t nsec = timeout_ns % 1000000000ull;
    struct timespec ts;
    if (sec >= max_sec) {
        ts.tv_sec = (time_t)max_sec;
        ts.tv_nsec = 0;
    } else {
        ts.tv_sec = (time_t)sec;
        ts.tv_nsec = (long)nsec;
    }
    int rc = pthread_cond_timedwait_relative_np(
        (pthread_cond_t *)(uintptr_t)cond_handle,
        (pthread_mutex_t *)(uintptr_t)mutex_handle,
        &ts
    );
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return -errno;
    }
    uint64_t add_sec = timeout_ns / 1000000000ull;
    uint64_t nsec = (uint64_t)ts.tv_nsec + (timeout_ns % 1000000000ull);
    if (nsec >= 1000000000ull) {
        nsec -= 1000000000ull;
        if (add_sec < UINT64_MAX) {
            add_sec += 1ull;
        }
    }
    int64_t cur_sec = (int64_t)ts.tv_sec;
    int64_t max_sec = (sizeof(time_t) <= 4) ? (int64_t)INT32_MAX : (int64_t)INT64_MAX;
    uint64_t room = (cur_sec >= 0 && cur_sec < max_sec) ? (uint64_t)(max_sec - cur_sec) : 0u;
    if (add_sec > room) {
        ts.tv_sec = (time_t)max_sec;
        ts.tv_nsec = 999999999l;
    } else {
        ts.tv_sec = (time_t)(cur_sec + (int64_t)add_sec);
        ts.tv_nsec = (long)nsec;
    }
    int rc = pthread_cond_timedwait(
        (pthread_cond_t *)(uintptr_t)cond_handle,
        (pthread_mutex_t *)(uintptr_t)mutex_handle,
        &ts
    );
#endif
    if (rc == ETIMEDOUT) {
        return 1;
    }
    return -rc;
}

int32_t zrowui_shim_cond_signal(uint64_t cond_handle) {
    if (cond_handle == 0) {
        return -EINVAL;
    }
    return -pthread_cond_signal((pthread_cond_t *)(uintptr_t)cond_handle);
}

int32_t zrowui_shim_cond_broadcast(uint64_t cond_handle) {
    if (cond_handle == 0) {
        return -EINVAL;
    }
    return -pthread_cond_broadcast((pthread_cond_t *)(uintptr_t)cond_handle);
}

#endif
#endif

#ifndef __wasm__
#include <stdio.h>
#endif
#if defined(__APPLE__)
#include <os/log.h>
#endif

void zrowui_shim_log(const uint8_t *text, size_t len) {
#ifndef __wasm__
    fprintf(stderr, "zrowui: %.*s\n", (int)len, (const char *)text);
#else
    (void)text; (void)len;
#endif
#if defined(__APPLE__)
    os_log_error(OS_LOG_DEFAULT, "zrowui: %{public}.*s", (int)len, (const char *)text);
#endif
}
