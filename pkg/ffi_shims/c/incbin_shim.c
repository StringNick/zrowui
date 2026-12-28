#ifndef __wasm__
#include "incbin_shim.h"

#include <string.h>

// The way of tools/embed_c.py: no inline assembly where the compiler knows `#embed`.
#ifdef __has_embed
#ifdef __clang__
#pragma clang diagnostic ignored "-Wc23-extensions"
#endif
static const uint8_t zrowui_shim_probe_asset_start[] __attribute__((aligned(16))) = {
#embed "probe_asset.bin"
};
#define zrowui_shim_probe_asset_end (zrowui_shim_probe_asset_start + sizeof(zrowui_shim_probe_asset_start))
#else
extern const uint8_t zrowui_shim_probe_asset_start[];
extern const uint8_t zrowui_shim_probe_asset_end[];
#endif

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

#ifndef __has_embed
// Embedded binary asset via .incbin (resolved through package.blood include_dirs: ["c"]).
// Kept at the end of the TU so subsequent C code is never emitted into a const section.
__asm__(
#if defined(__APPLE__)
    ".section __TEXT,__const\n"
    ".p2align 4\n"
    ".globl _zrowui_shim_probe_asset_start\n"
    ".globl _zrowui_shim_probe_asset_end\n"
    "_zrowui_shim_probe_asset_start:\n"
    ".incbin \"probe_asset.bin\"\n"
    "_zrowui_shim_probe_asset_end:\n"
#elif defined(_WIN32)
    ".pushsection .rdata,\"dr\"\n"
    ".p2align 4\n"
    ".globl zrowui_shim_probe_asset_start\n"
    ".globl zrowui_shim_probe_asset_end\n"
    "zrowui_shim_probe_asset_start:\n"
    ".incbin \"probe_asset.bin\"\n"
    "zrowui_shim_probe_asset_end:\n"
    ".popsection\n"
#else
    ".pushsection .rodata,\"a\"\n"
    ".p2align 4\n"
    ".globl zrowui_shim_probe_asset_start\n"
    ".globl zrowui_shim_probe_asset_end\n"
    "zrowui_shim_probe_asset_start:\n"
    ".incbin \"probe_asset.bin\"\n"
    "zrowui_shim_probe_asset_end:\n"
    ".popsection\n"
#endif
);
#endif
#endif
