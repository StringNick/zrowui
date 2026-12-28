// Real POSIX syscall bridge for zrowui_platform_posix.
// Uses native <fcntl.h>, <sys/stat.h>, <sys/file.h>, <sys/socket.h>, <sys/mount.h>/<sys/statvfs.h>,
// <dirent.h>, <poll.h>, <unistd.h>, <errno.h>, <stdlib.h> — zero hardcoded OS flag constants!
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "posix_bridge.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/random.h>
#include <sys/vfs.h>
#endif

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0
#endif

static char *zr_dup_cstr(const uint8_t *s, size_t len) {
    if (!s && len > 0) return NULL;
    if (len > 0 && memchr(s, 0, len) != NULL) return NULL;
    char *p = (char *)malloc(len + 1u);
    if (!p) return NULL;
    if (len > 0) memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

static void zr_fill_stat(const struct stat *st, ZrPosixStat *out) {
    memset(out, 0, sizeof(*out));
    out->dev = (uint64_t)st->st_dev;
    out->ino = (uint64_t)st->st_ino;
    out->mode = (uint32_t)st->st_mode;
    out->nlink = (uint32_t)st->st_nlink;
    out->uid = (uint32_t)st->st_uid;
    out->gid = (uint32_t)st->st_gid;
    out->size = (int64_t)st->st_size;
#if defined(__APPLE__)
    out->mtime_sec = (int64_t)st->st_mtimespec.tv_sec;
    out->mtime_nsec = (uint32_t)st->st_mtimespec.tv_nsec;
    out->ctime_sec = (int64_t)st->st_ctimespec.tv_sec;
    out->ctime_nsec = (uint32_t)st->st_ctimespec.tv_nsec;
#else
    out->mtime_sec = (int64_t)st->st_mtim.tv_sec;
    out->mtime_nsec = (uint32_t)st->st_mtim.tv_nsec;
    out->ctime_sec = (int64_t)st->st_ctim.tv_sec;
    out->ctime_nsec = (uint32_t)st->st_ctim.tv_nsec;
#endif
}

int32_t zr_posix_errno(void) { return (int32_t)errno; }
int32_t zr_posix_is_eintr(int32_t err) { return err == EINTR ? 1 : 0; }
int32_t zr_posix_is_eagain(int32_t err) { return (err == EAGAIN || err == EWOULDBLOCK) ? 1 : 0; }
int32_t zr_posix_is_enoent(int32_t err) { return err == ENOENT ? 1 : 0; }
int32_t zr_posix_pid(void) { return (int32_t)getpid(); }
uint32_t zr_posix_uid(void) { return (uint32_t)getuid(); }
uint32_t zr_posix_euid(void) { return (uint32_t)geteuid(); }
uint32_t zr_posix_gid(void) { return (uint32_t)getgid(); }
uint32_t zr_posix_egid(void) { return (uint32_t)getegid(); }

uint64_t zr_posix_getenv_copy(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap, int32_t *out_found) {
    if (out_found) *out_found = 0;
    char *k = zr_dup_cstr(name, name_len);
    if (!k) return 0;
    const char *v = getenv(k);
    free(k);
    if (!v) return 0;
    if (out_found) *out_found = 1;
    size_t n = strlen(v);
    if (out && out_cap > 0) {
        size_t copy = n > out_cap ? out_cap : n;
        memcpy(out, v, copy);
    }
    return (uint64_t)n;
}

void zr_posix_random_fill(uint8_t *out, size_t len) {
    if (!out || len == 0) return;
#if defined(__APPLE__)
    arc4random_buf(out, len);
#elif defined(__linux__)
    size_t done = 0;
    while (done < len) {
        ssize_t n = getrandom(out + done, len - done, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            abort();
        }
        if (n == 0) abort();
        done += (size_t)n;
    }
#else
    abort();
#endif
}

uint64_t zr_posix_monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void zr_posix_usleep(uint32_t usec) {
    struct timespec req;
    req.tv_sec = (time_t)(usec / 1000000u);
    req.tv_nsec = (long)(usec % 1000000u) * 1000l;
    while (nanosleep(&req, &req) != 0 && errno == EINTR) {}
}

uint64_t zr_posix_tmpdir_copy(uint8_t *out, size_t out_cap) {
    const char *raw = getenv("TMPDIR");
    const char *dir = (raw && raw[0] == '/') ? raw : "/tmp";
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/') --n;
    if (out && out_cap > 0) {
        size_t copy = n > out_cap ? out_cap : n;
        memcpy(out, dir, copy);
    }
    return (uint64_t)n;
}

int32_t zr_posix_is_dir_mode(uint32_t mode) { return S_ISDIR(mode) ? 1 : 0; }
int32_t zr_posix_is_reg_mode(uint32_t mode) { return S_ISREG(mode) ? 1 : 0; }
int32_t zr_posix_is_lnk_mode(uint32_t mode) { return S_ISLNK(mode) ? 1 : 0; }
int32_t zr_posix_is_fifo_mode(uint32_t mode) { return S_ISFIFO(mode) ? 1 : 0; }

int32_t zr_posix_openat_ro_dir(int32_t dir_fd, const uint8_t *name, size_t name_len) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int fd = openat(dir_fd, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int saved = errno;
    free(p);
    errno = saved;
    return fd;
}

int32_t zr_posix_openat_ro_file(int32_t dir_fd, const uint8_t *name, size_t name_len, int32_t nonblock, int32_t nofollow) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int flags = O_RDONLY | O_CLOEXEC | (nonblock ? O_NONBLOCK : 0) | (nofollow ? O_NOFOLLOW : 0);
    int fd = openat(dir_fd, p, flags);
    int saved = errno;
    free(p);
    errno = saved;
    return fd;
}

