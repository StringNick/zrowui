#include <stdint.h>

static uint64_t g_zrowui_wasm_slot = 0u;

uint64_t zrowui_wasm_slot_get(void) {
    return g_zrowui_wasm_slot;
}

void zrowui_wasm_slot_set(uint64_t handle) {
    g_zrowui_wasm_slot = handle;
}
