#ifndef __wasm__
#define _GNU_SOURCE
#include "ext_trampoline.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <sys/syscall.h>
#endif

/* ---- ABI 1.5 C definitions (exact byte layout matching zrowui_ext.h) ---- */

typedef struct zt_table_prefix {
    uint32_t size;
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t flags;
    uint32_t reserved;
} zt_table_prefix;

typedef struct zt_bytes {
    const uint8_t *ptr;
    uint32_t len;
    uint32_t reserved;
} zt_bytes;

typedef struct zt_ctx {
    uint64_t identity;
    uint32_t generation;
    uint32_t slot;
} zt_ctx;

typedef struct zt_wake_token {
    uint32_t slot;
    uint32_t generation;
} zt_wake_token;

typedef struct zt_io_token {
    uint32_t index;
    uint32_t generation;
} zt_io_token;

typedef struct zt_node {
    uint32_t index;
    uint32_t generation;
} zt_node;

typedef struct zt_attachment {
    uint64_t context;
    uint32_t registration_generation;
    uint32_t slot;
    uint32_t generation;
    uint32_t reserved;
} zt_attachment;

typedef struct zt_attachment_info {
    zt_attachment token;
    zt_node node;
    uint64_t view;
} zt_attachment_info;

typedef struct zt_scope {
    uint64_t context;
    uint32_t generation;
    uint32_t phase;
    uint64_t serial;
    zt_attachment token;
    uint32_t slot;
    uint32_t reserved;
} zt_scope;

typedef struct zt_layout {
    uint32_t index;
    uint32_t generation;
} zt_layout;

typedef struct zt_point {
    float x;
    float y;
} zt_point;

typedef struct zt_rect {
    float x;
    float y;
    float w;
    float h;
} zt_rect;

typedef struct zt_rgba {
    uint8_t v[4];
} zt_rgba;

typedef struct zt_cost {
    uint32_t commands;
    uint32_t bytes;
} zt_cost;

typedef struct zt_paint_budget {
    uint32_t commands_left;
    uint32_t bytes_left;
} zt_paint_budget;

typedef struct zt_viewport {
    uint64_t window;
    zt_point size;
    zt_rect visible;
    float scale;
    uint32_t reserved;
    uint64_t geometry_generation;
} zt_viewport;

typedef struct zt_peer {
    uint32_t status;
    uint32_t reserved;
    zt_point origin;
    zt_point offset;
    zt_point size;
    uint64_t geometry_generation;
} zt_peer;

typedef struct zt_cell_grid {
    uint32_t advance;
    uint32_t height;
    uint32_t baseline;
} zt_cell_grid;

typedef struct zt_position {
    uint32_t utf16;
    uint8_t affinity;
    uint8_t reserved0;
    uint16_t reserved1;
} zt_position;

typedef struct zt_create_info {
    uint32_t size;
    uint32_t reserved;
    zt_ctx ctx;
    zt_wake_token wake;
} zt_create_info;

typedef struct zt_reply {
    uint8_t *bytes;
    uint32_t cap;
    uint32_t len;
    uint32_t kind;
    uint32_t refusal;
} zt_reply;

typedef struct zt_text_query {
    uint32_t size;
    uint32_t max_lines;
    uint32_t max_line_bytes;
    uint32_t max_bytes;
} zt_text_query;

typedef struct zt_text_sink {
    void *user;
    int32_t (*line)(void *user, const uint8_t *bytes, uint32_t len);
    int32_t (*cursor)(void *user, uint32_t line, uint32_t column);
    int32_t (*secret)(void *user);
} zt_text_sink;

typedef struct zt_input_reply {
    uint32_t route;
    uint8_t redraw;
    uint8_t accepted;
    uint8_t composing;
    uint8_t reserved0;
    uint32_t text_route;
    uint32_t presence;
    uint32_t range_loc;
    uint32_t range_len;
    zt_rect rect;
    uint32_t index;
    uint32_t bytes;
} zt_input_reply;

typedef struct zt_host_api zt_host_api;

typedef struct zt_module {
    zt_table_prefix prefix;
    uint16_t min_host_minor;
    uint16_t reserved0;
    uint32_t request_protocol_version;
    uint64_t extension_id;
    zt_bytes ns;
    uint32_t max_watches;
    uint32_t reserved1;
    int32_t (*create)(const zt_host_api *host, const zt_create_info *info, void **out_state);
    void (*quiesce)(void *state);
    int32_t (*release)(void *state);
    void (*tick)(void *state, uint32_t budget);
    void (*request)(void *state, uint64_t operation, const uint8_t *payload, uint32_t len, zt_reply *reply);
    void (*io_ready)(void *state, zt_io_token token, uint32_t kind);
    int32_t (*attachment_prepare)(void *state, const zt_scope *scope);
    int32_t (*attachment_paint)(void *state, const zt_scope *scope);
    int32_t (*attachment_input)(void *state, const zt_scope *scope, const void *event, zt_input_reply *reply);
    void (*detached)(void *state, const zt_attachment_info *info);
    void (*on_wake)(void *state);
    int32_t (*attachment_text)(void *state, const zt_scope *scope, const zt_text_query *query, const zt_text_sink *sink);
} zt_module;

struct zt_host_api {
    zt_table_prefix prefix;
    int32_t (*validate)(zt_ctx ctx);
    int32_t (*clock_ns)(zt_ctx ctx, uint64_t *out);
    int32_t (*submit_command)(zt_ctx ctx, uint32_t id);
    int32_t (*mark_resource_changed)(zt_ctx ctx, uint64_t resource, uint32_t reasons);
    int32_t (*op_begin)(zt_ctx ctx, uint64_t operation);
    int32_t (*op_progress)(zt_ctx ctx, uint64_t operation, const uint8_t *bytes, uint32_t len);
    int32_t (*op_finish)(zt_ctx ctx, uint64_t operation, uint32_t kind, uint32_t refusal, const uint8_t *bytes, uint32_t len);
    int32_t (*wake)(zt_wake_token token);
    int32_t (*watch_read)(zt_ctx ctx, int32_t fd, zt_io_token *out);
    int32_t (*watch_write)(zt_ctx ctx, int32_t fd, zt_io_token *out);
    int32_t (*watch_exit)(zt_ctx ctx, int32_t pid, zt_io_token *out);
    int32_t (*io_arm)(zt_ctx ctx, zt_io_token token);
    int32_t (*io_cancel)(zt_ctx ctx, zt_io_token token);
    int32_t (*attach)(zt_ctx ctx, zt_node node, uint64_t view, zt_attachment *out);
    int32_t (*detach)(zt_ctx ctx, zt_attachment token);
    int32_t (*validate_attachment)(zt_ctx ctx, zt_attachment token, zt_attachment_info *out);
    int32_t (*invalidate_attachment)(zt_ctx ctx, zt_attachment token);
    int32_t (*mark_attachment_changed)(zt_ctx ctx, zt_attachment token, uint32_t reasons);
    int32_t (*with_attachment)(zt_ctx ctx, zt_attachment token, void *user, void (*cb)(void *user, const zt_scope *scope));
    int32_t (*scope_info)(const zt_scope *scope, zt_attachment_info *out);
    int32_t (*scope_viewport)(const zt_scope *scope, zt_viewport *out);
    int32_t (*scope_invalidate)(const zt_scope *scope);
    int32_t (*scope_invalidate_attachment)(const zt_scope *scope, zt_attachment target);
    int32_t (*clipboard_read)(const zt_scope *scope, uint32_t limit, const uint8_t **out, uint32_t *len);
    int32_t (*clipboard_write)(const zt_scope *scope, const uint8_t *bytes, uint32_t len);
    int32_t (*end_composition)(const zt_scope *scope);
    int32_t (*mark_changed)(const zt_scope *scope, uint32_t reasons);
    int32_t (*claim_tab)(const zt_scope *scope, uint8_t claimed);
    int32_t (*set_pointer_cursor)(const zt_scope *scope, uint32_t cursor);
    int32_t (*peer)(const zt_scope *scope, zt_node target, zt_peer *out);
    int32_t (*cell_metrics)(const zt_scope *scope, const void *font, void *out);
    int32_t (*declare_paint_need)(const zt_scope *scope, zt_cost need);
    int32_t (*declare_raster_reserve)(const zt_scope *scope, uint32_t bytes);
    int32_t (*paint_budget)(const zt_scope *scope, zt_paint_budget *out);
    int32_t (*retain_previous)(const zt_scope *scope);
    int32_t (*fill_rect)(const zt_scope *scope, zt_rect rect, zt_rgba color);
    int32_t (*fill_rects)(const zt_scope *scope, const void *fills);
    int32_t (*draw_cells)(const zt_scope *scope, zt_point origin, zt_cell_grid grid, const void *fonts, const void *cells, uint32_t count);
    int32_t (*draw_path)(const zt_scope *scope, zt_point origin, uint32_t mode, uint32_t rule, const void *stroke, const void *ops, uint32_t count, zt_rgba color);
    int32_t (*layout_create)(zt_ctx ctx, const void *limits, zt_layout *out);
    int32_t (*layout_destroy)(zt_ctx ctx, zt_layout layout);
    int32_t (*shape)(const zt_scope *scope, zt_layout layout, const void *shape);
    int32_t (*scope_validate_layout)(const zt_scope *scope, zt_layout layout);
    int32_t (*draw_layout)(const zt_scope *scope, zt_layout layout, zt_point origin, zt_rgba color, const void *runs, uint32_t count);
    int32_t (*layout_view)(zt_ctx ctx, zt_layout layout, void *out);
    int32_t (*estimate_layout_draw)(const zt_scope *scope, zt_layout layout, zt_point origin, zt_rgba color, const void *runs, uint32_t count, zt_cost *out);
    int32_t (*layout_line_at_y)(zt_ctx ctx, zt_layout layout, float y, uint32_t *out);
    int32_t (*layout_caret_rect)(zt_ctx ctx, zt_layout layout, zt_position position, zt_rect *out);
    int32_t (*layout_hit)(zt_ctx ctx, zt_layout layout, zt_point point, zt_position *out);
    int32_t (*layout_move_visual)(zt_ctx ctx, zt_layout layout, zt_position position, uint32_t direction, zt_position *out, uint8_t *present);
    int32_t (*layout_move_line)(zt_ctx ctx, zt_layout layout, zt_position position, float goal_x, uint32_t vertical, zt_position *out, uint8_t *present);
    int32_t (*layout_selection_rects)(zt_ctx ctx, zt_layout layout, uint32_t start16, uint32_t end16, zt_rect *out, uint32_t cap, uint32_t *out_len);
    int32_t (*layout_validate_color_runs)(zt_ctx ctx, zt_layout layout, const void *runs, uint32_t count);
    int32_t (*layout_owned_bytes)(zt_ctx ctx, zt_layout layout, uint64_t *out);
    int32_t (*draw_layouts)(const zt_scope *scope, const void *items, uint32_t count, uint32_t *out_drawn);
    int32_t (*scope_validate_layouts)(const zt_scope *scope, const zt_layout *layouts, uint32_t count, uint32_t *out_index);
    int32_t (*scope_layout_epoch)(const zt_scope *scope, uint64_t *out);
    int32_t (*scope_validate_layouts_epoch)(const zt_scope *scope, const zt_layout *layouts, uint32_t count, uint32_t *out_index, uint64_t *out_epoch);
    int32_t (*attach_with_options)(zt_ctx ctx, zt_node node, uint64_t view, uint8_t capture_tab, zt_attachment *out);
    int32_t (*declare_paint_stable)(const zt_scope *scope, uint8_t stable);
};