int32_t zr_posix_openat_wronly_create_excl(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode, int32_t nofollow) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | (nofollow ? O_NOFOLLOW : 0);
    int fd = openat(dir_fd, p, flags, (mode_t)mode);
    int saved = errno;
    free(p);
    errno = saved;
    return fd;
}

int32_t zr_posix_openat_rw_create_excl(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int fd = openat(dir_fd, p, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, (mode_t)mode);
    int saved = errno;
    free(p);
    errno = saved;
    return fd;
}

int32_t zr_posix_openat_wronly_trunc(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int fd = openat(dir_fd, p, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, (mode_t)mode);
    int saved = errno;
    free(p);
    errno = saved;
    return fd;
}

int32_t zr_posix_open_append(const uint8_t *path, size_t path_len, uint32_t mode) {
    char *p = zr_dup_cstr(path, path_len);
    if (!p) { errno = EINVAL; return -1; }
    int fd = open(p, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, (mode_t)mode);
    int saved = errno;
    free(p);
    errno = saved;
    return fd;
}

int32_t zr_posix_open_ro_path(const uint8_t *path, size_t path_len) {
    char *p = zr_dup_cstr(path, path_len);
    if (!p) { errno = EINVAL; return -1; }
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    int saved = errno;
    free(p);
    errno = saved;
    return fd;
}

int32_t zr_posix_close(int32_t fd) { return close(fd); }
int32_t zr_posix_fsync(int32_t fd) { return fsync(fd); }
int32_t zr_posix_fchmod(int32_t fd, uint32_t mode) { return fchmod(fd, (mode_t)mode); }
int64_t zr_posix_lseek(int32_t fd, int64_t offset, int32_t whence) { return (int64_t)lseek(fd, (off_t)offset, whence); }
int32_t zr_posix_dup_cloexec(int32_t fd) { return fcntl(fd, F_DUPFD_CLOEXEC, 0); }

int32_t zr_posix_dup_readable_dir(int32_t fd) {
    if (fd < 0) return -1;
#if defined(__linux__)
    int reopened = openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (reopened >= 0) return reopened;
#endif
    return fcntl(fd, F_DUPFD_CLOEXEC, 0);
}

int32_t zr_posix_is_fd_open(int32_t fd) { return fcntl(fd, F_GETFD) != -1 ? 1 : 0; }

