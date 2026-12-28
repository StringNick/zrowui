#ifndef ZROWUI_FFI_SHIMS_OBJC_PROBE_H
#define ZROWUI_FFI_SHIMS_OBJC_PROBE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int32_t zrowui_shim_objc_metal_ok(void);
uint64_t zrowui_shim_objc_metal_device_name(uint8_t *out, uint64_t out_cap);
int32_t zrowui_shim_objc_os_version(int32_t *out_major, int32_t *out_minor, int32_t *out_patch);
int32_t zrowui_shim_objc_frameworks_ok(void);

#ifdef __cplusplus
}
#endif

#endif