_Static_assert(sizeof(zt_table_prefix) == 16u, "prefix size");
_Static_assert(sizeof(zt_create_info) == 32u, "create_info size");
_Static_assert(sizeof(zt_scope) == 56u, "scope size");
_Static_assert(sizeof(zt_reply) == 24u, "reply size");
_Static_assert(sizeof(zt_attachment_info) == 40u, "attachment_info size");
_Static_assert(sizeof(zt_text_query) == 16u, "text_query size");
_Static_assert(sizeof(zt_text_sink) == 32u, "text_sink size");
_Static_assert(sizeof(zt_input_reply) == 48u, "input_reply size");
_Static_assert(sizeof(zt_module) == 152u, "module size");
_Static_assert(offsetof(zt_module, attachment_text) == 144u, "attachment_text offset");
_Static_assert(sizeof(zt_host_api) == 496u, "host_api size");
_Static_assert(offsetof(zt_host_api, wake) == 72u, "wake offset");
_Static_assert(offsetof(zt_host_api, attach_with_options) == 480u, "attach_with_options offset");
_Static_assert(offsetof(zt_host_api, declare_paint_stable) == 488u, "declare_paint_stable offset");

int32_t zrowui_ext_tramp_verify_abi_layout(void) {
    if (sizeof(zt_module) != 152u || sizeof(zt_host_api) != 496u || sizeof(zt_scope) != 56u) {
        return -1;
    }
    if (offsetof(zt_module, create) != 56u || offsetof(zt_module, attachment_text) != 144u) {
        return -2;
    }
    if (offsetof(zt_host_api, validate) != 16u || offsetof(zt_host_api, declare_paint_stable) != 488u) {
        return -3;
    }
    return 0;
}

/* ---- Thread identity matching zrowui_ffi_shims/c/thread_shim.c ---- */

