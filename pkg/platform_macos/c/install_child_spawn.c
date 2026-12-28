#include "install_child_spawn.h"
#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern char **environ;
static bool same(const struct stat *a, const struct stat *b) { return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_mode == b->st_mode; }
static bool owned_close(int *fd) { if (*fd < 0) return true; int old = *fd; *fd = -1; return close(old) == 0; }
static bool cloexec(int fd) { int flags = fcntl(fd, F_GETFD); return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0; }

/* 0 spawned; 1 invalid; 2 failed with no child; 4 ownership/cleanup uncertain.
 * On every return out->child.pid > 0 means the caller owns that child and health_fd. */
static int32_t spawn(int app_fd, const uint8_t *nonce, zr_install_spawned *out) {
    if (!out || app_fd < 0) return 1;
    memset(out, 0, sizeof(*out)); out->health_fd = -1;
    int result = 2, executable = -1, check = -1, named_app = -1, challenge[2] = {-1, -1}, response[2] = {-1, -1}, source_read = -1, source_write = -1;
    char app_path[PATH_MAX], exec_path[PATH_MAX], expected[PATH_MAX];
    struct stat app, app_after, exe, exe_after;
    CFURLRef app_url = NULL, exe_url = NULL; CFBundleRef bundle = NULL;
    posix_spawn_file_actions_t actions; posix_spawnattr_t attr; bool actions_ready = false, attr_ready = false;
    char **env = NULL; size_t count = 0, bytes = 0;
    if (fstat(app_fd, &app) || !S_ISDIR(app.st_mode) || fcntl(app_fd, F_GETPATH, app_path) != 0) { result = 1; goto done; }
    named_app = open(app_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (named_app < 0 || fstat(named_app, &app_after) || !same(&app, &app_after)) { result = 1; goto done; }
    app_url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)app_path, (CFIndex)strlen(app_path), true);
    if (!app_url || !(bundle = CFBundleCreate(NULL, app_url)) || !(exe_url = CFBundleCopyExecutableURL(bundle)) ||
        !CFURLGetFileSystemRepresentation(exe_url, true, (UInt8 *)exec_path, sizeof(exec_path))) goto done;
    int prefix = snprintf(expected, sizeof(expected), "%s/Contents/MacOS/", app_path);
    if (prefix <= 0 || (size_t)prefix >= sizeof(expected) || strncmp(exec_path, expected, (size_t)prefix) ||
        !exec_path[prefix] || strchr(exec_path + prefix, '/')) { result = 1; goto done; }
    executable = open(exec_path, O_RDONLY | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (executable < 0 || fstat(executable, &exe) || !S_ISREG(exe.st_mode)) { result = 1; goto done; }
    if (nonce) {
        if (pipe(challenge) || pipe(response)) goto done;
        if (!cloexec(challenge[0]) || !cloexec(challenge[1]) || !cloexec(response[0]) || !cloexec(response[1])) goto done;
        unsigned char frame[40]; memcpy(frame, "ZRWCHL01", 8); memcpy(frame + 8, nonce, 32);
        ssize_t wrote = write(challenge[1], frame, sizeof(frame)); memset(frame, 0, sizeof(frame));
        if (wrote != 40 || !owned_close(&challenge[1])) { result = 4; goto done; }
        source_read = fcntl(challenge[0], F_DUPFD_CLOEXEC, 10); source_write = fcntl(response[1], F_DUPFD_CLOEXEC, 10);
        if (source_read < 0 || source_write < 0) goto done;
    }
    while (environ && environ[count]) { size_t len = strlen(environ[count]); if (++count > 4096 || len > 1048576 - bytes) goto done; bytes += len; }
    env = calloc(count + 2, sizeof(*env)); if (!env) goto done;
    size_t n = 0; for (size_t i = 0; i < count; ++i) if (strncmp(environ[i], "ZROWUI_UPDATE_PENDING=", 22)) env[n++] = environ[i];
    if (nonce) env[n++] = "ZROWUI_UPDATE_PENDING=1"; env[n] = NULL;
    if (posix_spawn_file_actions_init(&actions)) goto done; actions_ready = true;
    if (nonce && (posix_spawn_file_actions_adddup2(&actions, source_read, 3) || posix_spawn_file_actions_adddup2(&actions, source_write, 4))) goto done;
    if (posix_spawnattr_init(&attr)) goto done; attr_ready = true;
    short flags = POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_START_SUSPENDED;
    if (posix_spawnattr_setflags(&attr, flags) || posix_spawnattr_setpgroup(&attr, 0)) goto done;
    if (fstat(app_fd, &app_after) || !same(&app, &app_after)) { result = 1; goto done; }
    check = open(exec_path, O_RDONLY | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (check < 0 || fstat(check, &exe_after) || !same(&exe, &exe_after)) { result = 1; goto done; }
    char *argv[] = { exec_path, NULL }; pid_t pid = -1;
    if (posix_spawn(&pid, exec_path, &actions, &attr, argv, env) != 0) goto done;
    out->child.pid = pid; out->health_fd = response[0]; response[0] = -1; result = 0;
    if (fstat(app_fd, &app_after) || !same(&app, &app_after)) result = 4;
    if (!owned_close(&named_app)) result = 4;
    named_app = open(app_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (named_app < 0 || fstat(named_app, &app_after) || !same(&app, &app_after)) result = 4;
    if (!owned_close(&check)) result = 4;
    check = open(exec_path, O_RDONLY | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (check < 0 || fstat(check, &exe_after) || !same(&exe, &exe_after)) result = 4;
done:
    if (actions_ready && posix_spawn_file_actions_destroy(&actions)) result = 4;
    if (attr_ready && posix_spawnattr_destroy(&attr)) result = 4;
    free(env); if (exe_url) CFRelease(exe_url); if (bundle) CFRelease(bundle); if (app_url) CFRelease(app_url);
    if (!owned_close(&executable)) result = 4; if (!owned_close(&check)) result = 4;
    if (!owned_close(&named_app)) result = 4;
    if (!owned_close(&challenge[0])) result = 4; if (!owned_close(&challenge[1])) result = 4;
    if (!owned_close(&response[0])) result = 4; if (!owned_close(&response[1])) result = 4;
    if (!owned_close(&source_read)) result = 4; if (!owned_close(&source_write)) result = 4;
    return result;
}
int32_t zr_install_spawn_pending(int app_fd, const uint8_t nonce[32], zr_install_spawned *out) {
    if (!nonce) return 1;
    return spawn(app_fd, nonce, out);
}
int32_t zr_install_spawn_app(int app_fd, zr_install_spawned *out) { return spawn(app_fd, NULL, out); }
