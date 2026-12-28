#define _POSIX_C_SOURCE 200809L
#include "install_metadata_pipe.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int64_t now_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) == 0 ? (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000 : -1;
}

static bool stream_socket(int fd) {
    int type = 0; socklen_t len = sizeof(type);
    return fd >= 0 && getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) == 0 && type == SOCK_STREAM;
}

static ssize_t write_no_sigpipe(int fd, const void *buf, size_t len, int *saved_errno, bool *mask_failed) {
    *mask_failed = false;
    sigset_t pipe_mask, old_mask, pre_pending, post_pending;
    if (sigemptyset(&pipe_mask) != 0 || sigaddset(&pipe_mask, SIGPIPE) != 0 ||
        pthread_sigmask(SIG_BLOCK, &pipe_mask, &old_mask) != 0) {
        *mask_failed = true;
        *saved_errno = EIO;
        return -1;
    }
    bool was_pending = sigpending(&pre_pending) == 0 && sigismember(&pre_pending, SIGPIPE) == 1;
    ssize_t n = write(fd, buf, len);
    int err = errno;
    if (n < 0 && err == EPIPE && !was_pending &&
        sigpending(&post_pending) == 0 && sigismember(&post_pending, SIGPIPE) == 1) {
        int sig = 0;
        (void)sigwait(&pipe_mask, &sig);
    }
    if (pthread_sigmask(SIG_SETMASK, &old_mask, NULL) != 0) *mask_failed = true;
    *saved_errno = err;
    return n;
}

zr_meta_result zr_install_hello_write(int socket_fd, int ack_fd, uint32_t timeout_ms) {
    if (!stream_socket(socket_fd) || timeout_ms > 60000) return ZR_META_INVALID;
    int64_t start = now_ms(); if (start < 0) return ZR_META_FAILED;
    for (;;) {
        int64_t now = now_ms(); if (now < 0) return ZR_META_FAILED;
        struct pollfd p = { .fd = socket_fd, .events = POLLOUT };
        int ready = poll(&p, 1, start + timeout_ms > now ? (int)(start + timeout_ms - now) : 0);
        if (ready < 0 && errno == EINTR) { if (now_ms() >= start + timeout_ms) return ZR_META_TIMEOUT; continue; }
        if (ready <= 0 || !(p.revents & POLLOUT)) return ready == 0 ? ZR_META_TIMEOUT : ZR_META_FAILED;
        ssize_t n = send(socket_fd, "H", 1, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) { if (now_ms() >= start + timeout_ms) return ZR_META_TIMEOUT; continue; }
        if (n != 1) return ZR_META_FAILED;
        break;
    }
    int64_t now = now_ms(); if (now < 0) return ZR_META_UNCERTAIN;
    uint32_t left = start + timeout_ms > now ? (uint32_t)(start + timeout_ms - now) : 0;
    return zr_install_metadata_write(ack_fd, (const uint8_t *)"ZRWHEL01", 8, left) == ZR_META_OK ? ZR_META_OK : ZR_META_UNCERTAIN;
}

