#ifndef __wasm__
#include "incbin_shim.h"

#include <string.h>

// Inline probe bytes (no #embed or inline assembly so every compiler, including Android NDK 26-28, compiles the same data).
static const uint8_t zrowui_shim_probe_asset_start[] __attribute__((aligned(16))) = {
    'Z', 'R', 'O', 'W', 'U', 'I', '_', 'I', 'N', 'C', 'B', 'I', 'N', '_', '0', '1',
};
#define zrowui_shim_probe_asset_end (zrowui_shim_probe_asset_start + sizeof(zrowui_shim_probe_asset_start))

uint64_t zrowui_shim_incbin_ptr(void) {
    return (uint64_t)(uintptr_t)zrowui_shim_probe_asset_start;
}

uint64_t zrowui_shim_incbin_len(void) {
    return (uint64_t)(zrowui_shim_probe_asset_end - zrowui_shim_probe_asset_start);
}

uint64_t zrowui_shim_incbin_copy(uint8_t *out, uint64_t out_cap) {
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    uint64_t n = zrowui_shim_incbin_len();
    if (out_cap < n) {
        n = out_cap;
    }
    memcpy(out, zrowui_shim_probe_asset_start, (size_t)n);
    return n;
}
#endif