int32_t zr_posix_is_fd_cloexec(int32_t fd) {
    int flags = fcntl(fd, F_GETFD);
    return (flags >= 0 && (flags & FD_CLOEXEC) != 0) ? 1 : 0;
}

int32_t zr_posix_is_fd_nonblock(int32_t fd) {
    int flags = fcntl(fd, F_GETFL);
    return (flags >= 0 && (flags & O_NONBLOCK) != 0) ? 1 : 0;
}

int32_t zr_posix_set_nonblock_cloexec(int32_t fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return -1;
    int fd_fl = fcntl(fd, F_GETFD, 0);
    if (fd_fl < 0 || fcntl(fd, F_SETFD, fd_fl | FD_CLOEXEC) < 0) return -1;
    return 0;
}

int32_t zr_posix_mkdirat(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int rc = mkdirat(dir_fd, p, (mode_t)mode);
    int saved = errno;
    free(p);
    errno = saved;
    return rc;
}

int32_t zr_posix_unlinkat(int32_t dir_fd, const uint8_t *name, size_t name_len, int32_t remove_dir) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int rc = unlinkat(dir_fd, p, remove_dir ? AT_REMOVEDIR : 0);
    int saved = errno;
    free(p);
    errno = saved;
    return rc;
}

int32_t zr_posix_renameat(int32_t old_dir, const uint8_t *old_name, size_t old_len,
                          int32_t new_dir, const uint8_t *new_name, size_t new_len) {
    char *a = zr_dup_cstr(old_name, old_len);
    char *b = zr_dup_cstr(new_name, new_len);
    if (!a || !b) { free(a); free(b); errno = EINVAL; return -1; }
    int rc = renameat(old_dir, a, new_dir, b);
    int saved = errno;
    free(a);
    free(b);
    errno = saved;
    return rc;
}

int32_t zr_posix_symlinkat(const uint8_t *target, size_t target_len, int32_t dir_fd, const uint8_t *linkpath, size_t link_len) {
    char *t = zr_dup_cstr(target, target_len);
    char *l = zr_dup_cstr(linkpath, link_len);
    if (!t || !l) { free(t); free(l); errno = EINVAL; return -1; }
    int rc = symlinkat(t, dir_fd, l);
    int saved = errno;
    free(t);
    free(l);
    errno = saved;
    return rc;
}

int64_t zr_posix_readlinkat(int32_t dir_fd, const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    ssize_t n = readlinkat(dir_fd, p, (char *)out, out_cap);
    int saved = errno;
    free(p);
    errno = saved;
    return (int64_t)n;
}

int32_t zr_posix_linkat(int32_t old_dir, const uint8_t *old_name, size_t old_len,
                        int32_t new_dir, const uint8_t *new_name, size_t new_len) {
    char *a = zr_dup_cstr(old_name, old_len);
    char *b = zr_dup_cstr(new_name, new_len);
    if (!a || !b) { free(a); free(b); errno = EINVAL; return -1; }
    int rc = linkat(old_dir, a, new_dir, b, 0);
    int saved = errno;
    free(a);
    free(b);
    errno = saved;
    return rc;
}

int32_t zr_posix_mkfifoat(int32_t dir_fd, const uint8_t *name, size_t name_len, uint32_t mode) {
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    int rc = mkfifoat(dir_fd, p, (mode_t)mode);
    int saved = errno;
    free(p);
    errno = saved;
    return rc;
}

int64_t zr_posix_read(int32_t fd, uint8_t *out, size_t out_len) {
    return (int64_t)read(fd, out, out_len);
}

int64_t zr_posix_write(int32_t fd, const uint8_t *src, size_t src_len) {
    return (int64_t)write(fd, src, src_len);
}

int64_t zr_posix_pread(int32_t fd, uint8_t *out, size_t out_len, int64_t offset) {
    return (int64_t)pread(fd, out, out_len, (off_t)offset);
}

