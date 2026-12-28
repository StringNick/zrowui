#include "assembler_metadata.h"
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define MAX_ENTRIES 65536u
#define MAX_PATH 1024u
#define MAX_DEPTH 64u
#define MAX_XATTR 65536u

typedef struct { char names[MAX_XATTR]; uint8_t acl[8192]; } scratch;
typedef struct { zr_meta_report *report; dev_t device; uid_t owner; scratch *buffer; bool sync; } walk;
static zr_meta_status failure(walk *w, zr_meta_status status, zr_meta_operation op, int err) {
    if (w->report->original == ZR_META_OK) { w->report->original = status; w->report->operation = op; w->report->system_errno = err; }
    return status;
}
static bool same(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_mode == b->st_mode &&
        a->st_nlink == b->st_nlink && a->st_uid == b->st_uid && a->st_gid == b->st_gid &&
        a->st_size == b->st_size && a->st_flags == b->st_flags &&
        a->st_mtimespec.tv_sec == b->st_mtimespec.tv_sec && a->st_mtimespec.tv_nsec == b->st_mtimespec.tv_nsec &&
        a->st_ctimespec.tv_sec == b->st_ctimespec.tv_sec && a->st_ctimespec.tv_nsec == b->st_ctimespec.tv_nsec;
}
static bool owned_by(const struct stat *st, uid_t owner) { return st->st_uid == owner; }
static bool allowed_mode(const struct stat *st) {
    mode_t mode = st->st_mode & 07777;
    return (S_ISDIR(st->st_mode) && mode == 0755) ||
        (S_ISREG(st->st_mode) && (mode == 0644 || mode == 0755));
}
static bool local_volume(const struct statfs *info) { return (info->f_flags & MNT_LOCAL) != 0; }
static bool allowed_xattr(const char *name, size_t len) {
    static const char allowed[] = "com.apple.provenance";
    return len == sizeof(allowed) - 1 && memcmp(name, allowed, len) == 0;
}
static bool fits_path(size_t parent, size_t name) {
    if (!name || name > 255 || parent > MAX_PATH) return false;
    size_t separator = parent != 0;
    return separator <= MAX_PATH - parent && name <= MAX_PATH - parent - separator;
}
#ifdef ZR_METADATA_TEST
static size_t zr_test_max_entries = MAX_ENTRIES;
#endif
static bool fits_entry_count(size_t entries) {
#ifdef ZR_METADATA_TEST
    if (entries > zr_test_max_entries) return false;
#endif
    return entries <= MAX_ENTRIES;
}
#ifdef ZR_METADATA_TEST
static int zr_test_fail_close = 0;
static int zr_test_fail_closedir = 0;
static void (*zr_test_after_file_metadata)(int fd) = NULL;
static int (*zr_test_fsync)(int fd) = NULL;
#endif
static zr_meta_status sync_file(walk *w, int fd) {
    int ret;
    do {
#ifdef ZR_METADATA_TEST
        ret = zr_test_fsync ? zr_test_fsync(fd) : fsync(fd);
#else
        ret = fsync(fd);
#endif
    } while (ret != 0 && errno == EINTR);
    return ret == 0 ? ZR_META_OK : failure(w, ZR_META_IO, ZR_META_OP_FSYNC, errno);
}
static void close_file(walk *w, int fd) {
    int ret = close(fd), err = errno;
#ifdef ZR_METADATA_TEST
    if (zr_test_fail_close) { zr_test_fail_close = 0; ret = -1; err = EIO; }
#endif
    if (ret != 0) { w->report->cleanup_failures++; if (w->report->cleanup_failures == 1) { w->report->first_cleanup_operation = ZR_META_OP_CLOSE; w->report->first_cleanup_errno = err; } }
}
static void close_directory(walk *w, DIR *dir) {
    int ret = closedir(dir), err = errno;
#ifdef ZR_METADATA_TEST
    if (zr_test_fail_closedir) { zr_test_fail_closedir = 0; ret = -1; err = EIO; }
#endif
    if (ret != 0) { w->report->cleanup_failures++; if (w->report->cleanup_failures == 1) { w->report->first_cleanup_operation = ZR_META_OP_CLOSEDIR; w->report->first_cleanup_errno = err; } }
}