zr_meta_result zr_install_hello_read(int socket_fd, int ack_fd, uint32_t timeout_ms) {
    struct stat info; int flags;
    if (!stream_socket(socket_fd) || timeout_ms > 60000 || fstat(ack_fd, &info) || !S_ISFIFO(info.st_mode) ||
        (flags = fcntl(ack_fd, F_GETFL)) < 0 || (flags & O_ACCMODE) != O_RDONLY) return ZR_META_INVALID;
    if (fcntl(ack_fd, F_SETFL, flags | O_NONBLOCK) != 0) return ZR_META_FAILED;
    int64_t start = now_ms(); zr_meta_result result = ZR_META_OK; size_t used = 0; unsigned char frame[8];
    if (start < 0) result = ZR_META_FAILED;
    while (result == ZR_META_OK && used < sizeof(frame)) {
        int64_t now = now_ms(); if (now < 0) { result = ZR_META_FAILED; break; }
        struct pollfd p = { .fd = ack_fd, .events = POLLIN };
        int ready = poll(&p, 1, start + timeout_ms > now ? (int)(start + timeout_ms - now) : 0);
        if (ready < 0 && errno == EINTR) { if (now_ms() >= start + timeout_ms) result = ZR_META_TIMEOUT; continue; }
        if (ready <= 0 || !(p.revents & POLLIN)) { result = ready == 0 ? ZR_META_TIMEOUT : ZR_META_FAILED; break; }
        ssize_t n = read(ack_fd, frame + used, sizeof(frame) - used);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) { if (now_ms() >= start + timeout_ms) result = ZR_META_TIMEOUT; continue; }
        if (n <= 0) { result = ZR_META_FAILED; break; }
        used += (size_t)n;
    }
    if (fcntl(ack_fd, F_SETFL, flags) != 0) return ZR_META_UNCERTAIN;
    if (result != ZR_META_OK) return used ? ZR_META_UNCERTAIN : result;
    if (memcmp(frame, "ZRWHEL01", 8) != 0) return ZR_META_INVALID;
    for (;;) {
        int64_t now = now_ms(); if (now < 0) return ZR_META_FAILED;
        struct pollfd p = { .fd = socket_fd, .events = POLLIN };
        int ready = poll(&p, 1, start + timeout_ms > now ? (int)(start + timeout_ms - now) : 0);
        if (ready < 0 && errno == EINTR) { if (now_ms() >= start + timeout_ms) return ZR_META_TIMEOUT; continue; }
        return ready > 0 && (p.revents & POLLIN) ? ZR_META_OK : ready == 0 ? ZR_META_TIMEOUT : ZR_META_FAILED;
    }
}

zr_meta_result zr_install_metadata_write(int fd, const uint8_t *bytes, size_t length, uint32_t timeout_ms) {
    struct stat info; int flags;
    if (fd < 0 || !bytes || length == 0 || length > 2 * 1024 * 1024 + 68 || timeout_ms > 120000 ||
        fstat(fd, &info) || !S_ISFIFO(info.st_mode) || (flags = fcntl(fd, F_GETFL)) < 0 || (flags & O_ACCMODE) != O_WRONLY) return ZR_META_INVALID;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return ZR_META_FAILED;
    int64_t start = now_ms(); size_t used = 0; zr_meta_result result = ZR_META_OK;
    if (start < 0) result = ZR_META_FAILED;
    while (result == ZR_META_OK && used < length) {
        int64_t now = now_ms(); if (now < 0) { result = ZR_META_FAILED; break; }
        int64_t deadline = start + timeout_ms;
        struct pollfd p = { .fd = fd, .events = POLLOUT };
        int ready = poll(&p, 1, deadline > now ? (int)(deadline - now) : 0);
        if (ready < 0 && errno == EINTR) { if (now_ms() >= deadline) { result = ZR_META_TIMEOUT; break; } continue; }
        if (ready <= 0 || !(p.revents & POLLOUT)) { result = ready == 0 ? ZR_META_TIMEOUT : ZR_META_FAILED; break; }
        int err = 0; bool mask_failed = false;
        ssize_t n = write_no_sigpipe(fd, bytes + used, length - used, &err, &mask_failed);
        if (mask_failed) { result = ZR_META_UNCERTAIN; break; }
        if (n < 0 && (err == EINTR || err == EAGAIN)) { if (now_ms() >= deadline) { result = ZR_META_TIMEOUT; break; } continue; }
        if (n <= 0) { result = ZR_META_FAILED; break; }
        used += (size_t)n;
    }
    if (fcntl(fd, F_SETFL, flags) != 0) return ZR_META_UNCERTAIN;
    return result != ZR_META_OK && used ? ZR_META_UNCERTAIN : result;
}

