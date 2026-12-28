#ifndef ZR_INSTALL_APP_PARENT_H
#define ZR_INSTALL_APP_PARENT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
/* Shared implementation for Zig callers and C shims; exercised by a synthetic identity/mode matrix. */
bool zr_app_parent_policy(uint32_t mode, uint32_t uid, uint32_t gid, uint32_t euid, uint32_t egid, const uint32_t *groups, size_t count);
bool zr_app_parent_allowed(const struct stat *info);
bool zr_app_parent_allowed_fields(uint32_t mode, uint32_t uid, uint32_t gid);
#endif