static uint64_t current_tid(void) {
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

/* ---- Lock-free C11 atomic wake & owner-resolution table ---- */

typedef void (*zt_notify_fn)(uint64_t ctx);

typedef struct zt_wake_entry {
    _Atomic uint32_t generation;
    _Atomic uint32_t pending;
    _Atomic uint32_t in_flight;
    _Atomic uint64_t owner;
    _Atomic uint64_t identity;
    _Atomic uint64_t target;
    _Atomic uint64_t notify_fn;
    _Atomic uint64_t notify_ctx;
    _Atomic uint64_t dispatch_fn;
    _Atomic uint64_t dispatch_user;
    _Atomic uint64_t notifies;
} zt_wake_entry;

static zt_wake_entry g_wake_entries[ZROWUI_EXT_TRAMP_WAKE_CAP];
static _Atomic uint64_t g_next_ext_identity = 1u;

uint64_t zrowui_ext_tramp_next_identity(void) {
    uint64_t id = atomic_fetch_add_explicit(&g_next_ext_identity, 1u, memory_order_relaxed);
    if (id == 0u) {
        id = atomic_fetch_add_explicit(&g_next_ext_identity, 1u, memory_order_relaxed);
    }
    return id;
}
#ifdef _WIN32
static SRWLOCK g_wake_alloc_mu = SRWLOCK_INIT;
static void wake_lock(void) { AcquireSRWLockExclusive(&g_wake_alloc_mu); }
static void wake_unlock(void) { ReleaseSRWLockExclusive(&g_wake_alloc_mu); }
#else
static pthread_mutex_t g_wake_alloc_mu = PTHREAD_MUTEX_INITIALIZER;
static void wake_lock(void) { pthread_mutex_lock(&g_wake_alloc_mu); }
static void wake_unlock(void) { pthread_mutex_unlock(&g_wake_alloc_mu); }
#endif

int32_t zrowui_ext_tramp_wake_alloc(
    uint64_t identity,
    uint64_t target,
    uint64_t notify_fn,
    uint64_t notify_ctx,
    uint32_t *out_slot,
    uint32_t *out_gen
) {
    if (out_slot == NULL || out_gen == NULL || identity == 0u) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    *out_slot = 0u;
    *out_gen = 0u;
    uint64_t owner = current_tid();
    wake_lock();
    for (uint32_t i = 0u; i < ZROWUI_EXT_TRAMP_WAKE_CAP; ++i) {
        zt_wake_entry *e = &g_wake_entries[i];
        uint32_t g = atomic_load_explicit(&e->generation, memory_order_acquire);
        if ((g & 1u) != 0u) {
            continue;
        }
        if (g >= UINT32_MAX - 1u) {
            continue;
        }
        atomic_store_explicit(&e->pending, 0u, memory_order_release);
        atomic_store_explicit(&e->in_flight, 0u, memory_order_release);
        atomic_store_explicit(&e->owner, owner, memory_order_release);
        atomic_store_explicit(&e->identity, identity, memory_order_release);
        atomic_store_explicit(&e->target, target, memory_order_release);
        atomic_store_explicit(&e->notify_fn, notify_fn, memory_order_release);
        atomic_store_explicit(&e->notify_ctx, notify_ctx, memory_order_release);
        atomic_store_explicit(&e->dispatch_fn, 0u, memory_order_release);
        atomic_store_explicit(&e->dispatch_user, 0u, memory_order_release);
        atomic_store_explicit(&e->notifies, 0u, memory_order_release);
        atomic_store_explicit(&e->generation, g + 1u, memory_order_seq_cst);
        wake_unlock();
        *out_slot = i;
        *out_gen = g + 1u;
        return ZROWUI_EXT_TRAMP_E_OK;
    }
    wake_unlock();
    return ZROWUI_EXT_TRAMP_E_LIMIT;
}

void zrowui_ext_tramp_wake_release(uint32_t slot, uint32_t generation) {
    if (slot >= ZROWUI_EXT_TRAMP_WAKE_CAP) {
        return;
    }
    wake_lock();
    zt_wake_entry *e = &g_wake_entries[slot];
    if (atomic_load_explicit(&e->generation, memory_order_acquire) == generation && (generation & 1u) != 0u) {
        /* Flip generation to even with seq_cst before checking in_flight (Dekker pair with wake_signal). */
        atomic_store_explicit(&e->generation, generation + 1u, memory_order_seq_cst);
        while (atomic_load_explicit(&e->in_flight, memory_order_seq_cst) != 0u) {
#ifdef _WIN32
            SwitchToThread();
#else
            sched_yield();
#endif
        }
        atomic_store_explicit(&e->target, 0u, memory_order_release);
        atomic_store_explicit(&e->identity, 0u, memory_order_release);
        atomic_store_explicit(&e->owner, 0u, memory_order_release);
        atomic_store_explicit(&e->pending, 0u, memory_order_release);
        atomic_store_explicit(&e->notify_fn, 0u, memory_order_release);
        atomic_store_explicit(&e->notify_ctx, 0u, memory_order_release);
        atomic_store_explicit(&e->dispatch_fn, 0u, memory_order_release);
        atomic_store_explicit(&e->dispatch_user, 0u, memory_order_release);
    }
    wake_unlock();
}

static int wake_mark(zt_wake_entry *e, uint32_t generation) {
    uint32_t current = atomic_load_explicit(&e->pending, memory_order_acquire);
    for (;;) {
        uint32_t live = atomic_load_explicit(&e->generation, memory_order_acquire);
        if (current == generation) {
            return live == generation;
        }
        if (current != 0u && current == live) {
            return 0;
        }
        if (atomic_compare_exchange_weak_explicit(
                &e->pending, &current, generation, memory_order_acq_rel, memory_order_acquire)) {
            return live == generation;
        }
    }
}

int32_t zrowui_ext_tramp_wake_test_mark(uint32_t slot, uint32_t generation) {
    if (slot >= ZROWUI_EXT_TRAMP_WAKE_CAP) {
        return 0;
    }
    return wake_mark(&g_wake_entries[slot], generation) ? 1 : 0;
}

int32_t zrowui_ext_tramp_wake_signal(uint32_t slot, uint32_t generation) {
    if (slot >= ZROWUI_EXT_TRAMP_WAKE_CAP) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    zt_wake_entry *e = &g_wake_entries[slot];
    if ((generation & 1u) == 0u || atomic_load_explicit(&e->generation, memory_order_acquire) != generation) {
        return ZROWUI_EXT_TRAMP_E_SHUTDOWN;
    }
    /* Pin this slot against concurrent wake_release + wake_alloc reuse while reading/invoking (notify_fn, notify_ctx). */
    atomic_fetch_add_explicit(&e->in_flight, 1u, memory_order_seq_cst);
    if (atomic_load_explicit(&e->generation, memory_order_seq_cst) != generation) {
        atomic_fetch_sub_explicit(&e->in_flight, 1u, memory_order_release);
        return ZROWUI_EXT_TRAMP_E_SHUTDOWN;
    }
    if (!wake_mark(e, generation)) {
        atomic_fetch_sub_explicit(&e->in_flight, 1u, memory_order_release);
        return ZROWUI_EXT_TRAMP_E_SHUTDOWN;
    }
    atomic_fetch_add_explicit(&e->notifies, 1u, memory_order_relaxed);
    uint64_t fn_addr = atomic_load_explicit(&e->notify_fn, memory_order_acquire);
    uint64_t ctx = atomic_load_explicit(&e->notify_ctx, memory_order_acquire);
    if (fn_addr != 0u) {
        zt_notify_fn fn = (zt_notify_fn)(uintptr_t)fn_addr;
        fn(ctx);
    }
    atomic_fetch_sub_explicit(&e->in_flight, 1u, memory_order_release);
    return ZROWUI_EXT_TRAMP_E_OK;
}

int32_t zrowui_ext_tramp_wake_take(uint32_t slot, uint32_t generation) {
    if (slot >= ZROWUI_EXT_TRAMP_WAKE_CAP) {
        return 0;
    }
    zt_wake_entry *e = &g_wake_entries[slot];
    if (atomic_load_explicit(&e->generation, memory_order_acquire) != generation) {
        return 0;
    }
    return atomic_exchange_explicit(&e->pending, 0u, memory_order_acq_rel) == generation ? 1 : 0;
}

int32_t zrowui_ext_tramp_wake_resolve(
    uint32_t slot,
    uint64_t identity,
    uint64_t *out_target,
    uint32_t *out_owned_elsewhere
) {
    if (out_target != NULL) {
        *out_target = 0u;
    }
    if (out_owned_elsewhere != NULL) {
        *out_owned_elsewhere = 0u;
    }
    if (slot >= ZROWUI_EXT_TRAMP_WAKE_CAP || identity == 0u) {
        return ZROWUI_EXT_TRAMP_E_STALE;
    }
    zt_wake_entry *e = &g_wake_entries[slot];
    if ((atomic_load_explicit(&e->generation, memory_order_acquire) & 1u) == 0u) {
        return ZROWUI_EXT_TRAMP_E_STALE;
    }
    if (atomic_load_explicit(&e->identity, memory_order_acquire) != identity) {
        return ZROWUI_EXT_TRAMP_E_STALE;
    }
    if (atomic_load_explicit(&e->owner, memory_order_acquire) != current_tid()) {
        if (out_owned_elsewhere != NULL) {
            *out_owned_elsewhere = 1u;
        }
        return ZROWUI_EXT_TRAMP_E_BUSY;
    }
    uint64_t target = atomic_load_explicit(&e->target, memory_order_acquire);
    if (out_target != NULL) {
        *out_target = target;
    }
    return ZROWUI_EXT_TRAMP_E_OK;
}

uint32_t zrowui_ext_tramp_wake_live_count(void) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < ZROWUI_EXT_TRAMP_WAKE_CAP; ++i) {
        if ((atomic_load_explicit(&g_wake_entries[i].generation, memory_order_acquire) & 1u) != 0u) {
            ++n;
        }
    }
    return n;
}

uint64_t zrowui_ext_tramp_wake_notify_count(uint32_t slot) {
    if (slot >= ZROWUI_EXT_TRAMP_WAKE_CAP) {
        return 0u;
    }
    return atomic_load_explicit(&g_wake_entries[slot].notifies, memory_order_relaxed);
}

typedef struct zt_wake_probe_arg {
    uint32_t slot;
    uint32_t generation;
    int32_t result;
} zt_wake_probe_arg;

#ifdef _WIN32
static DWORD WINAPI wake_probe_thread(LPVOID raw) {
    zt_wake_probe_arg *arg = (zt_wake_probe_arg *)raw;
    arg->result = zrowui_ext_tramp_wake_signal(arg->slot, arg->generation);
    return 0;
}

int32_t zrowui_ext_tramp_wake_signal_off_thread(uint32_t slot, uint32_t generation) {
    zt_wake_probe_arg arg = { slot, generation, -1 };
    HANDLE th = CreateThread(NULL, 0, wake_probe_thread, &arg, 0, NULL);
    if (th == NULL) {
        return -1;
    }
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    return arg.result;
}
#else
static void *wake_probe_thread(void *raw) {
    zt_wake_probe_arg *arg = (zt_wake_probe_arg *)raw;
    arg->result = zrowui_ext_tramp_wake_signal(arg->slot, arg->generation);
    return NULL;
}

int32_t zrowui_ext_tramp_wake_signal_off_thread(uint32_t slot, uint32_t generation) {
    zt_wake_probe_arg arg = { slot, generation, -1 };
    pthread_t th;
    if (pthread_create(&th, NULL, wake_probe_thread, &arg) != 0) {
        return -1;
    }
    pthread_join(th, NULL);
    return arg.result;
}
#endif

typedef struct zt_validate_probe_arg {
    uint64_t host_api_ptr;
    zt_ctx ctx;
    int32_t result;
} zt_validate_probe_arg;

#ifdef _WIN32
static DWORD WINAPI validate_probe_thread(LPVOID raw) {
    zt_validate_probe_arg *arg = (zt_validate_probe_arg *)raw;
    const zt_host_api *api = (const zt_host_api *)(uintptr_t)arg->host_api_ptr;
    if (api == NULL || api->validate == NULL) {
        arg->result = ZROWUI_EXT_TRAMP_E_MALFORMED;
        return 0;
    }
    arg->result = api->validate(arg->ctx);
    return 0;
}

int32_t zrowui_ext_tramp_validate_off_thread(
    uint64_t host_api_ptr,
    uint64_t identity,
    uint32_t generation,
    uint32_t slot
) {
    zt_validate_probe_arg arg = { host_api_ptr, { identity, generation, slot }, -1 };
    HANDLE th = CreateThread(NULL, 0, validate_probe_thread, &arg, 0, NULL);
    if (th == NULL) {
        return -1;
    }
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    return arg.result;
}
#else
static void *validate_probe_thread(void *raw) {
    zt_validate_probe_arg *arg = (zt_validate_probe_arg *)raw;
    const zt_host_api *api = (const zt_host_api *)(uintptr_t)arg->host_api_ptr;
    if (api == NULL || api->validate == NULL) {
        arg->result = ZROWUI_EXT_TRAMP_E_MALFORMED;
        return NULL;
    }
    arg->result = api->validate(arg->ctx);
    return NULL;
}

int32_t zrowui_ext_tramp_validate_off_thread(
    uint64_t host_api_ptr,
    uint64_t identity,
    uint32_t generation,
    uint32_t slot
) {
    zt_validate_probe_arg arg = { host_api_ptr, { identity, generation, slot }, -1 };
    pthread_t th;
    if (pthread_create(&th, NULL, validate_probe_thread, &arg) != 0) {
        return -1;
    }
    pthread_join(th, NULL);
    return arg.result;
}
#endif