zr_meta_result zr_install_metadata_read(int fd, uint8_t *buffer, size_t capacity, size_t *used, uint32_t timeout_ms) {
    if (!used) return ZR_META_INVALID;
    *used = 0;
    struct stat info; int flags;
    if (fd < 0 || !buffer || capacity == 0 || capacity > 2 * 1024 * 1024 + 68 || timeout_ms > 120000 ||
        fstat(fd, &info) != 0 || !S_ISFIFO(info.st_mode) || (flags = fcntl(fd, F_GETFL)) < 0 ||
        (flags & O_ACCMODE) != O_RDONLY) return ZR_META_INVALID;
    int64_t now = now_ms(); if (now < 0) return ZR_META_FAILED;
    int64_t deadline = now + timeout_ms;
    for (;;) {
        now = now_ms(); if (now < 0) return ZR_META_FAILED;
        int wait = deadline > now ? (int)(deadline - now) : 0;
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int ready = poll(&p, 1, wait);
        if (ready < 0 && errno == EINTR) { if (now_ms() >= deadline) return ZR_META_TIMEOUT; continue; }
        if (ready < 0) return ZR_META_FAILED;
        if (ready == 0) return ZR_META_TIMEOUT;
        if (!(p.revents & (POLLIN | POLLHUP))) return ZR_META_FAILED;
        uint8_t extra;
        uint8_t *destination = *used == capacity ? &extra : buffer + *used;
        size_t room = *used == capacity ? 1 : capacity - *used;
        ssize_t n = read(fd, destination, room);
        if (n < 0 && errno == EINTR) { if (now_ms() >= deadline) return ZR_META_TIMEOUT; continue; }
        if (n < 0) return ZR_META_FAILED;
        if (n == 0) return ZR_META_OK;
        if (*used == capacity) return ZR_META_INVALID;
        *used += (size_t)n;
    }
}

zr_meta_result zr_install_ack_write(int fd, const uint8_t nonce[32], uint32_t timeout_ms) {
    struct stat info; int flags;
    if (fd < 0 || !nonce || timeout_ms > 60000 || fstat(fd, &info) != 0 || !S_ISFIFO(info.st_mode) ||
        (flags = fcntl(fd, F_GETFL)) < 0 || (flags & O_ACCMODE) != O_WRONLY) return ZR_META_INVALID;
    int64_t start = now_ms(); if (start < 0) return ZR_META_FAILED;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return ZR_META_FAILED;
    unsigned char frame[40]; memcpy(frame, "ZRWACK01", 8); memcpy(frame + 8, nonce, 32);
    size_t used = 0; zr_meta_result result = ZR_META_OK; int64_t deadline = start + timeout_ms;
    while (used < sizeof(frame)) {
        int64_t now = now_ms(); if (now < 0) { result = ZR_META_FAILED; break; }
        int wait = deadline > now ? (int)(deadline - now) : 0;
        struct pollfd p = { .fd = fd, .events = POLLOUT };
        int ready = poll(&p, 1, wait);
        if (ready < 0 && errno == EINTR) { if (now_ms() >= deadline) { result = ZR_META_TIMEOUT; break; } continue; }
        if (ready < 0) { result = ZR_META_FAILED; break; }
        if (ready == 0) { result = ZR_META_TIMEOUT; break; }
        if (!(p.revents & POLLOUT)) { result = ZR_META_FAILED; break; }
        int err = 0; bool mask_failed = false;
        ssize_t n = write_no_sigpipe(fd, frame + used, sizeof(frame) - used, &err, &mask_failed);
        if (mask_failed) { result = ZR_META_UNCERTAIN; break; }
        if (n < 0 && (err == EINTR || err == EAGAIN)) { if (now_ms() >= deadline) { result = ZR_META_TIMEOUT; break; } continue; }
        if (n <= 0) { result = ZR_META_FAILED; break; }
        used += (size_t)n;
    }
    if (fcntl(fd, F_SETFL, flags) != 0) result = ZR_META_UNCERTAIN;
    return result;
}
