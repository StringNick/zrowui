#ifndef ZR_POSIX_INSTALL_APP_PARENT_H
#define ZR_POSIX_INSTALL_APP_PARENT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool zr_posix_app_parent_policy(uint32_t mode, uint32_t uid, uint32_t gid,
                                uint32_t euid, uint32_t egid,
                                const uint32_t *groups, size_t count);
bool zr_posix_app_parent_allowed_fields(uint32_t mode, uint32_t uid, uint32_t gid);
#endif
