#include "install_fd_transfer.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int64_t millis(void) {
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC, &now) == 0 ? (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 : -1;
}
static bool unix_stream(int fd) {
    struct sockaddr_storage peer;
    socklen_t length = sizeof(peer), size = sizeof(int);
    int type = 0;
    return fd >= 0 && getpeername(fd, (struct sockaddr *)&peer, &length) == 0 && peer.ss_family == AF_UNIX &&
        getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size) == 0 && size == sizeof(type) && type == SOCK_STREAM;
}
static zr_fd_result ready(int fd, short events, int64_t deadline) {
    for (;;) {
        int64_t now = millis();
        if (now < 0) return ZR_FD_FAILED;
        int wait = deadline > now ? (int)(deadline - now) : 0;
        struct pollfd pollfd = { .fd = fd, .events = events };
        int n = poll(&pollfd, 1, wait);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return ZR_FD_FAILED;
        if (n == 0) return ZR_FD_TIMEOUT;
        if (pollfd.revents & events) return ZR_FD_OK;
        return ZR_FD_FAILED;
    }
}
zr_fd_result zr_install_fds_send(int socket_fd, const int fds[ZR_INSTALL_FD_COUNT], uint32_t timeout_ms) {
    if (!fds || timeout_ms > 120000 || !unix_stream(socket_fd)) return ZR_FD_INVALID;
    for (int i = 0; i < ZR_INSTALL_FD_COUNT; ++i) if (fcntl(fds[i], F_GETFD) < 0) return ZR_FD_INVALID;
    int on = 1;
    if (setsockopt(socket_fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) != 0) return ZR_FD_FAILED;
    int64_t now = millis(); if (now < 0) return ZR_FD_FAILED;
    zr_fd_result result = ready(socket_fd, POLLOUT, now + timeout_ms);
    if (result != ZR_FD_OK) return result;
    char marker = 'F';
    struct iovec io = { .iov_base = &marker, .iov_len = 1 };
    union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int) * ZR_INSTALL_FD_COUNT)]; } control = {0};
    struct msghdr msg = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes) };
    struct cmsghdr *header = CMSG_FIRSTHDR(&msg);
    header->cmsg_level = SOL_SOCKET; header->cmsg_type = SCM_RIGHTS; header->cmsg_len = CMSG_LEN(sizeof(int) * ZR_INSTALL_FD_COUNT);
    memcpy(CMSG_DATA(header), fds, sizeof(int) * ZR_INSTALL_FD_COUNT);
    return sendmsg(socket_fd, &msg, MSG_DONTWAIT) == 1 ? ZR_FD_OK : ZR_FD_UNCERTAIN;
}
static zr_fd_result close_received(int *fds, size_t count, zr_fd_result result) {
    bool failed = false;
    for (size_t i = 0; i < count; ++i) if (close(fds[i]) != 0) failed = true;
    return failed ? ZR_FD_UNCERTAIN : result;
}
zr_fd_result zr_install_fds_receive(int socket_fd, int out[ZR_INSTALL_FD_COUNT], uint32_t timeout_ms) {
    if (!out) return ZR_FD_INVALID;
    for (int i = 0; i < ZR_INSTALL_FD_COUNT; ++i) out[i] = -1;
    if (timeout_ms > 120000 || !unix_stream(socket_fd)) return ZR_FD_INVALID;
    int64_t now = millis(); if (now < 0) return ZR_FD_FAILED;
    int64_t deadline = now + timeout_ms;
    for (;;) {
        zr_fd_result result = ready(socket_fd, POLLIN, deadline);
        if (result != ZR_FD_OK) return result;
        char marker = 0;
        struct iovec io = { .iov_base = &marker, .iov_len = 1 };
        union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int) * (ZR_INSTALL_FD_COUNT + 1))]; } control = {0};
        struct msghdr msg = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes) };
        ssize_t got = recvmsg(socket_fd, &msg, MSG_DONTWAIT);
        if (got < 0 && (errno == EINTR || errno == EAGAIN)) {
            int64_t current = millis();
            if (current < 0) return ZR_FD_FAILED;
            if (current >= deadline) return ZR_FD_TIMEOUT;
            continue;
        }
        if (got < 0) return ZR_FD_FAILED;
        // Darwin installs even fds omitted from a truncated ancillary buffer. Only process exit can close them safely.
        if (msg.msg_flags & MSG_CTRUNC) _exit(ZR_INSTALL_FD_TRUNCATED_EXIT);
        int received[ZR_INSTALL_FD_COUNT + 1]; size_t count = 0; bool bad = got != 1 || marker != 'F';
        for (struct cmsghdr *header = CMSG_FIRSTHDR(&msg); header; header = CMSG_NXTHDR(&msg, header)) {
            size_t offset = (size_t)((unsigned char *)header - control.bytes);
            if (offset > msg.msg_controllen || header->cmsg_len < CMSG_LEN(0) || header->cmsg_len > msg.msg_controllen - offset)
                _exit(ZR_INSTALL_FD_TRUNCATED_EXIT);
            if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) _exit(ZR_INSTALL_FD_TRUNCATED_EXIT);
            size_t len = header->cmsg_len - CMSG_LEN(0);
            if (len % sizeof(int)) _exit(ZR_INSTALL_FD_TRUNCATED_EXIT);
            size_t n = len / sizeof(int);
            if (count + n > ZR_INSTALL_FD_COUNT + 1) _exit(ZR_INSTALL_FD_TRUNCATED_EXIT);
            memcpy(received + count, CMSG_DATA(header), n * sizeof(int)); count += n;
        }
        if (bad || count != ZR_INSTALL_FD_COUNT) return close_received(received, count, ZR_FD_INVALID);
        for (size_t i = 0; i < count; ++i) {
            int flags = fcntl(received[i], F_GETFD);
            if (flags < 0 || fcntl(received[i], F_SETFD, flags | FD_CLOEXEC) < 0) return close_received(received, count, ZR_FD_FAILED);
        }
        memcpy(out, received, sizeof(int) * ZR_INSTALL_FD_COUNT);
        return ZR_FD_OK;
    }
}
