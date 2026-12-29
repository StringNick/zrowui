// Internal C/ObjC shims for contextless macOS OS services (`platform/macos/os.zig`).
// Hidden visibility; not part of the public C ABI (`packages/native/include/zrowui.h`).
#ifndef ZROWUI_MACOS_OS_INTERNAL_H
#define ZROWUI_MACOS_OS_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    ZOS_OK = 0,
    ZOS_INVALID_ARG = 1,
    ZOS_TOO_LARGE = 2,
    ZOS_NO_MEMORY = 3,
    ZOS_LIMIT = 4,
    ZOS_UNAVAILABLE = 5,
    ZOS_FAILED = 6,
    ZOS_NOT_FOUND = 7,
    ZOS_EXISTS = 8,
    ZOS_DENIED = 9,
};

int32_t zos_trash_move_one(
    const uint8_t *path, uint32_t path_len,
    uint8_t **out_path, uint32_t *out_path_len);

int32_t zos_file_rename_exclusive(
    const uint8_t *from, uint32_t from_len,
    const uint8_t *to, uint32_t to_len);

int32_t zos_file_open(
    const uint8_t *target, uint32_t target_len,
    bool is_path,
    const uint8_t *with_app, uint32_t with_len);

int32_t zos_file_reveal(const uint8_t *path, uint32_t path_len);

#endif
