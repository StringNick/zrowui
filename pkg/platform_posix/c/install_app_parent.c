#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // gid_t and getgroups, which -std=c11 hides
#endif
// Strict C11 without _DARWIN_C_SOURCE so getgroups() resolves to the kernel credential list.
#include "install_app_parent.h"
#include <sys/stat.h>
#include <unistd.h>

bool zr_posix_app_parent_policy(uint32_t mode, uint32_t uid, uint32_t gid,
                                uint32_t euid, uint32_t egid,
                                const uint32_t *groups, size_t count) {
    if (!S_ISDIR(mode)) return false;
    if (uid == euid && !(mode & 0022u)) return true;
    if (uid != 0u || (mode & 0002u) || !(mode & 0020u)) return false;
    if (gid == egid) return true;
    if (!groups && count != 0u) return false;
    for (size_t i = 0; i < count; ++i) {
        if (gid == groups[i]) return true;
    }
    return false;
}

bool zr_posix_app_parent_allowed_fields(uint32_t mode, uint32_t uid, uint32_t gid) {
    gid_t groups[1024];
    int count = getgroups(1024, groups);
    if (count < 0) return false;
    uint32_t g32[1024];
    for (int i = 0; i < count; ++i) g32[i] = (uint32_t)groups[i];
    return zr_posix_app_parent_policy(mode, uid, gid, (uint32_t)geteuid(), (uint32_t)getegid(), g32, (size_t)count);
}