int64_t zr_posix_pwrite(int32_t fd, const uint8_t *src, size_t src_len, int64_t offset) {
    return (int64_t)pwrite(fd, src, src_len, (off_t)offset);
}

int32_t zr_posix_poll_fd(int32_t fd, int32_t want_out, int32_t timeout_ms, int32_t *out_ready) {
    if (out_ready) *out_ready = 0;
    short ev = want_out ? POLLOUT : POLLIN;
    struct pollfd p = { .fd = fd, .events = ev, .revents = 0 };
    int rc = poll(&p, 1, timeout_ms);
    if (rc > 0 && out_ready && (p.revents & ev) != 0) *out_ready = 1;
    return rc;
}

int32_t zr_posix_pipe(int32_t *out_fds, size_t out_fds_len) {
    if (!out_fds || out_fds_len < 2u) return -1;
    int fds[2] = { -1, -1 };
    if (pipe(fds) != 0) return -1;
    out_fds[0] = fds[0];
    out_fds[1] = fds[1];
    return 0;
}

int32_t zr_posix_fstat(int32_t fd, ZrPosixStat *out) {
    if (!out) { errno = EINVAL; return -1; }
    struct stat st;
    if (fstat(fd, &st) != 0) return -1;
    zr_fill_stat(&st, out);
    return 0;
}

int32_t zr_posix_fstatat(int32_t dir_fd, const uint8_t *name, size_t name_len, int32_t nofollow, ZrPosixStat *out) {
    if (!out) { errno = EINVAL; return -1; }
    char *p = zr_dup_cstr(name, name_len);
    if (!p) { errno = EINVAL; return -1; }
    struct stat st;
    int rc = fstatat(dir_fd, p, &st, nofollow ? AT_SYMLINK_NOFOLLOW : 0);
    int saved = errno;
    free(p);
    errno = saved;
    if (rc != 0) return -1;
    zr_fill_stat(&st, out);
    return 0;
}

uint64_t zr_posix_dir_open(int32_t duped_dir_fd) {
    DIR *d = fdopendir(duped_dir_fd);
    return (uint64_t)(uintptr_t)d;
}

// Returns 1=entry, 0=eof, -1=error. out_type: 0=unknown, 1=dir, 2=reg, 3=lnk, 4=other.
int32_t zr_posix_dir_next(uint64_t dir_h, uint8_t *out_name, size_t out_cap, uint64_t *out_len, uint32_t *out_type) {
    DIR *d = (DIR *)(uintptr_t)dir_h;
    if (!d) { errno = EINVAL; return -1; }
    errno = 0;
    struct dirent *ent = readdir(d);
    if (!ent) return errno == 0 ? 0 : -1;
    size_t n = strlen(ent->d_name);
    if (out_len) *out_len = (uint64_t)n;
    if (out_name && out_cap > 0) {
        size_t copy = n > out_cap ? out_cap : n;
        memcpy(out_name, ent->d_name, copy);
    }
    if (out_type) {
        switch (ent->d_type) {
        case DT_DIR: *out_type = 1u; break;
        case DT_REG: *out_type = 2u; break;
        case DT_LNK: *out_type = 3u; break;
        case DT_UNKNOWN: *out_type = 0u; break;
        default: *out_type = 4u; break;
        }
    }
    return 1;
}

int32_t zr_posix_dir_close(uint64_t dir_h) {
    DIR *d = (DIR *)(uintptr_t)dir_h;
    if (!d) return -1;
    return closedir(d);
}

int32_t zr_posix_flock_try_exclusive(int32_t fd) {
    if (fd < 0) return 1; // invalid
    int flags = fcntl(fd, F_GETFD);
    if (flags < 0 || (flags & FD_CLOEXEC) == 0) return 1; // invalid
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) return 0; // ok
    if (errno == EAGAIN || errno == EWOULDBLOCK) return 2; // busy
    if (errno == EBADF) return 1; // invalid
    return 3; // failed
}