/* ---- Host API 60-slot table & dispatcher ---- */

typedef int32_t (*zt_dispatch_fn)(
    uint64_t user,
    uint32_t op,
    uint64_t target,
    uint64_t arg0,
    uint64_t arg1,
    uint64_t arg2,
    uint64_t arg3
);

static _Atomic uint64_t g_dispatch_fn = 0u;
static _Atomic uint64_t g_dispatch_user = 0u;

void zrowui_ext_tramp_set_dispatch(uint64_t dispatch_fn, uint64_t user) {
    atomic_store_explicit(&g_dispatch_user, user, memory_order_release);
    atomic_store_explicit(&g_dispatch_fn, dispatch_fn, memory_order_release);
}

int32_t zrowui_ext_tramp_set_slot_dispatch(
    uint32_t slot,
    uint32_t generation,
    uint64_t dispatch_fn,
    uint64_t user
) {
    if (slot >= ZROWUI_EXT_TRAMP_WAKE_CAP || (generation & 1u) == 0u) {
        return ZROWUI_EXT_TRAMP_E_STALE;
    }
    wake_lock();
    zt_wake_entry *e = &g_wake_entries[slot];
    if (atomic_load_explicit(&e->generation, memory_order_acquire) != generation) {
        wake_unlock();
        return ZROWUI_EXT_TRAMP_E_STALE;
    }
    if (atomic_load_explicit(&e->owner, memory_order_acquire) != current_tid()) {
        wake_unlock();
        return ZROWUI_EXT_TRAMP_E_BUSY;
    }
    atomic_store_explicit(&e->dispatch_user, user, memory_order_release);
    atomic_store_explicit(&e->dispatch_fn, dispatch_fn, memory_order_release);
    wake_unlock();
    return ZROWUI_EXT_TRAMP_E_OK;
}

static void resolve_slot_dispatch(uint32_t slot, uint64_t *out_fn, uint64_t *out_user) {
    uint64_t fn_addr = 0u;
    uint64_t user = 0u;
    if (slot < ZROWUI_EXT_TRAMP_WAKE_CAP) {
        zt_wake_entry *e = &g_wake_entries[slot];
        fn_addr = atomic_load_explicit(&e->dispatch_fn, memory_order_acquire);
        if (fn_addr != 0u) {
            user = atomic_load_explicit(&e->dispatch_user, memory_order_acquire);
        }
    }
    if (fn_addr == 0u) {
        fn_addr = atomic_load_explicit(&g_dispatch_fn, memory_order_acquire);
        user = atomic_load_explicit(&g_dispatch_user, memory_order_acquire);
    }
    *out_fn = fn_addr;
    *out_user = user;
}

static int32_t host_dispatch_ctx(zt_ctx c, uint32_t op, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    uint64_t target = 0u;
    int32_t rc = zrowui_ext_tramp_wake_resolve(c.slot, c.identity, &target, NULL);
    if (rc != ZROWUI_EXT_TRAMP_E_OK) {
        return rc;
    }
    uint64_t fn_addr = 0u;
    uint64_t user = 0u;
    resolve_slot_dispatch(c.slot, &fn_addr, &user);
    if (fn_addr == 0u) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    return ((zt_dispatch_fn)(uintptr_t)fn_addr)(user, op, target, a0, a1, a2, a3);
}

static int32_t host_dispatch_scope(const zt_scope *sc, uint32_t op, uint64_t a0, uint64_t a1, uint64_t a2) {
    if (sc == NULL) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    uint64_t target = 0u;
    int32_t rc = zrowui_ext_tramp_wake_resolve(sc->slot, sc->context, &target, NULL);
    if (rc != ZROWUI_EXT_TRAMP_E_OK) {
        return rc;
    }
    uint64_t fn_addr = 0u;
    uint64_t user = 0u;
    resolve_slot_dispatch(sc->slot, &fn_addr, &user);
    if (fn_addr == 0u) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    return ((zt_dispatch_fn)(uintptr_t)fn_addr)(user, op, target, (uint64_t)(uintptr_t)sc, a0, a1, a2);
}

