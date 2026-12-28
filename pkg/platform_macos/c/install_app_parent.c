#include "install_app_parent_posix.h"
#include <unistd.h>
bool zr_app_parent_policy(uint32_t mode, uint32_t uid, uint32_t gid, uint32_t euid, uint32_t egid, const uint32_t *groups, size_t count) {
    if (!S_ISDIR(mode)) return false;
    if (uid == euid && !(mode & 0022)) return true;
    if (uid != 0 || (mode & 0002) || !(mode & 0020)) return false;
    if (gid == egid) return true;
    for (size_t i = 0; i < count; ++i) if (gid == groups[i]) return true;
    return false;
}
bool zr_app_parent_allowed_fields(uint32_t mode, uint32_t uid, uint32_t gid) {
    gid_t groups[1024];
    /* Use the process credential groups that the kernel enforces for writes, not
     * Darwin's live directory-service membership (_DARWIN_C_SOURCE redirects
     * getgroups to getgroups$DARWIN_EXTSN). All targets compile this file with
     * strict C11 and without _DARWIN_C_SOURCE, binding the credential-list symbol. */
    int count = getgroups(1024, groups);
    if (count < 0) return false;
    return zr_app_parent_policy(mode, uid, gid, geteuid(), getegid(), groups, (size_t)count);
}
bool zr_app_parent_allowed(const struct stat *info) {
    return zr_app_parent_allowed_fields(info->st_mode, info->st_uid, info->st_gid);
}
