#ifndef ZROWUI_EXT_TRAMPOLINE_H
#define ZROWUI_EXT_TRAMPOLINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Extension C ABI 1.5 constants (matching packages/native/include/zrowui_ext.h). */
#define ZROWUI_EXT_TRAMP_ABI_MAJOR 1u
#define ZROWUI_EXT_TRAMP_ABI_MINOR 5u
#define ZROWUI_EXT_TRAMP_ABI_HASH  0x0f18d535u

#define ZROWUI_EXT_TRAMP_WAKE_CAP 256u
#define ZROWUI_EXT_TRAMP_HOST_SLOTS 60u

/* Path kinds returned by zrowui_ext_tramp_path_kind. */
#define ZROWUI_EXT_TRAMP_PATH_REGULAR 0
#define ZROWUI_EXT_TRAMP_PATH_SYMLINK 1
#define ZROWUI_EXT_TRAMP_PATH_OTHER   2
#define ZROWUI_EXT_TRAMP_PATH_MISSING 3

/* Wake outcomes matching ext_abi status values. */
#define ZROWUI_EXT_TRAMP_E_OK        0
#define ZROWUI_EXT_TRAMP_E_BUSY      1
#define ZROWUI_EXT_TRAMP_E_STALE     2
#define ZROWUI_EXT_TRAMP_E_SHUTDOWN  3
#define ZROWUI_EXT_TRAMP_E_MALFORMED 5
#define ZROWUI_EXT_TRAMP_E_LIMIT     6
#define ZROWUI_EXT_TRAMP_E_UNSUPPORTED 9

/* Hook presence bitmask for zrowui_ext_tramp_read_module_info. */
#define ZROWUI_EXT_TRAMP_HOOK_CREATE             (1u << 0)
#define ZROWUI_EXT_TRAMP_HOOK_QUIESCE            (1u << 1)
#define ZROWUI_EXT_TRAMP_HOOK_RELEASE            (1u << 2)
#define ZROWUI_EXT_TRAMP_HOOK_TICK               (1u << 3)
#define ZROWUI_EXT_TRAMP_HOOK_REQUEST            (1u << 4)
#define ZROWUI_EXT_TRAMP_HOOK_IO_READY           (1u << 5)
#define ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_PREPARE (1u << 6)
#define ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_PAINT   (1u << 7)
#define ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_INPUT   (1u << 8)
#define ZROWUI_EXT_TRAMP_HOOK_DETACHED           (1u << 9)
#define ZROWUI_EXT_TRAMP_HOOK_ON_WAKE            (1u << 10)
#define ZROWUI_EXT_TRAMP_HOOK_ATTACHMENT_TEXT    (1u << 11)

