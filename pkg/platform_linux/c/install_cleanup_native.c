#define _POSIX_C_SOURCE 200809L
#include "install_cleanup_native.h"
#include "install_app_parent.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>

enum { D4_MAX_PATH_BYTES = 1024, MAX_DEPTH = (D4_MAX_PATH_BYTES + 1) / 2 + 1, MAX_BATCH = 4096, MAX_MS = 5000 };
typedef struct { struct stat identity; char name[256]; } frame;

static int64_t now_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) ? -1 : (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static bool same(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && (a->st_mode & S_IFMT) == (b->st_mode & S_IFMT);
}
static bool sync_dir(int fd) { while (fsync(fd) != 0) if (errno != EINTR) return false; return true; }
static bool stage_valid(const char *s) {
    if (!s || strnlen(s, 40) != 39 || memcmp(s, ".stage-", 7)) return false;
    for (size_t i = 7; i < 39; ++i) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}
static bool app_dir_valid(const char *s) {
    if (!s) return false;
    size_t len = strnlen(s, 65);
    if (len < 5 || len > 64 || memcmp(s, "app-", 4) != 0) return false;
    const char *suf = s + 4;
    if (strcmp(suf, ".") == 0 || strcmp(suf, "..") == 0) return false;
    for (size_t i = 4; i < len; ++i) {
        char c = s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}
static bool same_fs(int fd, const struct statfs *root) {
    struct statfs here;
    return fstatfs(fd, &here) == 0 && memcmp(&here.f_fsid, &root->f_fsid, sizeof(here.f_fsid)) == 0;
}

zr_clean_result zr_install_cleanup_empty(int parent_fd, const char stage[40], uint64_t parent_dev, uint64_t parent_ino) {
    if (parent_fd < 0 || !stage_valid(stage) || !parent_ino) return ZR_CLEAN_INVALID;
    struct stat parent, root, named; struct statfs fs;
    if (fstat(parent_fd, &parent) || !zr_app_parent_allowed(&parent) ||
        (uint64_t)parent.st_dev != parent_dev || (uint64_t)parent.st_ino != parent_ino || fstatfs(parent_fd, &fs)) return ZR_CLEAN_UNSAFE;
    int fd = openat(parent_fd, stage, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        if (errno != ENOENT || fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) return ZR_CLEAN_UNSAFE;
        return sync_dir(parent_fd) ? ZR_CLEAN_DONE : ZR_CLEAN_UNCERTAIN;
    }
    if (fstat(fd, &root) || fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) || !same(&root, &named) ||
        root.st_uid != geteuid() || (root.st_mode & 07777) != 0700 || root.st_dev != parent.st_dev || !same_fs(fd, &fs))
        return close(fd) == 0 ? ZR_CLEAN_UNSAFE : ZR_CLEAN_UNCERTAIN;
    DIR *dir = fdopendir(fd);
    if (!dir) { (void)close(fd); return ZR_CLEAN_UNCERTAIN; }
    bool empty = true, read_error = false;
    for (;;) {
        errno = 0; struct dirent *entry = readdir(dir);
        if (!entry) { read_error = errno != 0; break; }
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) { empty = false; break; }
    }
    if (closedir(dir)) return ZR_CLEAN_UNCERTAIN;
    if (read_error) return ZR_CLEAN_UNCERTAIN;
    if (!empty || fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) || !same(&root, &named)) return ZR_CLEAN_UNSAFE;
    if (unlinkat(parent_fd, stage, AT_REMOVEDIR) != 0) return ZR_CLEAN_UNCERTAIN;
    return sync_dir(parent_fd) ? ZR_CLEAN_DONE : ZR_CLEAN_UNCERTAIN;
}