static int32_t h_validate(zt_ctx c) {
    uint64_t target = 0u;
    int32_t rc = zrowui_ext_tramp_wake_resolve(c.slot, c.identity, &target, NULL);
    if (rc != ZROWUI_EXT_TRAMP_E_OK) {
        return rc;
    }
    uint64_t fn_addr = 0u;
    uint64_t user = 0u;
    resolve_slot_dispatch(c.slot, &fn_addr, &user);
    if (fn_addr == 0u) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    return ((zt_dispatch_fn)(uintptr_t)fn_addr)(user, ZROWUI_EXT_OP_VALIDATE, target, c.identity, c.generation, 0u, 0u);
}
static int32_t h_clock_ns(zt_ctx c, uint64_t *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_CLOCK_NS, c.generation, (uint64_t)(uintptr_t)out, 0u, 0u);
}
static int32_t h_submit_command(zt_ctx c, uint32_t id) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_SUBMIT_COMMAND, c.generation, id, 0u, 0u);
}
static int32_t h_mark_resource_changed(zt_ctx c, uint64_t resource, uint32_t reasons) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_MARK_RESOURCE_CHANGED, c.generation, resource, reasons, 0u);
}
static int32_t h_op_begin(zt_ctx c, uint64_t op) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_OP_BEGIN, c.generation, op, 0u, 0u);
}
static int32_t h_op_progress(zt_ctx c, uint64_t op, const uint8_t *bytes, uint32_t len) {
    if (len != 0u && bytes == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_OP_PROGRESS, c.generation, op, (uint64_t)(uintptr_t)bytes, len);
}
static int32_t h_op_finish(zt_ctx c, uint64_t op, uint32_t kind, uint32_t refusal, const uint8_t *bytes, uint32_t len) {
    if (len != 0u && bytes == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { uint64_t op; uint32_t kind; uint32_t refusal; const uint8_t *bytes; uint32_t len; } args = { op, kind, refusal, bytes, len };
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_OP_FINISH, c.generation, (uint64_t)(uintptr_t)&args, 0u, 0u);
}
static int32_t h_wake(zt_wake_token token) {
    return zrowui_ext_tramp_wake_signal(token.slot, token.generation);
}
static int32_t h_watch_read(zt_ctx c, int32_t fd, zt_io_token *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_WATCH_READ, c.generation, (uint64_t)(uint32_t)fd, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_watch_write(zt_ctx c, int32_t fd, zt_io_token *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_WATCH_WRITE, c.generation, (uint64_t)(uint32_t)fd, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_watch_exit(zt_ctx c, int32_t pid, zt_io_token *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_WATCH_EXIT, c.generation, (uint64_t)(uint32_t)pid, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_io_arm(zt_ctx c, zt_io_token t) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_IO_ARM, c.generation, t.index, t.generation, 0u);
}
static int32_t h_io_cancel(zt_ctx c, zt_io_token t) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_IO_CANCEL, c.generation, t.index, t.generation, 0u);
}
static int32_t h_attach(zt_ctx c, zt_node node, uint64_t view, zt_attachment *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_ATTACH, c.generation, ((uint64_t)node.index << 32) | node.generation, view, (uint64_t)(uintptr_t)out);
}
static int32_t h_attach_with_options(zt_ctx c, zt_node node, uint64_t view, uint8_t capture_tab, zt_attachment *out) {
    if (out == NULL || capture_tab > 1u) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { zt_node node; uint64_t view; uint8_t capture_tab; zt_attachment *out; } args = { node, view, capture_tab, out };
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_ATTACH_WITH_OPTIONS, c.generation, (uint64_t)(uintptr_t)&args, 0u, 0u);
}
static int32_t h_detach(zt_ctx c, zt_attachment token) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_DETACH, c.generation, (uint64_t)(uintptr_t)&token, 0u, 0u);
}
static int32_t h_validate_attachment(zt_ctx c, zt_attachment token, zt_attachment_info *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_VALIDATE_ATTACHMENT, c.generation, (uint64_t)(uintptr_t)&token, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_invalidate_attachment(zt_ctx c, zt_attachment token) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_INVALIDATE_ATTACHMENT, c.generation, (uint64_t)(uintptr_t)&token, 0u, 0u);
}
static int32_t h_mark_attachment_changed(zt_ctx c, zt_attachment token, uint32_t reasons) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_MARK_ATTACHMENT_CHANGED, c.generation, (uint64_t)(uintptr_t)&token, reasons, 0u);
}
static int32_t h_with_attachment(zt_ctx c, zt_attachment token, void *user, void (*cb)(void *user, const zt_scope *scope)) {
    if (cb == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_WITH_ATTACHMENT, c.generation, (uint64_t)(uintptr_t)&token, (uint64_t)(uintptr_t)user, (uint64_t)(uintptr_t)cb);
}
static int32_t h_scope_info(const zt_scope *sc, zt_attachment_info *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_INFO, (uint64_t)(uintptr_t)out, 0u, 0u);
}
static int32_t h_scope_viewport(const zt_scope *sc, zt_viewport *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_VIEWPORT, (uint64_t)(uintptr_t)out, 0u, 0u);
}
static int32_t h_scope_invalidate(const zt_scope *sc) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_INVALIDATE, 0u, 0u, 0u);
}
static int32_t h_scope_invalidate_attachment(const zt_scope *sc, zt_attachment target) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_INVALIDATE_ATTACHMENT, (uint64_t)(uintptr_t)&target, 0u, 0u);
}
static int32_t h_clipboard_read(const zt_scope *sc, uint32_t limit, const uint8_t **out, uint32_t *len) {
    if (out == NULL || len == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_CLIPBOARD_READ, limit, (uint64_t)(uintptr_t)out, (uint64_t)(uintptr_t)len);
}
static int32_t h_clipboard_write(const zt_scope *sc, const uint8_t *bytes, uint32_t len) {
    if (len != 0u && bytes == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_CLIPBOARD_WRITE, (uint64_t)(uintptr_t)bytes, len, 0u);
}
static int32_t h_end_composition(const zt_scope *sc) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_END_COMPOSITION, 0u, 0u, 0u);
}
static int32_t h_mark_changed(const zt_scope *sc, uint32_t reasons) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_MARK_CHANGED, reasons, 0u, 0u);
}
static int32_t h_claim_tab(const zt_scope *sc, uint8_t claimed) {
    if (claimed > 1u) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_CLAIM_TAB, claimed, 0u, 0u);
}
static int32_t h_set_pointer_cursor(const zt_scope *sc, uint32_t cursor) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SET_POINTER_CURSOR, cursor, 0u, 0u);
}
static int32_t h_peer(const zt_scope *sc, zt_node target, zt_peer *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_PEER, ((uint64_t)target.index << 32) | target.generation, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_cell_metrics(const zt_scope *sc, const void *font, void *out) {
    if (font == NULL || out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_CELL_METRICS, (uint64_t)(uintptr_t)font, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_declare_paint_need(const zt_scope *sc, zt_cost need) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_DECLARE_PAINT_NEED, need.commands, need.bytes, 0u);
}
static int32_t h_declare_raster_reserve(const zt_scope *sc, uint32_t bytes) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_DECLARE_RASTER_RESERVE, bytes, 0u, 0u);
}
static int32_t h_declare_paint_stable(const zt_scope *sc, uint8_t stable) {
    if (stable > 1u) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_DECLARE_PAINT_STABLE, stable, 0u, 0u);
}
static int32_t h_paint_budget(const zt_scope *sc, zt_paint_budget *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_PAINT_BUDGET, (uint64_t)(uintptr_t)out, 0u, 0u);
}
static int32_t h_retain_previous(const zt_scope *sc) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_RETAIN_PREVIOUS, 0u, 0u, 0u);
}
static int32_t h_fill_rect(const zt_scope *sc, zt_rect rect, zt_rgba color) {
    struct { zt_rect rect; zt_rgba color; } args = { rect, color };
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_FILL_RECT, (uint64_t)(uintptr_t)&args, 0u, 0u);
}
static int32_t h_fill_rects(const zt_scope *sc, const void *fills) {
    if (fills == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_FILL_RECTS, (uint64_t)(uintptr_t)fills, 0u, 0u);
}
static int32_t h_draw_cells(const zt_scope *sc, zt_point origin, zt_cell_grid grid, const void *fonts, const void *cells, uint32_t count) {
    if (fonts == NULL || (count != 0u && cells == NULL)) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { zt_point origin; zt_cell_grid grid; const void *fonts; const void *cells; uint32_t count; } args = { origin, grid, fonts, cells, count };
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_DRAW_CELLS, (uint64_t)(uintptr_t)&args, 0u, 0u);
}
static int32_t h_draw_path(const zt_scope *sc, zt_point origin, uint32_t mode, uint32_t rule, const void *stroke, const void *ops, uint32_t count, zt_rgba color) {
    if (count != 0u && ops == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { zt_point origin; uint32_t mode; uint32_t rule; const void *stroke; const void *ops; uint32_t count; zt_rgba color; } args = { origin, mode, rule, stroke, ops, count, color };
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_DRAW_PATH, (uint64_t)(uintptr_t)&args, 0u, 0u);
}
static int32_t h_layout_create(zt_ctx c, const void *limits, zt_layout *out) {
    if (limits == NULL || out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_CREATE, c.generation, (uint64_t)(uintptr_t)limits, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_layout_destroy(zt_ctx c, zt_layout layout) {
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_DESTROY, c.generation, ((uint64_t)layout.index << 32) | layout.generation, 0u, 0u);
}
static int32_t h_shape(const zt_scope *sc, zt_layout layout, const void *shape) {
    if (shape == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SHAPE, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)shape, 0u);
}
static int32_t h_scope_validate_layout(const zt_scope *sc, zt_layout layout) {
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_VALIDATE_LAYOUT, ((uint64_t)layout.index << 32) | layout.generation, 0u, 0u);
}
static int32_t h_draw_layout(const zt_scope *sc, zt_layout layout, zt_point origin, zt_rgba color, const void *runs, uint32_t count) {
    if (count != 0u && runs == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { zt_layout layout; zt_point origin; zt_rgba color; const void *runs; uint32_t count; } args = { layout, origin, color, runs, count };
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_DRAW_LAYOUT, (uint64_t)(uintptr_t)&args, 0u, 0u);
}
static int32_t h_layout_view(zt_ctx c, zt_layout layout, void *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_VIEW, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_estimate_layout_draw(const zt_scope *sc, zt_layout layout, zt_point origin, zt_rgba color, const void *runs, uint32_t count, zt_cost *out) {
    if (out == NULL || (count != 0u && runs == NULL)) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { zt_layout layout; zt_point origin; zt_rgba color; const void *runs; uint32_t count; zt_cost *out; } args = { layout, origin, color, runs, count, out };
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_ESTIMATE_LAYOUT_DRAW, (uint64_t)(uintptr_t)&args, 0u, 0u);
}
static int32_t h_layout_line_at_y(zt_ctx c, zt_layout layout, float y, uint32_t *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    uint32_t bits = 0u;
    memcpy(&bits, &y, sizeof(bits));
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_LINE_AT_Y, c.generation, ((uint64_t)layout.index << 32) | layout.generation, bits, (uint64_t)(uintptr_t)out);
}
static int32_t h_layout_caret_rect(zt_ctx c, zt_layout layout, zt_position position, zt_rect *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_CARET_RECT, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)&position, (uint64_t)(uintptr_t)out);
}
static int32_t h_layout_hit(zt_ctx c, zt_layout layout, zt_point point, zt_position *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_HIT, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)&point, (uint64_t)(uintptr_t)out);
}
static int32_t h_layout_move_visual(zt_ctx c, zt_layout layout, zt_position position, uint32_t direction, zt_position *out, uint8_t *present) {
    if (out == NULL || present == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { zt_position pos; uint32_t dir; zt_position *out; uint8_t *present; } args = { position, direction, out, present };
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_MOVE_VISUAL, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)&args, 0u);
}
static int32_t h_layout_move_line(zt_ctx c, zt_layout layout, zt_position position, float goal_x, uint32_t vertical, zt_position *out, uint8_t *present) {
    if (out == NULL || present == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { zt_position pos; float goal_x; uint32_t vertical; zt_position *out; uint8_t *present; } args = { position, goal_x, vertical, out, present };
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_MOVE_LINE, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)&args, 0u);
}
static int32_t h_layout_selection_rects(zt_ctx c, zt_layout layout, uint32_t start16, uint32_t end16, zt_rect *out, uint32_t cap, uint32_t *out_len) {
    if (out_len == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { uint32_t start16; uint32_t end16; zt_rect *out; uint32_t cap; uint32_t *out_len; } args = { start16, end16, out, cap, out_len };
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_SELECTION_RECTS, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)&args, 0u);
}
static int32_t h_layout_validate_color_runs(zt_ctx c, zt_layout layout, const void *runs, uint32_t count) {
    if (count != 0u && runs == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_VALIDATE_COLOR_RUNS, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)runs, count);
}
static int32_t h_layout_owned_bytes(zt_ctx c, zt_layout layout, uint64_t *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_ctx(c, ZROWUI_EXT_OP_LAYOUT_OWNED_BYTES, c.generation, ((uint64_t)layout.index << 32) | layout.generation, (uint64_t)(uintptr_t)out, 0u);
}
static int32_t h_draw_layouts(const zt_scope *sc, const void *items, uint32_t count, uint32_t *out_drawn) {
    if (out_drawn == NULL || (count != 0u && items == NULL)) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_DRAW_LAYOUTS, (uint64_t)(uintptr_t)items, count, (uint64_t)(uintptr_t)out_drawn);
}
static int32_t h_scope_validate_layouts(const zt_scope *sc, const zt_layout *layouts, uint32_t count, uint32_t *out_index) {
    if (out_index == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_VALIDATE_LAYOUTS, (uint64_t)(uintptr_t)layouts, count, (uint64_t)(uintptr_t)out_index);
}
static int32_t h_scope_layout_epoch(const zt_scope *sc, uint64_t *out) {
    if (out == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_LAYOUT_EPOCH, (uint64_t)(uintptr_t)out, 0u, 0u);
}
static int32_t h_scope_validate_layouts_epoch(const zt_scope *sc, const zt_layout *layouts, uint32_t count, uint32_t *out_index, uint64_t *out_epoch) {
    if (out_index == NULL || out_epoch == NULL) return ZROWUI_EXT_TRAMP_E_MALFORMED;
    struct { const zt_layout *layouts; uint32_t count; uint32_t *out_index; uint64_t *out_epoch; } args = { layouts, count, out_index, out_epoch };
    return host_dispatch_scope(sc, ZROWUI_EXT_OP_SCOPE_VALIDATE_LAYOUTS_EPOCH, (uint64_t)(uintptr_t)&args, 0u, 0u);
}