/* Host API opcodes forwarded to the registered C dispatch callback (owner thread only). */
enum {
    ZROWUI_EXT_OP_VALIDATE = 1u,
    ZROWUI_EXT_OP_CLOCK_NS = 2u,
    ZROWUI_EXT_OP_SUBMIT_COMMAND = 3u,
    ZROWUI_EXT_OP_MARK_RESOURCE_CHANGED = 4u,
    ZROWUI_EXT_OP_OP_BEGIN = 5u,
    ZROWUI_EXT_OP_OP_PROGRESS = 6u,
    ZROWUI_EXT_OP_OP_FINISH = 7u,
    /* op 8 (wake) is handled purely in C via atomic wake table. */
    ZROWUI_EXT_OP_WATCH_READ = 9u,
    ZROWUI_EXT_OP_WATCH_WRITE = 10u,
    ZROWUI_EXT_OP_WATCH_EXIT = 11u,
    ZROWUI_EXT_OP_IO_ARM = 12u,
    ZROWUI_EXT_OP_IO_CANCEL = 13u,
    ZROWUI_EXT_OP_ATTACH = 14u,
    ZROWUI_EXT_OP_DETACH = 15u,
    ZROWUI_EXT_OP_VALIDATE_ATTACHMENT = 16u,
    ZROWUI_EXT_OP_INVALIDATE_ATTACHMENT = 17u,
    ZROWUI_EXT_OP_MARK_ATTACHMENT_CHANGED = 18u,
    ZROWUI_EXT_OP_WITH_ATTACHMENT = 19u,
    ZROWUI_EXT_OP_SCOPE_INFO = 20u,
    ZROWUI_EXT_OP_SCOPE_VIEWPORT = 21u,
    ZROWUI_EXT_OP_SCOPE_INVALIDATE = 22u,
    ZROWUI_EXT_OP_SCOPE_INVALIDATE_ATTACHMENT = 23u,
    ZROWUI_EXT_OP_CLIPBOARD_READ = 24u,
    ZROWUI_EXT_OP_CLIPBOARD_WRITE = 25u,
    ZROWUI_EXT_OP_END_COMPOSITION = 26u,
    ZROWUI_EXT_OP_MARK_CHANGED = 27u,
    ZROWUI_EXT_OP_CLAIM_TAB = 28u,
    ZROWUI_EXT_OP_SET_POINTER_CURSOR = 29u,
    ZROWUI_EXT_OP_PEER = 30u,
    ZROWUI_EXT_OP_CELL_METRICS = 31u,
    ZROWUI_EXT_OP_DECLARE_PAINT_NEED = 32u,
    ZROWUI_EXT_OP_DECLARE_RASTER_RESERVE = 33u,
    ZROWUI_EXT_OP_PAINT_BUDGET = 34u,
    ZROWUI_EXT_OP_RETAIN_PREVIOUS = 35u,
    ZROWUI_EXT_OP_FILL_RECT = 36u,
    ZROWUI_EXT_OP_FILL_RECTS = 37u,
    ZROWUI_EXT_OP_DRAW_CELLS = 38u,
    ZROWUI_EXT_OP_DRAW_PATH = 39u,
    ZROWUI_EXT_OP_LAYOUT_CREATE = 40u,
    ZROWUI_EXT_OP_LAYOUT_DESTROY = 41u,
    ZROWUI_EXT_OP_SHAPE = 42u,
    ZROWUI_EXT_OP_SCOPE_VALIDATE_LAYOUT = 43u,
    ZROWUI_EXT_OP_DRAW_LAYOUT = 44u,
    ZROWUI_EXT_OP_LAYOUT_VIEW = 45u,
    ZROWUI_EXT_OP_ESTIMATE_LAYOUT_DRAW = 46u,
    ZROWUI_EXT_OP_LAYOUT_LINE_AT_Y = 47u,
    ZROWUI_EXT_OP_LAYOUT_CARET_RECT = 48u,
    ZROWUI_EXT_OP_LAYOUT_HIT = 49u,
    ZROWUI_EXT_OP_LAYOUT_MOVE_VISUAL = 50u,
    ZROWUI_EXT_OP_LAYOUT_MOVE_LINE = 51u,
    ZROWUI_EXT_OP_LAYOUT_SELECTION_RECTS = 52u,
    ZROWUI_EXT_OP_LAYOUT_VALIDATE_COLOR_RUNS = 53u,
    ZROWUI_EXT_OP_LAYOUT_OWNED_BYTES = 54u,
    ZROWUI_EXT_OP_DRAW_LAYOUTS = 55u,
    ZROWUI_EXT_OP_SCOPE_VALIDATE_LAYOUTS = 56u,
    ZROWUI_EXT_OP_SCOPE_LAYOUT_EPOCH = 57u,
    ZROWUI_EXT_OP_SCOPE_VALIDATE_LAYOUTS_EPOCH = 58u,
    ZROWUI_EXT_OP_ATTACH_WITH_OPTIONS = 59u,
    ZROWUI_EXT_OP_DECLARE_PAINT_STABLE = 60u
};

/* Wake & owner-resolution table (C11 lock-free atomics; safe from any OS thread). */
int32_t zrowui_ext_tramp_wake_alloc(
    uint64_t identity,
    uint64_t target,
    uint64_t notify_fn,
    uint64_t notify_ctx,
    uint32_t *out_slot,
    uint32_t *out_gen
);
void zrowui_ext_tramp_wake_release(uint32_t slot, uint32_t generation);
int32_t zrowui_ext_tramp_wake_signal(uint32_t slot, uint32_t generation);
int32_t zrowui_ext_tramp_wake_take(uint32_t slot, uint32_t generation);
int32_t zrowui_ext_tramp_wake_resolve(
    uint32_t slot,
    uint64_t identity,
    uint64_t *out_target,
    uint32_t *out_owned_elsewhere
);
uint32_t zrowui_ext_tramp_wake_live_count(void);
uint64_t zrowui_ext_tramp_wake_notify_count(uint32_t slot);
int32_t zrowui_ext_tramp_wake_test_mark(uint32_t slot, uint32_t generation);
int32_t zrowui_ext_tramp_wake_signal_off_thread(uint32_t slot, uint32_t generation);
int32_t zrowui_ext_tramp_validate_off_thread(
    uint64_t host_api_ptr,
    uint64_t identity,
    uint32_t generation,
    uint32_t slot
);