static int reopen_dir(int root, const frame *stack, size_t depth, const struct statfs *fs, zr_clean_result *failure) {
    int current = openat(root, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (current < 0) return -1;
    for (size_t i = 0; i < depth; ++i) {
        if (i) {
            int next = openat(current, stack[i].name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (next < 0) { if (close(current)) *failure = ZR_CLEAN_UNCERTAIN; else *failure = ZR_CLEAN_UNSAFE; return -1; }
            if (close(current)) { (void)close(next); *failure = ZR_CLEAN_UNCERTAIN; return -1; }
            current = next;
        }
        struct stat check;
        if (fstat(current, &check) || !same(&check, &stack[i].identity) || !same_fs(current, fs)) {
            if (close(current)) *failure = ZR_CLEAN_UNCERTAIN; else *failure = ZR_CLEAN_UNSAFE;
            return -1;
        }
    }
    return current;
}

static zr_clean_result cleanup_named_tree(int parent_fd, const char *stage, uint64_t parent_dev, uint64_t parent_ino, uint64_t root_dev, uint64_t root_ino, uint32_t max_entries, uint32_t max_ms) {
    if (parent_fd < 0 || (!stage_valid(stage) && !app_dir_valid(stage)) || !parent_ino || !root_ino || !max_entries || max_entries > MAX_BATCH || !max_ms || max_ms > MAX_MS) return ZR_CLEAN_INVALID;
    struct stat parent, named, root; struct statfs parent_fs;
    if (fstat(parent_fd, &parent) || !zr_app_parent_allowed(&parent) ||
        (uint64_t)parent.st_dev != parent_dev || (uint64_t)parent.st_ino != parent_ino || fstatfs(parent_fd, &parent_fs)) return ZR_CLEAN_UNSAFE;
    int root_fd = openat(parent_fd, stage, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (root_fd < 0) {
        if (errno != ENOENT || fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) return ZR_CLEAN_UNSAFE;
        return sync_dir(parent_fd) ? ZR_CLEAN_DONE : ZR_CLEAN_UNCERTAIN;
    }
    if (fstat(root_fd, &root) || fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) || !same(&root, &named) ||
        !S_ISDIR(root.st_mode) || root.st_uid != geteuid() || (uint64_t)root.st_dev != root_dev ||
        (uint64_t)root.st_ino != root_ino || !same_fs(root_fd, &parent_fs))
        return close(root_fd) == 0 ? ZR_CLEAN_UNSAFE : ZR_CLEAN_UNCERTAIN;
    frame *stack = calloc(MAX_DEPTH, sizeof(*stack));
    if (!stack) { (void)close(root_fd); return ZR_CLEAN_UNCERTAIN; }
    stack[0].identity = root;
    zr_clean_result result = ZR_CLEAN_UNCERTAIN;
    int current = reopen_dir(root_fd, stack, 1, &parent_fs, &result);
    size_t depth = 1; uint32_t removed = 0; int64_t start = now_ms();
    if (current < 0 || start < 0) goto done;
    for (;;) {
        int64_t now = now_ms(); if (now < 0) goto done;
        if (removed >= max_entries || now - start >= max_ms) { result = ZR_CLEAN_MORE; goto done; }
        int scan = openat(current, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (scan < 0) goto done;
        DIR *dir = fdopendir(scan);
        if (!dir) { (void)close(scan); goto done; }
        char entry_name[256]; bool has_entry = false, read_error = false;
        for (;;) {
            errno = 0; struct dirent *entry = readdir(dir);
            if (!entry) { read_error = errno != 0; break; }
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            size_t len = strnlen(entry->d_name, sizeof(entry->d_name));
            if (!len || len >= sizeof(entry_name) || strchr(entry->d_name, '/')) { read_error = true; break; }
            memcpy(entry_name, entry->d_name, len + 1); has_entry = true; break;
        }
        if (closedir(dir) || read_error) goto done;
        if (!has_entry) {
            struct stat check;
            if (fstat(current, &check) || !same(&stack[depth - 1].identity, &check)) { result = ZR_CLEAN_UNSAFE; goto done; }
            if (depth == 1) {
                if (fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) || !same(&root, &named)) { result = ZR_CLEAN_UNSAFE; goto done; }
                if (unlinkat(parent_fd, stage, AT_REMOVEDIR) != 0) { result = errno == ENOTEMPTY ? ZR_CLEAN_MORE : ZR_CLEAN_UNCERTAIN; goto done; }
                result = sync_dir(parent_fd) ? ZR_CLEAN_DONE : ZR_CLEAN_UNCERTAIN; goto done;
            }
            int above = reopen_dir(root_fd, stack, depth - 1, &parent_fs, &result);
            if (above < 0) goto done;
            if (fstatat(above, stack[depth - 1].name, &named, AT_SYMLINK_NOFOLLOW) || !same(&stack[depth - 1].identity, &named)) {
                result = close(above) == 0 ? ZR_CLEAN_UNSAFE : ZR_CLEAN_UNCERTAIN; goto done;
            }
            if (unlinkat(above, stack[depth - 1].name, AT_REMOVEDIR) != 0) {
                result = errno == ENOTEMPTY ? ZR_CLEAN_MORE : ZR_CLEAN_UNCERTAIN;
                if (close(above)) result = ZR_CLEAN_UNCERTAIN;
                goto done;
            }
            bool synced = sync_dir(above); int closed = close(current); current = -1;
            if (!synced || closed) { (void)close(above); goto done; }
            current = above; depth--; removed++; continue;
        }
        struct stat info, checked;
        if (fstatat(current, entry_name, &info, AT_SYMLINK_NOFOLLOW) != 0) { if (errno == ENOENT) continue; goto done; }
        if (info.st_uid != geteuid() || info.st_dev != root.st_dev || (!S_ISDIR(info.st_mode) && info.st_nlink != 1)) { result = ZR_CLEAN_UNSAFE; goto done; }
        if (S_ISDIR(info.st_mode)) {
            if (depth == MAX_DEPTH) { result = ZR_CLEAN_UNSAFE; goto done; }
            int child = openat(current, entry_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (child < 0) { if (errno == ENOENT) continue; goto done; }
            if (fstat(child, &checked) || !same(&info, &checked) || !same_fs(child, &parent_fs)) { result = close(child) == 0 ? ZR_CLEAN_UNSAFE : ZR_CLEAN_UNCERTAIN; goto done; }
            stack[depth].identity = info; memcpy(stack[depth].name, entry_name, strlen(entry_name) + 1);
            if (close(current)) { (void)close(child); current = -1; goto done; }
            current = child; depth++; continue;
        }
        if (!S_ISREG(info.st_mode) && !S_ISLNK(info.st_mode)) { result = ZR_CLEAN_UNSAFE; goto done; }
        if (S_ISREG(info.st_mode)) {
            int file = openat(current, entry_name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
            if (file < 0) { if (errno == ENOENT) continue; goto done; }
            bool valid = fstat(file, &checked) == 0 && same(&info, &checked) && same_fs(file, &parent_fs);
            if (close(file) != 0) goto done;
            if (!valid) { result = ZR_CLEAN_UNSAFE; goto done; }
        }
        if (fstatat(current, entry_name, &checked, AT_SYMLINK_NOFOLLOW) || !same(&info, &checked)) { result = ZR_CLEAN_UNSAFE; goto done; }
        if (unlinkat(current, entry_name, 0) != 0) { if (errno == ENOENT) continue; goto done; }
        if (!sync_dir(current)) goto done;
        removed++;
    }
done:
    if (current >= 0 && close(current)) result = ZR_CLEAN_UNCERTAIN;
    if (close(root_fd)) result = ZR_CLEAN_UNCERTAIN;
    free(stack);
    return result;
}

zr_clean_result zr_install_cleanup_batch(int parent_fd, const char stage[40], uint64_t parent_dev, uint64_t parent_ino, uint64_t root_dev, uint64_t root_ino, uint32_t max_entries, uint32_t max_ms) {
    if (!stage_valid(stage)) return ZR_CLEAN_INVALID;
    return cleanup_named_tree(parent_fd, stage, parent_dev, parent_ino, root_dev, root_ino, max_entries, max_ms);
}

zr_clean_result zr_install_cleanup_dir(int parent_fd, const char *dir_name, uint64_t parent_dev, uint64_t parent_ino, uint64_t root_dev, uint64_t root_ino, uint32_t max_entries, uint32_t max_ms) {
    return cleanup_named_tree(parent_fd, dir_name, parent_dev, parent_ino, root_dev, root_ino, max_entries, max_ms);
}