static const zt_host_api g_host_api = {
    .prefix = {
        .size = (uint32_t)sizeof(zt_host_api),
        .abi_major = (uint16_t)ZROWUI_EXT_TRAMP_ABI_MAJOR,
        .abi_minor = (uint16_t)ZROWUI_EXT_TRAMP_ABI_MINOR,
        .flags = 0u,
        .reserved = 0u,
    },
    .validate = h_validate,
    .clock_ns = h_clock_ns,
    .submit_command = h_submit_command,
    .mark_resource_changed = h_mark_resource_changed,
    .op_begin = h_op_begin,
    .op_progress = h_op_progress,
    .op_finish = h_op_finish,
    .wake = h_wake,
    .watch_read = h_watch_read,
    .watch_write = h_watch_write,
    .watch_exit = h_watch_exit,
    .io_arm = h_io_arm,
    .io_cancel = h_io_cancel,
    .attach = h_attach,
    .detach = h_detach,
    .validate_attachment = h_validate_attachment,
    .invalidate_attachment = h_invalidate_attachment,
    .mark_attachment_changed = h_mark_attachment_changed,
    .with_attachment = h_with_attachment,
    .scope_info = h_scope_info,
    .scope_viewport = h_scope_viewport,
    .scope_invalidate = h_scope_invalidate,
    .scope_invalidate_attachment = h_scope_invalidate_attachment,
    .clipboard_read = h_clipboard_read,
    .clipboard_write = h_clipboard_write,
    .end_composition = h_end_composition,
    .mark_changed = h_mark_changed,
    .claim_tab = h_claim_tab,
    .set_pointer_cursor = h_set_pointer_cursor,
    .peer = h_peer,
    .cell_metrics = h_cell_metrics,
    .declare_paint_need = h_declare_paint_need,
    .declare_raster_reserve = h_declare_raster_reserve,
    .paint_budget = h_paint_budget,
    .retain_previous = h_retain_previous,
    .fill_rect = h_fill_rect,
    .fill_rects = h_fill_rects,
    .draw_cells = h_draw_cells,
    .draw_path = h_draw_path,
    .layout_create = h_layout_create,
    .layout_destroy = h_layout_destroy,
    .shape = h_shape,
    .scope_validate_layout = h_scope_validate_layout,
    .draw_layout = h_draw_layout,
    .layout_view = h_layout_view,
    .estimate_layout_draw = h_estimate_layout_draw,
    .layout_line_at_y = h_layout_line_at_y,
    .layout_caret_rect = h_layout_caret_rect,
    .layout_hit = h_layout_hit,
    .layout_move_visual = h_layout_move_visual,
    .layout_move_line = h_layout_move_line,
    .layout_selection_rects = h_layout_selection_rects,
    .layout_validate_color_runs = h_layout_validate_color_runs,
    .layout_owned_bytes = h_layout_owned_bytes,
    .draw_layouts = h_draw_layouts,
    .scope_validate_layouts = h_scope_validate_layouts,
    .scope_layout_epoch = h_scope_layout_epoch,
    .scope_validate_layouts_epoch = h_scope_validate_layouts_epoch,
    .attach_with_options = h_attach_with_options,
    .declare_paint_stable = h_declare_paint_stable,
};

uint64_t zrowui_ext_tramp_host_api(void) {
    return (uint64_t)(uintptr_t)&g_host_api;
}

uint32_t zrowui_ext_tramp_host_api_size(void) {
    return (uint32_t)sizeof(zt_host_api);
}

uint32_t zrowui_ext_tramp_host_api_populated_count(void) {
    const uint8_t *base = (const uint8_t *)&g_host_api;
    uint32_t count = 0u;
    for (size_t off = sizeof(zt_table_prefix); off < sizeof(zt_host_api); off += sizeof(void *)) {
        void *slot = NULL;
        memcpy(&slot, base + off, sizeof(slot));
        if (slot != NULL) {
            ++count;
        }
    }
    return count;
}

uint64_t zrowui_ext_tramp_host_wake_fn(void) {
    return (uint64_t)(uintptr_t)g_host_api.wake;
}

int32_t zrowui_ext_tramp_call_host_wake(uint32_t slot, uint32_t generation) {
    zt_wake_token tok = { slot, generation };
    return g_host_api.wake(tok);
}

/* ---- Filesystem policy helpers ---- */

#ifdef _WIN32
static wchar_t *dup_path_w(const uint8_t *path, size_t path_len, wchar_t *stack_buf, size_t stack_cap) {
    if (path == NULL || path_len == 0u || path_len > 4096u) {
        return NULL;
    }
    if (memchr(path, 0, path_len) != NULL) {
        return NULL;
    }
    int need = MultiByteToWideChar(CP_UTF8, 0, (const char *)path, (int)path_len, NULL, 0);
    if (need <= 0) {
        return NULL;
    }
    size_t wlen = (size_t)need + 1u;
    wchar_t *w = (wlen <= stack_cap) ? stack_buf : (wchar_t *)malloc(wlen * sizeof(wchar_t));
    if (w == NULL) {
        return NULL;
    }
    int got = MultiByteToWideChar(CP_UTF8, 0, (const char *)path, (int)path_len, w, need);
    if (got != need) {
        if (w != stack_buf) free(w);
        return NULL;
    }
    w[need] = L'\0';
    return w;
}

int32_t zrowui_ext_tramp_path_kind(const uint8_t *path, size_t path_len) {
    wchar_t stack_buf[512];
    wchar_t *w = dup_path_w(path, path_len, stack_buf, sizeof(stack_buf) / sizeof(stack_buf[0]));
    if (w == NULL) {
        return ZROWUI_EXT_TRAMP_PATH_MISSING;
    }
    WIN32_FILE_ATTRIBUTE_DATA fad;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &fad);
    if (w != stack_buf) free(w);
    if (!ok) {
        return ZROWUI_EXT_TRAMP_PATH_MISSING;
    }
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        return ZROWUI_EXT_TRAMP_PATH_SYMLINK;
    }
    if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        return ZROWUI_EXT_TRAMP_PATH_REGULAR;
    }
    return ZROWUI_EXT_TRAMP_PATH_OTHER;
}