/* Host API table access & callback registration. */
uint64_t zrowui_ext_tramp_host_api(void);
uint32_t zrowui_ext_tramp_host_api_size(void);
uint32_t zrowui_ext_tramp_host_api_populated_count(void);
void zrowui_ext_tramp_set_dispatch(uint64_t dispatch_fn, uint64_t user);
int32_t zrowui_ext_tramp_set_slot_dispatch(
    uint32_t slot,
    uint32_t generation,
    uint64_t dispatch_fn,
    uint64_t user
);
uint64_t zrowui_ext_tramp_next_identity(void);
uint64_t zrowui_ext_tramp_host_wake_fn(void);
int32_t zrowui_ext_tramp_call_host_wake(uint32_t slot, uint32_t generation);

/* Filesystem policy helpers for dyn_loader. */
int32_t zrowui_ext_tramp_path_kind(const uint8_t *path, size_t path_len);
int32_t zrowui_ext_tramp_canonical_path(
    const uint8_t *path,
    size_t path_len,
    uint8_t *out,
    size_t out_cap,
    uint32_t *out_len
);
int32_t zrowui_ext_tramp_bundle_frameworks(
    uint8_t *out,
    size_t out_cap,
    uint32_t *out_len
);

/* Extension entry & safe module header inspection (never reads past prefix.size). */
uint64_t zrowui_ext_tramp_call_entry(
    uint64_t entry_fn,
    uint16_t host_major,
    uint16_t host_minor,
    int32_t *out_status
);
int32_t zrowui_ext_tramp_read_module_info(
    uint64_t mod_ptr,
    uint32_t *out_words,
    size_t words_cap,
    uint8_t *out_ns,
    size_t ns_cap,
    uint32_t *out_ns_len,
    uint64_t *out_ext_id
);

/* Dispatch wrappers for all 12 zrowui_ext_module hooks (avoids @indirect in Blood). */
int32_t zrowui_ext_tramp_call_create(
    uint64_t mod_ptr,
    uint64_t host_api_ptr,
    uint64_t identity,
    uint32_t generation,
    uint32_t ctx_slot,
    uint32_t wake_slot,
    uint32_t wake_gen,
    uint64_t *out_state
);
void zrowui_ext_tramp_call_quiesce(uint64_t mod_ptr, uint64_t state_ptr);
int32_t zrowui_ext_tramp_call_release(uint64_t mod_ptr, uint64_t state_ptr);
void zrowui_ext_tramp_call_tick(uint64_t mod_ptr, uint64_t state_ptr, uint32_t budget);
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
);
void zrowui_ext_tramp_call_io_ready(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint32_t token_index,
    uint32_t token_gen,
    uint32_t kind
);
int32_t zrowui_ext_tramp_call_attachment_prepare(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t scope_ptr
);
int32_t zrowui_ext_tramp_call_attachment_paint(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t scope_ptr
);
int32_t zrowui_ext_tramp_call_attachment_input(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t scope_ptr,
    const uint8_t *event_bytes,
    size_t event_len,
    uint8_t *reply_bytes,
    size_t reply_len
);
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
);
void zrowui_ext_tramp_call_on_wake(uint64_t mod_ptr, uint64_t state_ptr);
int32_t zrowui_ext_tramp_call_attachment_text(
    uint64_t mod_ptr,
    uint64_t state_ptr,
    uint64_t scope_ptr,
    uint32_t max_lines,
    uint32_t max_line_bytes,
    uint32_t max_bytes,
    uint64_t sink_ptr
);

/* Dispatch wrappers for with_attachment and ExtTextSink C callbacks. */
void zrowui_ext_tramp_call_with_attachment_cb(
    uint64_t cb_ptr,
    uint64_t user_ptr,
    uint64_t scope_ptr
);
int32_t zrowui_ext_tramp_call_text_sink_line(
    uint64_t sink_ptr,
    const uint8_t *bytes,
    size_t len
);
int32_t zrowui_ext_tramp_call_text_sink_cursor(
    uint64_t sink_ptr,
    uint32_t line,
    uint32_t column
);
int32_t zrowui_ext_tramp_call_text_sink_secret(uint64_t sink_ptr);

/* ABI layout check helper (returns 0 on exact ABI 1.5 match). */
int32_t zrowui_ext_tramp_verify_abi_layout(void);

#ifdef __cplusplus
}
#endif

#endif
