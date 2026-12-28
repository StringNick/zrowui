#ifndef ZROWUI_ROOT_ABI_HANDLES_H
#define ZROWUI_ROOT_ABI_HANDLES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Generational, mutex-protected context slot table.
// Separates creator-thread-pinned EngineContext (`engine_box_raw`) from
// cross-thread Shared Queue (`queue_box_raw`) so worker threads calling
// `zrowui_submit_async` never deadlock against the main thread or trigger
// wrong-thread panics in Blood's `std.hot` handle table.
uint64_t zr_abi_ctx_alloc(uint64_t engine_box_raw, uint64_t queue_box_raw);
uint64_t zr_abi_ctx_engine_box(const uint8_t *ctx_ptr);
int32_t zr_abi_ctx_engine_box_checked(const uint8_t *ctx_ptr, uint64_t *out_box);
void zr_abi_ctx_mark_poisoned(const uint8_t *ctx_ptr);
void zr_abi_ctx_set_live_nodes(const uint8_t *ctx_ptr, uint32_t live_nodes);
uint32_t zr_abi_ctx_live_nodes(const uint8_t *ctx_ptr);
uint64_t zr_abi_ctx_begin_queue(const uint8_t *ctx_ptr);
void zr_abi_ctx_end_queue(const uint8_t *ctx_ptr);
int32_t zr_abi_ctx_is_creator(const uint8_t *ctx_ptr);
int32_t zr_abi_ctx_begin_destroy(uint8_t *ctx_ptr, uint64_t *out_engine_box, uint64_t *out_queue_box);
void zr_abi_ctx_finish_destroy(uint8_t *ctx_ptr);

// Process-wide extension LoaderRegistry box slot (mutex-protected).
void zr_abi_ext_loader_lock(void);
uint64_t zr_abi_ext_loader_get(void);
void zr_abi_ext_loader_set(uint64_t raw_box);
void zr_abi_ext_loader_unlock(void);

// Per-context worker attachment bookkeeping (safe across threads).
int32_t zr_abi_ctx_worker_attach(const uint8_t *ctx_ptr);
int32_t zr_abi_ctx_worker_detach(void);
int32_t zr_abi_ctx_worker_clean_exit(const uint8_t *ctx_ptr);

// Process-wide PDF handle slot table storing opaque `uint64_t` box handles.
uint64_t zr_abi_pdf_alloc(uint64_t doc_box_raw);
uint64_t zr_abi_pdf_get(uint32_t index, uint32_t generation);
uint64_t zr_abi_pdf_remove(uint32_t index, uint32_t generation);
uint32_t zr_abi_pdf_live_count(void);

// Process-wide quit/reload/loop state flags (atomic, lock-free).
void zr_abi_reload_request(uint32_t kind);
uint32_t zr_abi_reload_take(void);
void zr_abi_loop_stop_request(const uint8_t *ctx_ptr);
int32_t zr_abi_loop_stop_pending(const uint8_t *ctx_ptr);
uint64_t zr_abi_loop_on_trigger_fn(void);
uint64_t zr_abi_loop_on_wake_fn(void);
void zr_abi_loop_reset_outcome(const uint8_t *ctx_ptr);
void zr_abi_loop_take_outcome(const uint8_t *ctx_ptr, uint32_t *out_reason, uint32_t *out_signal);
void zr_abi_quit_handler_set(const uint8_t *ctx_ptr, uint32_t enabled);
uint32_t zr_abi_quit_handler_get(const uint8_t *ctx_ptr);

// Process-wide app counters blob (small bounded snapshot, mutex-protected).
int32_t zr_abi_app_counters_set(const uint8_t *ptr, size_t len);
int32_t zr_abi_app_counters_get(uint8_t *out_ptr, uint32_t cap, uint32_t *out_len);

// NULL-safe raw pointer conversion & typed read/write helpers.
const uint8_t *zr_abi_addr_to_ptr(uint64_t addr);
uint8_t *zr_abi_addr_to_mut_ptr(uint64_t addr);
uint64_t zr_abi_ptr_to_addr(const uint8_t *ptr);
uint64_t zr_abi_mut_ptr_to_addr(uint8_t *ptr);
const uint8_t *zr_abi_slice_ptr(const uint8_t *src, size_t len);
uint8_t *zr_abi_slice_mut_ptr(uint8_t *src, size_t len);

int32_t zr_abi_read_u32(const uint8_t *ptr, uint32_t byte_off, uint32_t *out_val);
int32_t zr_abi_read_u64(const uint8_t *ptr, uint32_t byte_off, uint64_t *out_val);
int32_t zr_abi_write_u8(uint8_t *ptr, uint32_t byte_off, uint8_t val);
int32_t zr_abi_write_u16(uint8_t *ptr, uint32_t byte_off, uint16_t val);
int32_t zr_abi_write_u32(uint8_t *ptr, uint32_t byte_off, uint32_t val);
int32_t zr_abi_write_i32(uint8_t *ptr, uint32_t byte_off, int32_t val);
int32_t zr_abi_write_u64(uint8_t *ptr, uint32_t byte_off, uint64_t val);
int32_t zr_abi_write_f32(uint8_t *ptr, uint32_t byte_off, float val);
int32_t zr_abi_write_f64(uint8_t *ptr, uint32_t byte_off, double val);
int32_t zr_abi_zero(uint8_t *ptr, uint32_t byte_len);

// Native macOS media handle table (keyed by generational (ctx_ptr, idx, gen), mutex-protected).
int32_t zr_abi_media_put(const uint8_t *ctx_ptr, uint32_t idx, uint32_t gen, uint32_t is_stream, uint64_t raw_handle);
int32_t zr_abi_media_get(const uint8_t *ctx_ptr, uint32_t idx, uint32_t gen, uint32_t *out_is_stream, uint64_t *out_handle);
int32_t zr_abi_media_take(const uint8_t *ctx_ptr, uint32_t idx, uint32_t gen, uint32_t *out_is_stream, uint64_t *out_handle);
int32_t zr_abi_media_drain_ctx(const uint8_t *ctx_ptr, uint32_t *out_is_stream, uint64_t *out_handle);

int32_t zr_abi_copy_in(const uint8_t *src, uint32_t len, uint8_t *dst, size_t dst_len);
int32_t zr_abi_copy_out(const uint8_t *src, size_t src_len, uint8_t *dst, uint32_t dst_cap);
int32_t zr_abi_copy_in_u32(const uint8_t *src, uint32_t word_count, uint32_t *dst, size_t dst_words);
int32_t zr_abi_copy_out_f32(const float *src, size_t src_floats, uint8_t *dst, uint32_t dst_floats);

// Monotonic clock & thread id helpers.
uint64_t zr_abi_monotonic_ns(void);
uint64_t zr_abi_current_tid(void);

#ifdef __cplusplus
}
#endif

#endif
