#ifndef ZROWUI_FFI_SHIMS_THREAD_SHIM_H
#define ZROWUI_FFI_SHIMS_THREAD_SHIM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int32_t zrowui_shim_thread_spawn(
    uint64_t enter_fn,
    uint64_t entry_fn,
    uint64_t leave_fn,
    uint64_t ctx,
    uint64_t stack_bytes,
    uint64_t *out_handle
);
int32_t zrowui_shim_thread_join(uint64_t handle, uint64_t *out_ret);
int32_t zrowui_shim_thread_detach(uint64_t handle);
int32_t zrowui_shim_thread_is_main(void);
uint64_t zrowui_shim_thread_self_id(void);
uint64_t zrowui_shim_monotonic_ns(void);
void zrowui_shim_log(const uint8_t *text, size_t len);

uint64_t zrowui_shim_unfair_lock_create(void);
void zrowui_shim_unfair_lock_destroy(uint64_t handle);
void zrowui_shim_unfair_lock_lock(uint64_t handle);
int32_t zrowui_shim_unfair_lock_trylock(uint64_t handle);
void zrowui_shim_unfair_lock_unlock(uint64_t handle);

uint64_t zrowui_shim_mutex_create(void);
void zrowui_shim_mutex_destroy(uint64_t handle);
int32_t zrowui_shim_mutex_lock(uint64_t handle);
int32_t zrowui_shim_mutex_trylock(uint64_t handle);
int32_t zrowui_shim_mutex_unlock(uint64_t handle);

uint64_t zrowui_shim_cond_create(void);
void zrowui_shim_cond_destroy(uint64_t handle);
int32_t zrowui_shim_cond_wait(uint64_t cond_handle, uint64_t mutex_handle);
int32_t zrowui_shim_cond_timedwait_ns(uint64_t cond_handle, uint64_t mutex_handle, uint64_t timeout_ns);
int32_t zrowui_shim_cond_signal(uint64_t cond_handle);
int32_t zrowui_shim_cond_broadcast(uint64_t cond_handle);

#ifdef __cplusplus
}
#endif

#endif
