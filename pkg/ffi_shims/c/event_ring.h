#ifndef ZROWUI_FFI_SHIMS_EVENT_RING_H
#define ZROWUI_FFI_SHIMS_EVENT_RING_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZROWUI_EVENT_RING_BYTES (256u * 1024u)

int32_t zrowui_shim_event_ring_create(uint64_t *out_handle);
void zrowui_shim_event_ring_destroy(uint64_t handle);
uint64_t zrowui_shim_event_ring_base_ptr(uint64_t handle);
uint32_t zrowui_shim_event_ring_size(uint64_t handle);
int32_t zrowui_shim_event_ring_read_fd(uint64_t handle);
int32_t zrowui_shim_event_ring_take_read_fd(uint64_t handle);
int32_t zrowui_shim_event_ring_ring_doorbell(uint64_t handle);
int32_t zrowui_shim_event_ring_drain_doorbell(uint64_t handle);
int32_t zrowui_shim_event_ring_shutdown_write(uint64_t handle);
int32_t zrowui_shim_event_ring_write_u32(uint64_t handle, uint32_t offset, uint32_t value);
uint64_t zrowui_shim_event_ring_guard_addr(uint64_t handle, uint32_t which);
uint64_t zrowui_shim_event_ring_page_size(void);

#ifdef __cplusplus
}
#endif

#endif
