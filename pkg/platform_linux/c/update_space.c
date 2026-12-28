/* Internal Linux adapter: libc owns the statvfs layout; no structure crosses into Zig. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <sys/statvfs.h>

/* 0: success, 1: invalid input/statvfs failure, 2: multiplication overflow. */
int zr_update_space_blocks(uint64_t blocks, uint64_t block_size, uint64_t *out) {
    if (out == 0 || block_size == 0) return 1;
    if (blocks > UINT64_MAX / block_size) return 2;
    *out = blocks * block_size;
    return 0;
}

int zr_update_space_available(int fd, uint64_t *out) {
    if (out == 0) return 1;
    struct statvfs info;
    if (fstatvfs(fd, &info) != 0) return 1;
    uint64_t unit = info.f_frsize != 0 ? (uint64_t)info.f_frsize : (uint64_t)info.f_bsize;
    if (unit == 0 || info.f_bavail > info.f_blocks) return 1;
    return zr_update_space_blocks((uint64_t)info.f_bavail, unit, out);
}