static bool supported_volume(attribute_set_t returned, vol_capabilities_attr_t caps, vol_attributes_attr_t attrs) {
    const uint32_t need_if = VOL_CAP_INT_EXTENDED_SECURITY | VOL_CAP_INT_EXTENDED_ATTR;
    return (returned.commonattr & ATTR_CMN_RETURNED_ATTRS) &&
        (returned.volattr & (ATTR_VOL_CAPABILITIES | ATTR_VOL_ATTRIBUTES)) == (ATTR_VOL_CAPABILITIES | ATTR_VOL_ATTRIBUTES) &&
        (caps.valid[VOL_CAPABILITIES_INTERFACES] & need_if) == need_if && (caps.capabilities[VOL_CAPABILITIES_INTERFACES] & need_if) == need_if &&
        (caps.valid[VOL_CAPABILITIES_FORMAT] & VOL_CAP_FMT_DIR_HARDLINKS) && !(caps.capabilities[VOL_CAPABILITIES_FORMAT] & VOL_CAP_FMT_DIR_HARDLINKS) &&
        (attrs.validattr.commonattr & ATTR_CMN_EXTENDED_SECURITY) && (attrs.nativeattr.commonattr & ATTR_CMN_EXTENDED_SECURITY);
}
/* Kernel attribute buffers are 4-byte packed, so decode via memcpy. */
static zr_meta_status volume(walk *w, int fd) {
    struct attrlist request = {0}; request.bitmapcount = ATTR_BIT_MAP_COUNT;
    request.commonattr = ATTR_CMN_RETURNED_ATTRS;
    request.volattr = ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES | ATTR_VOL_ATTRIBUTES;
    uint8_t buf[256] = {0};
    if (fgetattrlist(fd, &request, buf, sizeof(buf), FSOPT_REPORT_FULLSIZE) != 0) return failure(w, ZR_META_UNSUPPORTED_VOLUME, ZR_META_OP_VOLUME, errno);
    uint32_t length = 0; attribute_set_t returned; vol_capabilities_attr_t caps; vol_attributes_attr_t attrs;
    const size_t need = sizeof(length) + sizeof(returned) + sizeof(caps) + sizeof(attrs);
    memcpy(&length, buf, sizeof(length));
    if (length < need || length > sizeof(buf)) return failure(w, ZR_META_UNSUPPORTED_VOLUME, ZR_META_OP_VOLUME, 0);
    size_t pos = sizeof(length); memcpy(&returned, buf + pos, sizeof(returned)); pos += sizeof(returned);
    memcpy(&caps, buf + pos, sizeof(caps)); pos += sizeof(caps); memcpy(&attrs, buf + pos, sizeof(attrs));
    if (!supported_volume(returned, caps, attrs)) return failure(w, ZR_META_UNSUPPORTED_VOLUME, ZR_META_OP_VOLUME, 0);
    return ZR_META_OK;
}
static zr_meta_status metadata(walk *w, int fd, const struct stat *st) {
    if (!owned_by(st, w->owner)) return failure(w, ZR_META_OWNER, ZR_META_OP_STAT, 0);
    if (st->st_dev != w->device) return failure(w, ZR_META_UNSUPPORTED_VOLUME, ZR_META_OP_STAT, 0);
    if (st->st_flags != 0) return failure(w, ZR_META_FLAGS, ZR_META_OP_STAT, 0);
    if (S_ISREG(st->st_mode) && st->st_nlink != 1) return failure(w, ZR_META_HARDLINK, ZR_META_OP_STAT, 0);
    if (!S_ISREG(st->st_mode) && !S_ISDIR(st->st_mode)) return failure(w, ZR_META_UNSUPPORTED_OBJECT, ZR_META_OP_STAT, 0);
    if (!allowed_mode(st)) return failure(w, ZR_META_MODE, ZR_META_OP_STAT, 0);
    char *names = w->buffer->names;
    ssize_t n = flistxattr(fd, names, sizeof(w->buffer->names), XATTR_SHOWCOMPRESSION);
    if (n < 0) return failure(w, errno == ERANGE ? ZR_META_LIMIT : ZR_META_IO, ZR_META_OP_XATTR, errno);
    for (size_t at = 0; at < (size_t)n;) {
        const char *name = names + at; size_t left = (size_t)n - at; size_t len = strnlen(name, left);
        if (len == 0 || len == left) return failure(w, ZR_META_IO, ZR_META_OP_XATTR, 0);
        if (!allowed_xattr(name, len)) return failure(w, ZR_META_XATTR, ZR_META_OP_XATTR, 0);
        at += len + 1;
    }
    struct attrlist request = {0}; request.bitmapcount = ATTR_BIT_MAP_COUNT;
    request.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_EXTENDED_SECURITY;
    uint8_t *buf = w->buffer->acl;
    memset(buf, 0, sizeof(w->buffer->acl));
    if (fgetattrlist(fd, &request, buf, sizeof(w->buffer->acl), FSOPT_REPORT_FULLSIZE) != 0) return failure(w, ZR_META_IO, ZR_META_OP_ACL, errno);
    uint32_t length = 0; attribute_set_t returned;
    memcpy(&length, buf, sizeof(length));
    if (length < sizeof(length) + sizeof(returned) || length > sizeof(w->buffer->acl)) return failure(w, ZR_META_LIMIT, ZR_META_OP_ACL, 0);
    memcpy(&returned, buf + sizeof(length), sizeof(returned));
    if (!(returned.commonattr & ATTR_CMN_RETURNED_ATTRS)) return failure(w, ZR_META_IO, ZR_META_OP_ACL, 0);
    if (returned.commonattr & ATTR_CMN_EXTENDED_SECURITY) return failure(w, ZR_META_ACL, ZR_META_OP_ACL, 0);
    return ZR_META_OK;
}
static zr_meta_status walk_directory(walk *w, int fd, int parent, const char *name, struct stat before, size_t depth, size_t path_len) {
    DIR *dir = fdopendir(fd);
    if (!dir) { int err = errno; close_file(w, fd); return failure(w, ZR_META_IO, ZR_META_OP_OPEN, err); }
    zr_meta_status status = metadata(w, fd, &before);
    while (status == ZR_META_OK) {
        errno = 0; struct dirent *entry = readdir(dir);
        if (!entry) { if (errno) status = failure(w, ZR_META_IO, ZR_META_OP_READDIR, errno); break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        size_t n = strnlen(entry->d_name, sizeof(entry->d_name));
        if (!fits_path(path_len, n) || !fits_entry_count(++w->report->entries)) { status = failure(w, ZR_META_LIMIT, ZR_META_OP_READDIR, 0); break; }
        struct stat expected, actual, after;
        if (fstatat(fd, entry->d_name, &expected, AT_SYMLINK_NOFOLLOW) != 0) { status = failure(w, ZR_META_IO, ZR_META_OP_STAT, errno); break; }
        if (!S_ISDIR(expected.st_mode) && !S_ISREG(expected.st_mode)) { status = failure(w, ZR_META_UNSUPPORTED_OBJECT, ZR_META_OP_STAT, 0); break; }
        if (S_ISDIR(expected.st_mode) && depth >= MAX_DEPTH) { status = failure(w, ZR_META_LIMIT, ZR_META_OP_OPEN, 0); break; }
        int child = openat(fd, entry->d_name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC | (S_ISDIR(expected.st_mode) ? O_DIRECTORY : 0));
        if (child < 0) { status = failure(w, ZR_META_IO, ZR_META_OP_OPEN, errno); break; }
        if (fstat(child, &actual) != 0) { int err = errno; close_file(w, child); status = failure(w, ZR_META_IO, ZR_META_OP_STAT, err); break; }
        if (!same(&expected, &actual)) { close_file(w, child); status = failure(w, ZR_META_CHANGED, ZR_META_OP_STAT, 0); break; }
        if (S_ISDIR(actual.st_mode)) {
            status = walk_directory(w, child, fd, entry->d_name, actual, depth + 1, path_len + (path_len != 0) + n);
        } else {
            status = metadata(w, child, &actual);
#ifdef ZR_METADATA_TEST
            if (status == ZR_META_OK && zr_test_after_file_metadata) zr_test_after_file_metadata(child);
#endif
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
    memset(report, 0, sizeof(*report)); walk w = { .report = report, .owner = geteuid(), .buffer = &buffer, .sync = sync };
    struct stat original, opened, after; zr_meta_status status = ZR_META_OK;
    if (getuid() != w.owner) status = failure(&w, ZR_META_ROOT, ZR_META_OP_STAT, 0);
    else if (fstat(root_fd, &original) != 0) status = failure(&w, ZR_META_ROOT, ZR_META_OP_STAT, errno);
    else if (!S_ISDIR(original.st_mode)) status = failure(&w, ZR_META_ROOT, ZR_META_OP_STAT, 0);
    else if (!owned_by(&original, w.owner)) status = failure(&w, ZR_META_OWNER, ZR_META_OP_STAT, 0);
    else {
        w.device = original.st_dev;
        struct statfs filesystem;
        if (fstatfs(root_fd, &filesystem) != 0) status = failure(&w, ZR_META_IO, ZR_META_OP_VOLUME, errno);
        else if (!local_volume(&filesystem)) status = failure(&w, ZR_META_UNSUPPORTED_VOLUME, ZR_META_OP_VOLUME, 0);
        else status = volume(&w, root_fd);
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
