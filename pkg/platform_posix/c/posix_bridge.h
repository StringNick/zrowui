// Self-contained POSIX syscall bridge for zrowui_platform_posix.
// Every exported symbol is prefixed with zr_posix_* to avoid Wave 4 linker collisions.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t dev;
    uint64_t ino;
    uint32_t mode;
    uint32_t nlink;
    uint32_t uid;
    uint32_t gid;
    int64_t size;
    int64_t mtime_sec;
    uint32_t mtime_nsec;
    uint32_t pad0;
    int64_t ctime_sec;
    uint32_t ctime_nsec;
    uint32_t pad1;
} ZrPosixStat;

// Process identity, errno, environment, entropy, clock, sleep.
int32_t zr_posix_errno(void);
int32_t zr_posix_is_eintr(int32_t err);
int32_t zr_posix_is_eagain(int32_t err);
int32_t zr_posix_is_enoent(int32_t err);
int32_t zr_posix_pid(void);
uint32_t zr_posix_uid(void);
uint32_t zr_posix_euid(void);
uint32_t zr_posix_gid(void);
uint32_t zr_posix_egid(void);
uint64_t zr_posix_getenv_copy(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap, int32_t *out_found);
void zr_posix_random_fill(uint8_t *out, size_t len);
uint64_t zr_posix_monotonic_ns(void);
void zr_posix_usleep(uint32_t usec);
uint64_t zr_posix_tmpdir_copy(uint8_t *out, size_t out_cap);

// Mode classification helpers (portable S_IS* macros from <sys/stat.h>).
int32_t zr_posix_is_dir_mode(uint32_t mode);
int32_t zr_posix_is_reg_mode(uint32_t mode);
int32_t zr_posix_is_lnk_mode(uint32_t mode);
int32_t zr_posix_is_fifo_mode(uint32_t mode);

// Descriptor open/lifecycle/checks.
int32_t zr_posix_openat_ro_dir(int32_t dir_fd, const uint8_t *name, size_t name_len);
int32_t zr_posix_openat_ro_file(int32_t dir_fd, const uint8_t *name, size_t name_len, int32_t nonblock, int32_t nofollow);
int32_t zr_posix_clear_nonblock(int32_t fd);
int32_t zr_posix_openat_wronly_create_excl(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode, int32_t nofollow);
int32_t zr_posix_openat_rw_create_excl(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode);
int32_t zr_posix_openat_wronly_trunc(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode);
int32_t zr_posix_open_append(const uint8_t *path, size_t path_len, uint32_t mode);
int32_t zr_posix_open_ro_path(const uint8_t *path, size_t path_len);
int32_t zr_posix_close(int32_t fd);
int32_t zr_posix_fsync(int32_t fd);
int32_t zr_posix_fchmod(int32_t fd, uint32_t mode);
int64_t zr_posix_lseek(int32_t fd, int64_t offset, int32_t whence);
int32_t zr_posix_dup_cloexec(int32_t fd);
int32_t zr_posix_dup_readable_dir(int32_t fd);
int32_t zr_posix_is_fd_open(int32_t fd);
int32_t zr_posix_is_fd_cloexec(int32_t fd);
int32_t zr_posix_is_fd_nonblock(int32_t fd);
int32_t zr_posix_set_nonblock_cloexec(int32_t fd);

// Namespace mutations.
int32_t zr_posix_mkdirat(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode);
int32_t zr_posix_unlinkat(int32_t dir_fd, const uint8_t *name, size_t name_len, int32_t remove_dir);
int32_t zr_posix_renameat(int32_t old_dir, const uint8_t *old_name, size_t old_len,
                          int32_t new_dir, const uint8_t *new_name, size_t new_len);
int32_t zr_posix_symlinkat(const uint8_t *target, size_t target_len, int32_t dir_fd, const uint8_t *linkpath, size_t link_len);
int64_t zr_posix_readlinkat(int32_t dir_fd, const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap);
int32_t zr_posix_linkat(int32_t old_dir, const uint8_t *old_name, size_t old_len,
                        int32_t new_dir, const uint8_t *new_name, size_t new_len);
int32_t zr_posix_mkfifoat(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode);

// I/O and readiness.
int64_t zr_posix_read(int32_t fd, uint8_t *out, size_t out_len);
int64_t zr_posix_write(int32_t fd, const uint8_t *src, size_t src_len);
int64_t zr_posix_pread(int32_t fd, uint8_t *out, size_t out_len, int64_t offset);
int64_t zr_posix_pwrite(int32_t fd, const uint8_t *src, size_t src_len, int64_t offset);
int32_t zr_posix_poll_fd(int32_t fd, int32_t want_out, int32_t timeout_ms, int32_t *out_ready);
int32_t zr_posix_pipe(int32_t *out_fds, size_t out_fds_len);

// Normalized stat and directory iteration.
int32_t zr_posix_fstat(int32_t fd, ZrPosixStat *out);
int32_t zr_posix_fstatat(int32_t dir_fd, const uint8_t *name, size_t name_len, int32_t nofollow, ZrPosixStat *out);
uint64_t zr_posix_dir_open(int32_t duped_dir_fd);
int32_t zr_posix_dir_next(uint64_t dir_h, uint8_t *out_name, size_t out_cap, uint64_t *out_len, uint32_t *out_type);
int32_t zr_posix_dir_close(uint64_t dir_h);

// Advisory flock (0=ok, 1=invalid, 2=busy, 3=failed).
int32_t zr_posix_flock_try_exclusive(int32_t fd);

// Socketpair wake channel (CLOEXEC both ends, nonblock + no SIGPIPE on native end).
int32_t zr_posix_channel_open(int32_t *out_native_fd, int32_t *out_worker_fd);
int64_t zr_posix_channel_write(int32_t native_fd, const uint8_t *src, size_t src_len, int32_t *out_kind);
void zr_posix_channel_shutdown_write(int32_t native_fd);
int32_t zr_posix_channel_close(int32_t fd);
int64_t zr_posix_channel_read(int32_t worker_fd, uint8_t *out, size_t out_len);

// Free-space preflight (0=ok, 1=invalid/statfs failure, 2=overflow).
int32_t zr_posix_space_blocks(uint64_t blocks, uint64_t block_size, uint64_t *out);
int32_t zr_posix_space_available(int32_t fd, uint64_t *out);

// Raw address-range validation helpers.
int32_t zr_posix_span_valid(uint64_t ptr, uint64_t len);
int32_t zr_posix_spans_overlap(uint64_t a_ptr, uint64_t a_len, uint64_t b_ptr, uint64_t b_len);

// Optional raw memory helpers for zero-copy ABI adapters (bounds-checked in callers).
void zr_posix_mem_read_raw(uint64_t ptr, uint8_t *dst, size_t dst_len);
void zr_posix_mem_write_raw(uint64_t ptr, const uint8_t *src, size_t src_len);
