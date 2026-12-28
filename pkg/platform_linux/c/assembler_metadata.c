#define _POSIX_C_SOURCE 200809L
#include "assembler_metadata.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/vfs.h>
#include <sys/xattr.h>
#include <unistd.h>

#define MAX_ENTRIES 65536u
#define MAX_PATH 1024u
#define MAX_DEPTH 64u
#define MAX_XATTR 65536u

typedef struct { char names[MAX_XATTR]; } scratch;
typedef struct { zr_meta_report *report; dev_t device; uid_t owner; scratch *buffer; bool sync; } walk;

static zr_meta_status failure(walk *w, zr_meta_status status, zr_meta_operation op, int err) {
    if (w->report->original == ZR_META_OK) {
        w->report->original = status;
        w->report->operation = op;
        w->report->system_errno = err;
    }
    return status;
}

static bool same(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_mode == b->st_mode &&
        a->st_nlink == b->st_nlink && a->st_uid == b->st_uid && a->st_gid == b->st_gid &&
        a->st_size == b->st_size &&
        a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

static bool owned_by(const struct stat *st, uid_t owner) { return st->st_uid == owner; }

static bool allowed_mode(const struct stat *st) {
    mode_t mode = st->st_mode & 07777;
    return (S_ISDIR(st->st_mode) && mode == 0755) ||
        (S_ISREG(st->st_mode) && (mode == 0644 || mode == 0755));
}

static bool local_volume(const struct statfs *info) {
    uint64_t type = (uint64_t)info->f_type;
    switch (type) {
    case 0x6969ULL:     /* NFS_SUPER_MAGIC */
    case 0x517BULL:     /* SMB_SUPER_MAGIC */
    case 0xFF534D42ULL: /* CIFS_SUPER_MAGIC */
    case 0xFE534D42ULL: /* SMB2_SUPER_MAGIC */
    case 0x564CULL:     /* NCP_SUPER_MAGIC */
    case 0x5346414FULL: /* AFS_SUPER_MAGIC */
    case 0x73757245ULL: /* CODA_SUPER_MAGIC */
    case 0xBACBACBCULL: /* PANFS */
    case 0x00C36400ULL: /* CEPH_SUPER_MAGIC */
        return false;
    default:
        return true;
    }
}

static bool is_acl_xattr(const char *name, size_t len) {
    static const char access_name[] = "system.posix_acl_access";
    static const char default_name[] = "system.posix_acl_default";
    return (len == sizeof(access_name) - 1 && memcmp(name, access_name, len) == 0) ||
        (len == sizeof(default_name) - 1 && memcmp(name, default_name, len) == 0);
}

static bool fits_path(size_t parent, size_t name) {
    if (!name || name > 255 || parent > MAX_PATH) return false;
    size_t separator = parent != 0;
    return separator <= MAX_PATH - parent && name <= MAX_PATH - parent - separator;
}

static bool fits_entry_count(size_t entries) {
    return entries <= MAX_ENTRIES;
}

static zr_meta_status sync_file(walk *w, int fd) {
    int ret;
    do {
        ret = fsync(fd);
    } while (ret != 0 && errno == EINTR);
    return ret == 0 ? ZR_META_OK : failure(w, ZR_META_IO, ZR_META_OP_FSYNC, errno);
}

static void close_file(walk *w, int fd) {
    int ret = close(fd), err = errno;
    if (ret != 0) {
        w->report->cleanup_failures++;
        if (w->report->cleanup_failures == 1) {
            w->report->first_cleanup_operation = ZR_META_OP_CLOSE;
            w->report->first_cleanup_errno = err;
        }
    }
}

static void close_directory(walk *w, DIR *dir) {
    int ret = closedir(dir), err = errno;
    if (ret != 0) {
        w->report->cleanup_failures++;
        if (w->report->cleanup_failures == 1) {
            w->report->first_cleanup_operation = ZR_META_OP_CLOSEDIR;
            w->report->first_cleanup_errno = err;
        }
    }
}

static zr_meta_status metadata(walk *w, int fd, const struct stat *st) {
    if (!owned_by(st, w->owner)) return failure(w, ZR_META_OWNER, ZR_META_OP_STAT, 0);
    if (st->st_dev != w->device) return failure(w, ZR_META_UNSUPPORTED_VOLUME, ZR_META_OP_STAT, 0);
    if (S_ISREG(st->st_mode) && st->st_nlink != 1) return failure(w, ZR_META_HARDLINK, ZR_META_OP_STAT, 0);
    if (!S_ISREG(st->st_mode) && !S_ISDIR(st->st_mode)) return failure(w, ZR_META_UNSUPPORTED_OBJECT, ZR_META_OP_STAT, 0);
    if (!allowed_mode(st)) return failure(w, ZR_META_MODE, ZR_META_OP_STAT, 0);
    char *names = w->buffer->names;
    ssize_t n = flistxattr(fd, names, sizeof(w->buffer->names));
    if (n < 0) {
        if (errno == ENOTSUP || errno == EOPNOTSUPP) return ZR_META_OK;
        return failure(w, errno == ERANGE ? ZR_META_LIMIT : ZR_META_IO, ZR_META_OP_XATTR, errno);
    }
    for (size_t at = 0; at < (size_t)n;) {
        const char *name = names + at;
        size_t left = (size_t)n - at;
        size_t len = strnlen(name, left);
        if (len == 0 || len == left) return failure(w, ZR_META_IO, ZR_META_OP_XATTR, 0);
        if (is_acl_xattr(name, len)) return failure(w, ZR_META_ACL, ZR_META_OP_ACL, 0);
        return failure(w, ZR_META_XATTR, ZR_META_OP_XATTR, 0);
    }
    return ZR_META_OK;
}

static zr_meta_status walk_directory(walk *w, int fd, int parent, const char *name, struct stat before, size_t depth, size_t path_len) {
    DIR *dir = fdopendir(fd);
    if (!dir) { int err = errno; close_file(w, fd); return failure(w, ZR_META_IO, ZR_META_OP_OPEN, err); }
    zr_meta_status status = metadata(w, fd, &before);
    while (status == ZR_META_OK) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) { if (errno) status = failure(w, ZR_META_IO, ZR_META_OP_READDIR, errno); break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        size_t n = strnlen(entry->d_name, sizeof(entry->d_name));
        if (!fits_path(path_len, n) || !fits_entry_count(++w->report->entries)) {
            status = failure(w, ZR_META_LIMIT, ZR_META_OP_READDIR, 0);
            break;
        }
        struct stat expected, actual, after;
        if (fstatat(fd, entry->d_name, &expected, AT_SYMLINK_NOFOLLOW) != 0) {
            status = failure(w, ZR_META_IO, ZR_META_OP_STAT, errno);
            break;
        }
        if (!S_ISDIR(expected.st_mode) && !S_ISREG(expected.st_mode)) {
            status = failure(w, ZR_META_UNSUPPORTED_OBJECT, ZR_META_OP_STAT, 0);
            break;
        }
        if (S_ISDIR(expected.st_mode) && depth >= MAX_DEPTH) {
            status = failure(w, ZR_META_LIMIT, ZR_META_OP_OPEN, 0);
            break;
        }
        int child = openat(fd, entry->d_name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC | (S_ISDIR(expected.st_mode) ? O_DIRECTORY : 0));
        if (child < 0) { status = failure(w, ZR_META_IO, ZR_META_OP_OPEN, errno); break; }
        if (fstat(child, &actual) != 0) { int err = errno; close_file(w, child); status = failure(w, ZR_META_IO, ZR_META_OP_STAT, err); break; }
        if (!same(&expected, &actual)) { close_file(w, child); status = failure(w, ZR_META_CHANGED, ZR_META_OP_STAT, 0); break; }
        if (S_ISDIR(actual.st_mode)) {
            status = walk_directory(w, child, fd, entry->d_name, actual, depth + 1, path_len + (path_len != 0) + n);
        } else {
            status = metadata(w, child, &actual);
            if (status == ZR_META_OK && fstat(child, &after) != 0) status = failure(w, ZR_META_IO, ZR_META_OP_STAT, errno);
            else if (status == ZR_META_OK && !same(&actual, &after)) status = failure(w, ZR_META_CHANGED, ZR_META_OP_STAT, 0);
            if (status == ZR_META_OK && fstatat(fd, entry->d_name, &after, AT_SYMLINK_NOFOLLOW) != 0) status = failure(w, ZR_META_IO, ZR_META_OP_STAT, errno);
            else if (status == ZR_META_OK && !same(&actual, &after)) status = failure(w, ZR_META_CHANGED, ZR_META_OP_STAT, 0);
            if (status == ZR_META_OK && w->sync) status = sync_file(w, child);
            close_file(w, child);
        }
        if (status == ZR_META_OK && w->report->cleanup_failures) status = ZR_META_CLEANUP;
    }
    struct stat after;
    if (status == ZR_META_OK && fstat(fd, &after) != 0) status = failure(w, ZR_META_IO, ZR_META_OP_STAT, errno);
    else if (status == ZR_META_OK && !same(&before, &after)) status = failure(w, ZR_META_CHANGED, ZR_META_OP_STAT, 0);
    if (status == ZR_META_OK && parent >= 0) {
        if (fstatat(parent, name, &after, AT_SYMLINK_NOFOLLOW) != 0) status = failure(w, ZR_META_IO, ZR_META_OP_STAT, errno);
        else if (!same(&before, &after)) status = failure(w, ZR_META_CHANGED, ZR_META_OP_STAT, 0);
    }
    if (status == ZR_META_OK && w->sync) status = sync_file(w, fd);
    close_directory(w, dir);
    if (status == ZR_META_OK && w->report->cleanup_failures) status = ZR_META_CLEANUP;
    return status;
}

