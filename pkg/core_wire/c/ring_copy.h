#ifndef ZROWUI_CORE_WIRE_RING_COPY_H
#define ZROWUI_CORE_WIRE_RING_COPY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Copies `src_len` bytes from `src` into the power-of-two ring buffer `[base_ptr, base_ptr + ring_size)`,
// wrapping at `offset & (ring_size - 1)`. Returns 0 on success, -1 on invalid arguments.
int32_t zrowui_cw_ring_write_wrap(
    uint64_t base_ptr,
    uint32_t ring_size,
    uint32_t offset,
    const uint8_t *src,
    size_t src_len
);

// Reads `dst_len` bytes out of the power-of-two ring buffer `[base_ptr, base_ptr + ring_size)`,
// wrapping at `offset & (ring_size - 1)`. Intended for verification/tests; native never reads the ring in production.
int32_t zrowui_cw_ring_read_wrap(
    uint64_t base_ptr,
    uint32_t ring_size,
    uint32_t offset,
    uint8_t *dst,
    size_t dst_len
);

#ifdef __cplusplus
}
#endif

#endif
