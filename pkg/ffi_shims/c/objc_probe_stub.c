#include "objc_probe.h"

int32_t zrowui_shim_objc_metal_ok(void) {
    return 0;
}

uint64_t zrowui_shim_objc_metal_device_name(uint8_t *out, uint64_t out_cap) {
    (void)out;
    (void)out_cap;
    return 0;
}

int32_t zrowui_shim_objc_os_version(int32_t *out_major, int32_t *out_minor, int32_t *out_patch) {
    if (out_major != 0) {
        *out_major = 0;
    }
    if (out_minor != 0) {
        *out_minor = 0;
    }
    if (out_patch != 0) {
        *out_patch = 0;
    }
    return -1;
}

int32_t zrowui_shim_objc_frameworks_ok(void) {
    return 0;
}
