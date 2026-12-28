#include "ring_copy.h"

#ifdef __wasm__
static void cw_memcpy(uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = src[i];
    }
}
#else
#include <string.h>
#define cw_memcpy memcpy
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_ATOMICS__)
#include <stdatomic.h>
#define ZROWUI_CW_RELEASE_FENCE() atomic_thread_fence(memory_order_release)
#else
#define ZROWUI_CW_RELEASE_FENCE() ((void)0)
#endif
#endif
#ifndef ZROWUI_CW_RELEASE_FENCE
#define ZROWUI_CW_RELEASE_FENCE() ((void)0)
#endif

static int is_pow2_u32(uint32_t v) {
    return v != 0u && (v & (v - 1u)) == 0u;
}

int32_t zrowui_cw_ring_write_wrap(
    uint64_t base_ptr,
    uint32_t ring_size,
    uint32_t offset,
    const uint8_t *src,
    size_t src_len
) {
    if (base_ptr == 0u || !is_pow2_u32(ring_size) || src_len > (size_t)ring_size) {
        return -1;
    }
    if (src_len == 0u) {
        return 0;
    }
    if (src == NULL) {
        return -1;
    }
    uint8_t *dst = (uint8_t *)(uintptr_t)base_ptr;
    uint32_t mask = ring_size - 1u;
    uint32_t at = offset & mask;
    size_t tail = (size_t)(ring_size - at);
    size_t first = (src_len < tail) ? src_len : tail;
    cw_memcpy(dst + at, src, first);
    if (src_len > first) {
        cw_memcpy(dst, src + first, src_len - first);
    }
    ZROWUI_CW_RELEASE_FENCE();
    return 0;
}

int32_t zrowui_cw_ring_read_wrap(
    uint64_t base_ptr,
    uint32_t ring_size,
    uint32_t offset,
    uint8_t *dst,
    size_t dst_len
) {
    if (base_ptr == 0u || !is_pow2_u32(ring_size) || dst_len > (size_t)ring_size) {
        return -1;
    }
    if (dst_len == 0u) {
        return 0;
    }
    if (dst == NULL) {
        return -1;
    }
    const uint8_t *src = (const uint8_t *)(uintptr_t)base_ptr;
    uint32_t mask = ring_size - 1u;
    uint32_t at = offset & mask;
    size_t tail = (size_t)(ring_size - at);
    size_t first = (dst_len < tail) ? dst_len : tail;
    cw_memcpy(dst, src + at, first);
    if (dst_len > first) {
        cw_memcpy(dst + first, src, dst_len - first);
    }
    return 0;
}