static zr_meta_status check_tree(int root_fd, zr_meta_report *report, bool sync) {
    if (!report) return ZR_META_ROOT;
    scratch buffer;
    memset(report, 0, sizeof(*report));
    walk w = { .report = report, .owner = geteuid(), .buffer = &buffer, .sync = sync };
    struct stat original, opened, after;
    zr_meta_status status = ZR_META_OK;
    if (getuid() != w.owner) status = failure(&w, ZR_META_ROOT, ZR_META_OP_STAT, 0);
    else if (fstat(root_fd, &original) != 0) status = failure(&w, ZR_META_ROOT, ZR_META_OP_STAT, errno);
    else if (!S_ISDIR(original.st_mode)) status = failure(&w, ZR_META_ROOT, ZR_META_OP_STAT, 0);
    else if (!owned_by(&original, w.owner)) status = failure(&w, ZR_META_OWNER, ZR_META_OP_STAT, 0);
    else {
        w.device = original.st_dev;
        struct statfs filesystem;
        if (fstatfs(root_fd, &filesystem) != 0) status = failure(&w, ZR_META_IO, ZR_META_OP_VOLUME, errno);
        else if (!local_volume(&filesystem)) status = failure(&w, ZR_META_UNSUPPORTED_VOLUME, ZR_META_OP_VOLUME, 0);
        if (status == ZR_META_OK) {
            int fd = openat(root_fd, ".", O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC | O_DIRECTORY);
            if (fd < 0) status = failure(&w, ZR_META_IO, ZR_META_OP_OPEN, errno);
            else if (fstat(fd, &opened) != 0) { int err = errno; close_file(&w, fd); status = failure(&w, ZR_META_IO, ZR_META_OP_STAT, err); }
            else if (!same(&original, &opened)) { close_file(&w, fd); status = failure(&w, ZR_META_CHANGED, ZR_META_OP_STAT, 0); }
            else status = walk_directory(&w, fd, -1, NULL, opened, 0, 0);
        }
        if (status == ZR_META_OK && fstat(root_fd, &after) != 0) status = failure(&w, ZR_META_IO, ZR_META_OP_STAT, errno);
        else if (status == ZR_META_OK && !same(&original, &after)) status = failure(&w, ZR_META_CHANGED, ZR_META_OP_STAT, 0);
    }
    report->status = status == ZR_META_OK && report->cleanup_failures ? ZR_META_CLEANUP : status;
    return report->status;
}

zr_meta_status zr_assembler_metadata_check(int root_fd, zr_meta_report *report) { return check_tree(root_fd, report, false); }
zr_meta_status zr_assembler_metadata_check_and_sync(int root_fd, zr_meta_report *report) { return check_tree(root_fd, report, true); }
