#ifndef ZROWUI_FFI_SHIMS_DL_SHIM_H
#define ZROWUI_FFI_SHIMS_DL_SHIM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZROWUI_DL_FLAG_GLOBAL   (1u << 0)
#define ZROWUI_DL_FLAG_NODELETE (1u << 1)
#define ZROWUI_DL_FLAG_NOLOAD   (1u << 2)
#define ZROWUI_DL_FLAG_FIRST    (1u << 3)
#define ZROWUI_DL_FLAG_LAZY     (1u << 4)

int32_t zrowui_shim_dl_open(const uint8_t *path, size_t path_len, uint32_t flags, uint64_t *out_handle);
int32_t zrowui_shim_dl_open_self(uint32_t flags, uint64_t *out_handle);
void zrowui_shim_dl_close(uint64_t handle);
uint64_t zrowui_shim_dl_sym(uint64_t handle, const uint8_t *name, size_t name_len);
uint64_t zrowui_shim_dl_sym_default(const uint8_t *name, size_t name_len);
int32_t zrowui_shim_dl_pin_self(void);
uint64_t zrowui_shim_dl_self_anchor(void);
size_t zrowui_shim_dl_last_error(uint8_t *out, size_t out_cap);

uint32_t zrowui_shim_call_u32_void(uint64_t fn_ptr);
uint64_t zrowui_shim_call_u64_u64(uint64_t fn_ptr, uint64_t a0);
int32_t zrowui_shim_call_i32_u64_u64(uint64_t fn_ptr, uint64_t a0, uint64_t a1);
int32_t zrowui_shim_call_i32_vtable(uint64_t vtable_ptr, uint32_t slot_index, uint64_t ctx, uint64_t a0, uint64_t a1);
int32_t zrowui_shim_call_i32_vtable_bounded(uint64_t vtable_ptr, uint32_t table_bytes, uint32_t slot_index, uint64_t ctx, uint64_t a0, uint64_t a1);

int32_t zrowui_shim_dl_image_id_of_addr(uint64_t addr, uint8_t *out, size_t out_cap, uint32_t *out_len);
int32_t zrowui_shim_dl_file_id(const uint8_t *path, size_t path_len, uint8_t *out, size_t out_cap, uint32_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
