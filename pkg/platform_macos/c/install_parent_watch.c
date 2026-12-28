#include "install_parent_watch.h"
#include <bsm/audit.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <mach/message.h>
#include <string.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static zr_parent_result failed_close(zr_install_parent_watch *watch, zr_parent_result result) {
    int fd = watch->queue_fd;
    if (fd == -2) return ZR_PARENT_UNCERTAIN;
    if (fd < 0) return result;
    watch->queue_fd = -2;
    if (close(fd) != 0) return ZR_PARENT_UNCERTAIN;
    watch->queue_fd = -1;
    return result;
}
void zr_install_parent_init(zr_install_parent_watch *watch) {
    if (watch) *watch = (zr_install_parent_watch){ .queue_fd = -1 };
}
zr_parent_result zr_install_parent_arm(zr_install_parent_watch *watch, int peer_socket) {
    if (!watch || watch->queue_fd != -1) return ZR_PARENT_INVALID;
    *watch = (zr_install_parent_watch){ .queue_fd = -1 };
    struct sockaddr_storage addr;
    socklen_t addr_size = sizeof(addr);
    int type = 0;
    socklen_t type_size = sizeof(type);
    audit_token_t token;
    socklen_t token_size = sizeof(token);
    if (peer_socket < 0 || getpeername(peer_socket, (struct sockaddr *)&addr, &addr_size) != 0 ||
        addr.ss_family != AF_UNIX || getsockopt(peer_socket, SOL_SOCKET, SO_TYPE, &type, &type_size) != 0 ||
        type_size != sizeof(type) || type != SOCK_STREAM ||
        getsockopt(peer_socket, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &token_size) != 0 || token_size != sizeof(token))
        return ZR_PARENT_INVALID;
    typedef pid_t (*fn_token_pid)(audit_token_t);
    typedef uid_t (*fn_token_euid)(audit_token_t);
    static fn_token_pid s_token_pid;
    static fn_token_euid s_token_euid;
    static int s_bsm_init;
    if (!s_bsm_init) {
        void *h = dlopen("/usr/lib/libbsm.0.dylib", RTLD_LAZY | RTLD_LOCAL);
        if (h) {
            s_token_pid = (fn_token_pid)dlsym(h, "audit_token_to_pid");
            s_token_euid = (fn_token_euid)dlsym(h, "audit_token_to_euid");
        }
        s_bsm_init = 1;
    }
    if (!s_token_pid || !s_token_euid) return ZR_PARENT_FAILED;
    pid_t pid = s_token_pid(token);
    if (pid <= 1 || pid == getpid() || s_token_euid(token) != geteuid()) return ZR_PARENT_INVALID;
    watch->queue_fd = kqueue();
    if (watch->queue_fd < 0) return ZR_PARENT_FAILED;
    if (fcntl(watch->queue_fd, F_SETFD, FD_CLOEXEC) != 0) return failed_close(watch, ZR_PARENT_FAILED);
    struct kevent change;
    EV_SET(&change, (uintptr_t)pid, EVFILT_PROC, EV_ADD | EV_ENABLE | EV_ONESHOT, NOTE_EXIT, 0, 0);
    if (kevent(watch->queue_fd, &change, 1, NULL, 0, NULL) != 0) return failed_close(watch, ZR_PARENT_FAILED);
    /* Registration is tied to the kernel process object. Checking the audit token afterwards refuses
     * PID reuse between socket creation and registration. If the original already exited, fail closed. */
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath_audittoken(&token, path, sizeof(path)) <= 0) return failed_close(watch, ZR_PARENT_FAILED);
    watch->pid = pid;
    return ZR_PARENT_OK;
}
static int64_t now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
zr_parent_result zr_install_parent_wait(zr_install_parent_watch *watch, uint32_t timeout_ms) {
    if (!watch || watch->queue_fd < 0 || watch->pid <= 1 || timeout_ms > 120000) return ZR_PARENT_INVALID;
    if (watch->observed) return ZR_PARENT_OK;
    int64_t now = now_ms();
    if (now < 0) return ZR_PARENT_FAILED;
    int64_t deadline = now + timeout_ms;
    for (;;) {
        now = now_ms();
        if (now < 0) return ZR_PARENT_FAILED;
        int64_t remaining = deadline > now ? deadline - now : 0;
        struct timespec timeout = { .tv_sec = remaining / 1000, .tv_nsec = (remaining % 1000) * 1000000 };
        struct kevent event;
        int result = kevent(watch->queue_fd, NULL, 0, &event, 1, &timeout);
        if (result < 0) {
            if (errno == EINTR) continue;
            return ZR_PARENT_FAILED;
        }
        if (result == 0) return ZR_PARENT_TIMEOUT;
        if (result != 1 || event.ident != (uintptr_t)watch->pid || event.filter != EVFILT_PROC ||
            (event.flags & EV_ERROR) || !(event.fflags & NOTE_EXIT)) return ZR_PARENT_FAILED;
        watch->observed = true;
        return ZR_PARENT_OK;
    }
}
zr_parent_result zr_install_parent_close(zr_install_parent_watch *watch) {
    if (!watch) return ZR_PARENT_INVALID;
    return failed_close(watch, ZR_PARENT_OK);
}
