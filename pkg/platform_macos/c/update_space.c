// Internal macOS adapter: libc owns the statfs layout; no structure crosses into Zig.
#include <stdint.h>
#include <sys/mount.h>

// 0: success, 1: invalid input/statfs failure, 2: multiplication overflow.
int zr_update_space_blocks(uint64_t blocks, uint64_t block_size, uint64_t *out) {
    if (out == 0 || block_size == 0) return 1;
    if (blocks > UINT64_MAX / block_size) return 2;
    *out = blocks * block_size;
    return 0;
}

int zr_update_space_available(int fd, uint64_t *out) {
    if (out == 0) return 1;
    struct statfs info;
    if (fstatfs(fd, &info) != 0) return 1;
    // Refuse anomalous or wrapped availability rather than turning it into a huge allowance.
    if (info.f_bavail > info.f_blocks) return 1;
    return zr_update_space_blocks((uint64_t)info.f_bavail, (uint64_t)info.f_bsize, out);
}