int32_t zr_posix_channel_open(int32_t *out_native_fd, int32_t *out_worker_fd) {
    if (!out_native_fd || !out_worker_fd) return -1;
    *out_native_fd = -1;
    *out_worker_fd = -1;
    int sv[2] = { -1, -1 };
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) return -1;
    if (SOCK_CLOEXEC == 0) {
        if (fcntl(sv[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(sv[1], F_SETFD, FD_CLOEXEC) != 0) {
            close(sv[0]);
            close(sv[1]);
            return -1;
        }
    }
    int fl = fcntl(sv[0], F_GETFL);
    if (fl < 0 || fcntl(sv[0], F_SETFL, fl | O_NONBLOCK) != 0) {
        close(sv[0]);
        close(sv[1]);
        return -1;
    }
#if defined(SO_NOSIGPIPE)
    int on = 1;
    if (setsockopt(sv[0], SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) != 0) {
        close(sv[0]);
        close(sv[1]);
        return -1;
    }
#endif
    *out_native_fd = sv[0];
    *out_worker_fd = sv[1];
    return 0;
}

// out_kind: 0=written, 1=again, 2=closed.
int64_t zr_posix_channel_write(int32_t native_fd, const uint8_t *src, size_t src_len, int32_t *out_kind) {
    if (!out_kind) return -1;
    for (;;) {
        ssize_t rc = send(native_fd, src, src_len, MSG_NOSIGNAL);
        if (rc >= 0) { *out_kind = 0; return (int64_t)rc; }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) { *out_kind = 1; return 0; }
        *out_kind = 2;
        return -1;
    }
}

void zr_posix_channel_shutdown_write(int32_t native_fd) {
    if (native_fd >= 0) (void)shutdown(native_fd, SHUT_WR);
}

int32_t zr_posix_channel_close(int32_t fd) {
    return fd >= 0 ? close(fd) : 0;
}

int64_t zr_posix_channel_read(int32_t worker_fd, uint8_t *out, size_t out_len) {
    return (int64_t)read(worker_fd, out, out_len);
}

int32_t zr_posix_space_blocks(uint64_t blocks, uint64_t block_size, uint64_t *out) {
    if (!out || block_size == 0) return 1;
    if (blocks > UINT64_MAX / block_size) return 2;
    *out = blocks * block_size;
    return 0;
}

int32_t zr_posix_clear_nonblock(int32_t fd) {
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0) return -1;
    if ((fl & O_NONBLOCK) == 0) return 0;
    return fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
}

int32_t zr_posix_space_available(int32_t fd, uint64_t *out) {
    if (!out) return 1;
    struct statfs info;
    if (fstatfs(fd, &info) != 0) return 1;
    if ((int64_t)info.f_bavail <= 0) {
        *out = 0;
        return 0;
    }
    if ((uint64_t)info.f_bavail > (uint64_t)info.f_blocks) return 1;
    return zr_posix_space_blocks((uint64_t)info.f_bavail, (uint64_t)info.f_bsize, out);
}

int32_t zr_posix_span_valid(uint64_t ptr, uint64_t len) {
    if (ptr == 0u) return len == 0u ? 1 : 0;
    return ptr <= UINT64_MAX - len ? 1 : 0;
}

int32_t zr_posix_spans_overlap(uint64_t a_ptr, uint64_t a_len, uint64_t b_ptr, uint64_t b_len) {
    if (!zr_posix_span_valid(a_ptr, a_len) || !zr_posix_span_valid(b_ptr, b_len)) return 1;
    if (a_len == 0u || b_len == 0u) return 0;
    uint64_t ae = a_ptr + a_len;
    uint64_t be = b_ptr + b_len;
    return (a_ptr < be && b_ptr < ae) ? 1 : 0;
}

void zr_posix_mem_read_raw(uint64_t ptr, uint8_t *dst, size_t dst_len) {
    if (ptr && dst && dst_len > 0) memcpy(dst, (const void *)(uintptr_t)ptr, dst_len);
}

void zr_posix_mem_write_raw(uint64_t ptr, const uint8_t *src, size_t src_len) {
    if (ptr && src && src_len > 0) memcpy((void *)(uintptr_t)ptr, src, src_len);
}
