#ifndef ZROWUI_FFI_SHIMS_INCBIN_SHIM_H
#define ZROWUI_FFI_SHIMS_INCBIN_SHIM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t zrowui_shim_incbin_ptr(void);
uint64_t zrowui_shim_incbin_len(void);
uint64_t zrowui_shim_incbin_copy(uint8_t *out, uint64_t out_cap);

#ifdef __cplusplus
}
#endif

#endif