int32_t zrowui_ext_tramp_canonical_path(
    const uint8_t *path,
    size_t path_len,
    uint8_t *out,
    size_t out_cap,
    uint32_t *out_len
) {
    if (out_len == NULL || out == NULL || out_cap == 0u) {
        return -1;
    }
    *out_len = 0u;
    wchar_t stack_buf[512];
    wchar_t *w = dup_path_w(path, path_len, stack_buf, sizeof(stack_buf) / sizeof(stack_buf[0]));
    if (w == NULL) {
        return -1;
    }
    HANDLE fh = CreateFileW(w, 0u, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    wchar_t resolved[MAX_PATH * 4];
    DWORD rlen = 0u;
    if (fh != INVALID_HANDLE_VALUE) {
        rlen = GetFinalPathNameByHandleW(fh, resolved, (DWORD)(sizeof(resolved) / sizeof(resolved[0])), FILE_NAME_NORMALIZED);
        CloseHandle(fh);
    } else {
        rlen = GetFullPathNameW(w, (DWORD)(sizeof(resolved) / sizeof(resolved[0])), resolved, NULL);
    }
    if (w != stack_buf) free(w);
    if (rlen == 0u || rlen >= sizeof(resolved) / sizeof(resolved[0])) {
        return -1;
    }
    const wchar_t *src = resolved;
    DWORD slen = rlen;
    if (slen > 4u && wcsncmp(src, L"\\\\?\\", 4) == 0 && (slen <= 8u || wcsncmp(src + 4, L"UNC\\", 4) != 0)) {
        src += 4;
        slen -= 4u;
    }
    int ulen = WideCharToMultiByte(CP_UTF8, 0, src, (int)slen, NULL, 0, NULL, NULL);
    if (ulen <= 0) {
        return -1;
    }
    if ((size_t)ulen > out_cap || (size_t)ulen > UINT32_MAX) {
        return -2;
    }
    WideCharToMultiByte(CP_UTF8, 0, src, (int)slen, (char *)out, ulen, NULL, NULL);
    *out_len = (uint32_t)ulen;
    return 0;
}

int32_t zrowui_ext_tramp_bundle_frameworks(uint8_t *out, size_t out_cap, uint32_t *out_len) {
    if (out_len == NULL || out == NULL || out_cap == 0u) {
        return 0;
    }
    *out_len = 0u;
    wchar_t exe[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(NULL, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
    if (n == 0u || n >= sizeof(exe) / sizeof(exe[0])) {
        return 0;
    }
    exe[n] = L'\0';
    wchar_t *hit = wcsstr(exe, L"\\bin\\");
    if (hit == NULL) {
        hit = wcsstr(exe, L"/bin/");
    }
    if (hit == NULL) {
        return 0;
    }
    size_t base_wlen = (size_t)(hit - exe);
    char base_u8[MAX_PATH * 6];
    int blen = WideCharToMultiByte(CP_UTF8, 0, exe, (int)base_wlen, base_u8, (int)sizeof(base_u8), NULL, NULL);
    if (blen <= 0) {
        return 0;
    }
    const char *suffix = "\\lib\\ext\\";
    size_t suffix_len = strlen(suffix);
    if ((size_t)blen + suffix_len > out_cap) {
        return 0;
    }
    memcpy(out, base_u8, (size_t)blen);
    memcpy(out + blen, suffix, suffix_len);
    *out_len = (uint32_t)((size_t)blen + suffix_len);
    return 1;
}
#else
static char *dup_path_z(const uint8_t *path, size_t path_len, char *stack_buf, size_t stack_cap) {
    if (path == NULL || path_len == 0u || path_len > 4096u) {
        return NULL;
    }
    if (memchr(path, 0, path_len) != NULL) {
        return NULL;
    }
    char *z = (path_len + 1u <= stack_cap) ? stack_buf : (char *)malloc(path_len + 1u);
    if (z == NULL) {
        return NULL;
    }
    memcpy(z, path, path_len);
    z[path_len] = '\0';
    return z;
}

int32_t zrowui_ext_tramp_path_kind(const uint8_t *path, size_t path_len) {
    char stack_buf[512];
    char *z = dup_path_z(path, path_len, stack_buf, sizeof(stack_buf));
    if (z == NULL) {
        return ZROWUI_EXT_TRAMP_PATH_MISSING;
    }
    struct stat st;
    int rc = lstat(z, &st);
    if (z != stack_buf) {
        free(z);
    }
    if (rc != 0) {
        return ZROWUI_EXT_TRAMP_PATH_MISSING;
    }
    if (S_ISLNK(st.st_mode)) {
        return ZROWUI_EXT_TRAMP_PATH_SYMLINK;
    }
    if (S_ISREG(st.st_mode)) {
        return ZROWUI_EXT_TRAMP_PATH_REGULAR;
    }
    return ZROWUI_EXT_TRAMP_PATH_OTHER;
}

int32_t zrowui_ext_tramp_canonical_path(
    const uint8_t *path,
    size_t path_len,
    uint8_t *out,
    size_t out_cap,
    uint32_t *out_len
) {
    if (out_len == NULL || out == NULL || out_cap == 0u) {
        return -1;
    }
    *out_len = 0u;
    char stack_buf[512];
    char *z = dup_path_z(path, path_len, stack_buf, sizeof(stack_buf));
    if (z == NULL) {
        return -1;
    }
    char resolved[PATH_MAX];
    char *ok = realpath(z, resolved);
    if (z != stack_buf) {
        free(z);
    }
    if (ok == NULL) {
        return -1;
    }
    size_t n = strlen(resolved);
    if (n > out_cap || n > UINT32_MAX) {
        return -2;
    }
    memcpy(out, resolved, n);
    *out_len = (uint32_t)n;
    return 0;
}

int32_t zrowui_ext_tramp_bundle_frameworks(uint8_t *out, size_t out_cap, uint32_t *out_len) {
    if (out_len == NULL || out == NULL || out_cap == 0u) {
        return 0;
    }
    *out_len = 0u;
    char exe[PATH_MAX];
    memset(exe, 0, sizeof(exe));
#ifdef __APPLE__
    uint32_t sz = (uint32_t)sizeof(exe);
    if (_NSGetExecutablePath(exe, &sz) != 0) {
        return 0;
    }
    const char *marker = ".app/Contents/MacOS/";
    const char *hit = strstr(exe, marker);
    if (hit == NULL) {
        return 0;
    }
    size_t base_len = (size_t)(hit - exe) + strlen(".app/Contents/");
    const char *suffix = "Frameworks/";
    size_t suffix_len = strlen(suffix);
    if (base_len + suffix_len > out_cap) {
        return 0;
    }
    memcpy(out, exe, base_len);
    memcpy(out + base_len, suffix, suffix_len);
    *out_len = (uint32_t)(base_len + suffix_len);
    return 1;
#elif defined(__linux__)
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1u);
    if (n <= 0) {
        return 0;
    }
    exe[n] = '\0';
    const char *marker = "/bin/";
    const char *hit = strstr(exe, marker);
    if (hit == NULL) {
        return 0;
    }
    size_t base_len = (size_t)(hit - exe);
    const char *suffix = "/lib/ext/";
    size_t suffix_len = strlen(suffix);
    if (base_len + suffix_len > out_cap) {
        return 0;
    }
    memcpy(out, exe, base_len);
    memcpy(out + base_len, suffix, suffix_len);
    *out_len = (uint32_t)(base_len + suffix_len);
    return 1;
#else
    return 0;
#endif
}
#endif

/* ---- Entry & safe module inspection ---- */

static int has_hook_ptr(const zt_module *m, size_t off) {
    if (m == NULL || off + sizeof(void *) > m->prefix.size) {
        return 0;
    }
    void *fn = NULL;
    memcpy(&fn, ((const uint8_t *)m) + off, sizeof(fn));
    return fn != NULL;
}

uint64_t zrowui_ext_tramp_call_entry(
    uint64_t entry_fn,
    uint16_t host_major,
    uint16_t host_minor,
    int32_t *out_status
) {
    if (out_status != NULL) {
        *out_status = ZROWUI_EXT_TRAMP_E_OK;
    }
    if (entry_fn == 0u) {
        if (out_status != NULL) {
            *out_status = ZROWUI_EXT_TRAMP_E_MALFORMED;
        }
        return 0u;
    }
    typedef const zt_module *(*entry_t)(uint16_t, uint16_t, int32_t *);
    entry_t fn = (entry_t)(uintptr_t)entry_fn;
    int32_t st = 0;
    const zt_module *m = fn(host_major, host_minor, &st);
    if (out_status != NULL) {
        *out_status = st;
    }
    return (uint64_t)(uintptr_t)m;
}

int32_t zrowui_ext_tramp_read_module_info(
    uint64_t mod_ptr,
    uint32_t *out_words,
    size_t words_cap,
    uint8_t *out_ns,
    size_t ns_cap,
    uint32_t *out_ns_len,
    uint64_t *out_ext_id
) {
    if (mod_ptr == 0u || out_words == NULL || words_cap < 10u || out_ns_len == NULL || out_ext_id == NULL) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    memset(out_words, 0, words_cap * sizeof(uint32_t));
    *out_ns_len = 0u;
    *out_ext_id = 0u;

    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    uint32_t sz = m->prefix.size;
    out_words[0] = sz;
    out_words[1] = m->prefix.abi_major;
    out_words[2] = m->prefix.abi_minor;
    out_words[3] = m->prefix.flags;
    out_words[4] = m->prefix.reserved;
    if (sz < 144u) {
        return ZROWUI_EXT_TRAMP_E_OK;
    }
    out_words[5] = m->min_host_minor;
    out_words[6] = m->request_protocol_version;
    out_words[7] = m->max_watches;
    out_words[8] = m->reserved0;
    *out_ext_id = m->extension_id;

    uint32_t hooks = 0u;
    if (has_hook_ptr(m, offsetof(zt_module, create))) hooks |= ZROWUI_EXT_TRAMP_HOOK_CREATE;
    if (has_hook_ptr(m, offsetof(zt_module, quiesce))) hooks |= ZROWUI_EXT_TRAMP_HOOK_QUIESCE;
    if (has_hook_ptr(m, offsetof(zt_module, release))) hooks |= ZROWUI_EXT_TRAMP_HOOK_RELEASE;
    if (has_hook_ptr(m, offsetof(zt_module, tick))) hooks |= ZROWUI_EXT_TRAMP_HOOK_TICK;
    if (has_hook_ptr(m, offsetof(zt_module, request))) hooks |= ZROWUI_EXT_TRAMP_HOOK_REQUEST;
    if (has_hook_ptr(m, offsetof(zt_module, io_ready))) hooks |= ZROWUI_EXT_TRAMP_HOOK_IO_READY;
    if (has_hook_ptr(m, offsetof(zt_module, attachment_prepare))) hooks |= ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_PREPARE;
    if (has_hook_ptr(m, offsetof(zt_module, attachment_paint))) hooks |= ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_PAINT;
    if (has_hook_ptr(m, offsetof(zt_module, attachment_input))) hooks |= ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_INPUT;
    if (has_hook_ptr(m, offsetof(zt_module, detached))) hooks |= ZROWUI_EXT_TRAMP_HOOK_DETACHED;
    if (has_hook_ptr(m, offsetof(zt_module, on_wake))) hooks |= ZROWUI_EXT_TRAMP_HOOK_ON_WAKE;
    if (has_hook_ptr(m, offsetof(zt_module, attachment_text))) hooks |= ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_TEXT;
    out_words[9] = hooks;

    uint32_t nlen = m->ns.len;
    *out_ns_len = nlen;
    if (nlen != 0u && m->ns.ptr != NULL && out_ns != NULL && ns_cap > 0u) {
        size_t copy_n = (nlen < ns_cap) ? nlen : ns_cap;
        memcpy(out_ns, m->ns.ptr, copy_n);
    }
    return ZROWUI_EXT_TRAMP_E_OK;
}

/* ---- All 12 zrowui_ext_module hook dispatch wrappers ---- */

int32_t zrowui_ext_tramp_call_create(
    uint64_t mod_ptr,
    uint64_t host_api_ptr,
    uint64_t identity,
    uint32_t generation,
    uint32_t ctx_slot,
    uint32_t wake_slot,
    uint32_t wake_gen,
    uint64_t *out_state
) {
    if (out_state == NULL || mod_ptr == 0u) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    *out_state = 0u;
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, create))) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    zt_create_info info = {
        .size = (uint32_t)sizeof(zt_create_info),
        .reserved = 0u,
        .ctx = { identity, generation, ctx_slot },
        .wake = { wake_slot, wake_gen },
    };
    const zt_host_api *api = (host_api_ptr != 0u) ? (const zt_host_api *)(uintptr_t)host_api_ptr : &g_host_api;
    void *state = NULL;
    int32_t rc = m->create(api, &info, &state);
    *out_state = (uint64_t)(uintptr_t)state;
    return rc;
}

