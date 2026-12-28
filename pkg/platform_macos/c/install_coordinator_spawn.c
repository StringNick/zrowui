#include "install_coordinator_spawn.h"
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
extern char **environ;
static bool same(const struct stat *a, const struct stat *b) { return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_mode == b->st_mode; }
static bool cloexec(int fd) { int f = fcntl(fd, F_GETFD); return f >= 0 && fcntl(fd, F_SETFD, f | FD_CLOEXEC) == 0; }
static bool close_owned(int *fd) { if (*fd < 0) return true; int old = *fd; *fd = -1; return close(old) == 0; }
int32_t zr_install_helper_spawn(int32_t app_fd, zr_install_helper_child *out) {
    if (!out || app_fd < 0) return 1;
    *out = (zr_install_helper_child){ .pid = -1, .socket_fd = -1, .ack_fd = -1 };
    int32_t result = 2; int sock[2] = {-1,-1}, ack[2] = {-1,-1}, s = -1, a = -1, helper = -1, check = -1;
    char app_path[PATH_MAX], helper_path[PATH_MAX]; struct stat app, app_after, executable, executable_after;
    posix_spawn_file_actions_t actions; posix_spawnattr_t attr; bool actions_ready = false, attr_ready = false;
    if (fstat(app_fd, &app) || !S_ISDIR(app.st_mode) || fcntl(app_fd, F_GETPATH, app_path) != 0) { result = 1; goto done; }
    int n = snprintf(helper_path, sizeof(helper_path), "%s/Contents/Helpers/zrowui-update", app_path);
    if (n <= 0 || (size_t)n >= sizeof(helper_path)) { result = 1; goto done; }
    helper = open(helper_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (helper < 0 || fstat(helper, &executable) || !S_ISREG(executable.st_mode)) { result = 1; goto done; }
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sock) || pipe(ack)) goto done;
    if (!cloexec(sock[0]) || !cloexec(sock[1]) || !cloexec(ack[0]) || !cloexec(ack[1])) goto done;
    s = fcntl(sock[1], F_DUPFD_CLOEXEC, 10); a = fcntl(ack[1], F_DUPFD_CLOEXEC, 10);
    if (s < 0 || a < 0) goto done;
    if (posix_spawn_file_actions_init(&actions)) goto done; actions_ready = true;
    if (posix_spawn_file_actions_adddup2(&actions, s, 3) || posix_spawn_file_actions_adddup2(&actions, a, 4)) goto done;
    if (posix_spawnattr_init(&attr)) goto done; attr_ready = true;
    if (posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT)) goto done;
    if (fstat(app_fd, &app_after) || !same(&app, &app_after)) { result = 1; goto done; }
    check = open(helper_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (check < 0 || fstat(check, &executable_after) || !same(&executable, &executable_after)) { result = 1; goto done; }
    char *argv[] = { helper_path, NULL }; pid_t pid = -1;
    if (posix_spawn(&pid, helper_path, &actions, &attr, argv, environ) != 0) goto done;
    out->pid = pid; out->socket_fd = sock[0]; sock[0] = -1; out->ack_fd = ack[0]; ack[0] = -1; result = 0;
    if (fstat(app_fd, &app_after) || !same(&app, &app_after)) result = 4;
    if (!close_owned(&check)) result = 4;
    check = open(helper_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (check < 0 || fstat(check, &executable_after) || !same(&executable, &executable_after)) result = 4;
done:
    if (actions_ready && posix_spawn_file_actions_destroy(&actions)) result = 4;
    if (attr_ready && posix_spawnattr_destroy(&attr)) result = 4;
    if (!close_owned(&sock[0])) result = 4; if (!close_owned(&sock[1])) result = 4;
    if (!close_owned(&ack[0])) result = 4; if (!close_owned(&ack[1])) result = 4;
    if (!close_owned(&s)) result = 4; if (!close_owned(&a)) result = 4;
    if (!close_owned(&helper)) result = 4; if (!close_owned(&check)) result = 4;
    return result;
}