void zrowui_ext_tramp_call_quiesce(uint64_t mod_ptr, uint64_t state_ptr) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, quiesce))) {
        return;
    }
    m->quiesce((void *)(uintptr_t)state_ptr);
}

int32_t zrowui_ext_tramp_call_release(uint64_t mod_ptr, uint64_t state_ptr) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, release))) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    return m->release((void *)(uintptr_t)state_ptr);
}

void zrowui_ext_tramp_call_tick(uint64_t mod_ptr, uint64_t state_ptr, uint32_t budget) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, tick))) {
        return;
    }
    m->tick((void *)(uintptr_t)state_ptr, budget);
}

int32_t zrowui_ext_tramp_call_request(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t operation,
    const uint8_t *payload,
    size_t payload_len,
    uint8_t *reply_bytes,
    size_t reply_cap,
    uint32_t *out_len,
    uint32_t *out_kind,
    uint32_t *out_refusal
) {
    if (out_len == NULL || out_kind == NULL || out_refusal == NULL) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    *out_len = 0u;
    *out_kind = 0u;
    *out_refusal = 0u;
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, request))) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    if (payload_len > UINT32_MAX || reply_cap > UINT32_MAX) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    zt_reply lane = {
        .bytes = reply_bytes,
        .cap = (uint32_t)reply_cap,
        .len = 0u,
        .kind = 0u,
        .refusal = 0u,
    };
    const uint8_t *p = (payload_len == 0u) ? NULL : payload;
    m->request((void *)(uintptr_t)state_ptr, operation, p, (uint32_t)payload_len, &lane);
    *out_len = lane.len;
    *out_kind = lane.kind;
    *out_refusal = lane.refusal;
    return ZROWUI_EXT_TRAMP_E_OK;
}

void zrowui_ext_tramp_call_io_ready(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint32_t token_index,
    uint32_t token_gen,
    uint32_t kind
) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, io_ready))) {
        return;
    }
    zt_io_token tok = { token_index, token_gen };
    m->io_ready((void *)(uintptr_t)state_ptr, tok, kind);
}

int32_t zrowui_ext_tramp_call_attachment_prepare(uint64_t mod_ptr, uint64_t state_ptr, uint64_t scope_ptr) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, attachment_prepare))) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    return m->attachment_prepare((void *)(uintptr_t)state_ptr, (const zt_scope *)(uintptr_t)scope_ptr);
}

int32_t zrowui_ext_tramp_call_attachment_paint(uint64_t mod_ptr, uint64_t state_ptr, uint64_t scope_ptr) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, attachment_paint))) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    return m->attachment_paint((void *)(uintptr_t)state_ptr, (const zt_scope *)(uintptr_t)scope_ptr);
}

int32_t zrowui_ext_tramp_call_attachment_input(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t scope_ptr,
    const uint8_t *event_bytes,
    size_t event_len,
    uint8_t *reply_bytes,
    size_t reply_len
) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, attachment_input))) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    if (event_bytes == NULL || event_len < 160u || reply_bytes == NULL || reply_len < sizeof(zt_input_reply)) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    zt_input_reply reply;
    memset(&reply, 0, sizeof(reply));
    reply.route = 1u; /* EXT_ROUTE_FORWARD */
    int32_t rc = m->attachment_input((void *)(uintptr_t)state_ptr, (const zt_scope *)(uintptr_t)scope_ptr, event_bytes, &reply);
    memcpy(reply_bytes, &reply, sizeof(reply));
    return rc;
}

void zrowui_ext_tramp_call_detached(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t context,
    uint32_t reg_gen,
    uint32_t slot,
    uint32_t gen,
    uint32_t node_index,
    uint32_t node_gen,
    uint64_t view_id
) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, detached))) {
        return;
    }
    zt_attachment_info info = {
        .token = { context, reg_gen, slot, gen, 0u },
        .node = { node_index, node_gen },
        .view = view_id,
    };
    m->detached((void *)(uintptr_t)state_ptr, &info);
}

void zrowui_ext_tramp_call_on_wake(uint64_t mod_ptr, uint64_t state_ptr) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, on_wake))) {
        return;
    }
    m->on_wake((void *)(uintptr_t)state_ptr);
}

int32_t zrowui_ext_tramp_call_attachment_text(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t scope_ptr,
    uint32_t max_lines,
    uint32_t max_line_bytes,
    uint32_t max_bytes,
    uint64_t sink_ptr
) {
    const zt_module *m = (const zt_module *)(uintptr_t)mod_ptr;
    if (!has_hook_ptr(m, offsetof(zt_module, attachment_text))) {
        return ZROWUI_EXT_TRAMP_E_UNSUPPORTED;
    }
    zt_text_query q = {
        .size = (uint32_t)sizeof(zt_text_query),
        .max_lines = max_lines,
        .max_line_bytes = max_line_bytes,
        .max_bytes = max_bytes,
    };
    return m->attachment_text(
        (void *)(uintptr_t)state_ptr,
        (const zt_scope *)(uintptr_t)scope_ptr,
        &q,
        (const zt_text_sink *)(uintptr_t)sink_ptr
    );
}

/* ---- C callback dispatch wrappers ---- */

void zrowui_ext_tramp_call_with_attachment_cb(uint64_t cb_ptr, uint64_t user_ptr, uint64_t scope_ptr) {
    if (cb_ptr == 0u) {
        return;
    }
    typedef void (*cb_t)(void *, const zt_scope *);
    ((cb_t)(uintptr_t)cb_ptr)((void *)(uintptr_t)user_ptr, (const zt_scope *)(uintptr_t)scope_ptr);
}

int32_t zrowui_ext_tramp_call_text_sink_line(uint64_t sink_ptr, const uint8_t *bytes, size_t len) {
    if (sink_ptr == 0u || (len != 0u && bytes == NULL) || len > UINT32_MAX) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    const zt_text_sink *s = (const zt_text_sink *)(uintptr_t)sink_ptr;
    if (s->line == NULL) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    return s->line(s->user, bytes, (uint32_t)len);
}

int32_t zrowui_ext_tramp_call_text_sink_cursor(uint64_t sink_ptr, uint32_t line, uint32_t column) {
    if (sink_ptr == 0u) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    const zt_text_sink *s = (const zt_text_sink *)(uintptr_t)sink_ptr;
    if (s->cursor == NULL) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    return s->cursor(s->user, line, column);
}

int32_t zrowui_ext_tramp_call_text_sink_secret(uint64_t sink_ptr) {
    if (sink_ptr == 0u) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    const zt_text_sink *s = (const zt_text_sink *)(uintptr_t)sink_ptr;
    if (s->secret == NULL) {
        return ZROWUI_EXT_TRAMP_E_MALFORMED;
    }
    return s->secret(s->user);
}
#endif
