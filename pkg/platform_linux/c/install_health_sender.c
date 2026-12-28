#define _POSIX_C_SOURCE 200809L
#include "install_health_sender.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { EMPTY, ARMED, CONSUMED, POISONED };
static pthread_mutex_t sender_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic bool sender_poisoned = false;
static struct { const void *owner; int response; unsigned char nonce[32]; int state; } sender = { .response = -1 };

static void wipe(void *p, size_t n) { volatile unsigned char *v = p; while (n--) *v++ = 0; }
static bool same_pipe(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && S_ISFIFO(a->st_mode) && S_ISFIFO(b->st_mode);
}
static bool close_owned(int *fd) { if (*fd < 0) return true; int old = *fd; *fd = -1; return close(old) == 0; }

static int32_t unlock_result(int32_t result) {
    int rc = pthread_mutex_unlock(&sender_mu);
    if (rc == 0) return atomic_load_explicit(&sender_poisoned, memory_order_acquire) ? 4 : result;
    atomic_store_explicit(&sender_poisoned, true, memory_order_release);
    return 4;
}

static int32_t try_lock(void) {
    if (atomic_load_explicit(&sender_poisoned, memory_order_acquire)) return 4;
    int rc = pthread_mutex_trylock(&sender_mu);
    if (rc == EBUSY) return 3;
    if (rc != 0) { atomic_store_explicit(&sender_poisoned, true, memory_order_release); return 4; }
    if (atomic_load_explicit(&sender_poisoned, memory_order_acquire)) {
        (void)pthread_mutex_unlock(&sender_mu);
        return 4;
    }
    return 0;
}

/* Write to a pipe without mutating process-wide SIGPIPE handlers (sigpipe.test.ts). */
static ssize_t write_pipe_no_sigpipe(int fd, const void *buf, size_t len, int *saved_errno, bool *mask_failed) {
    *mask_failed = false;
    sigset_t pipe_mask, old_mask, pre_pending, post_pending;
    if (sigemptyset(&pipe_mask) != 0 || sigaddset(&pipe_mask, SIGPIPE) != 0 ||
        pthread_sigmask(SIG_BLOCK, &pipe_mask, &old_mask) != 0) {
        *mask_failed = true;
        *saved_errno = EIO;
        return -1;
    }
    bool was_pending = sigpending(&pre_pending) == 0 && sigismember(&pre_pending, SIGPIPE) == 1;
    ssize_t written = write(fd, buf, len);
    int err = errno;
    if (written < 0 && err == EPIPE && !was_pending &&
        sigpending(&post_pending) == 0 && sigismember(&post_pending, SIGPIPE) == 1) {
        int sig = 0;
        (void)sigwait(&pipe_mask, &sig);
    }
    if (pthread_sigmask(SIG_SETMASK, &old_mask, NULL) != 0) *mask_failed = true;
    *saved_errno = err;
    return written;
}

static int read_challenge(int fd, unsigned char nonce[32]) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return 2;
    int result = 2; unsigned char frame[41]; size_t used = 0;
    unsigned interrupted = 0;
    for (;;) {
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int ready = poll(&p, 1, 0);
        if (ready < 0 && errno == EINTR && ++interrupted < 8) continue;
        if (ready == 0) { result = 1; goto done; }
        if (ready < 0 || !(p.revents & (POLLIN | POLLHUP))) goto done;
        ssize_t n = read(fd, frame + used, sizeof(frame) - used);
        if (n < 0 && errno == EINTR && ++interrupted < 8) continue;
        if (n < 0 && errno == EAGAIN) { result = 1; goto done; }
        if (n < 0) goto done;
        if (n == 0) break;
        used += (size_t)n;
        if (used == sizeof(frame)) { result = 1; goto done; }
    }
    if (used != 40 || memcmp(frame, "ZRWCHL01", 8) != 0) { result = 1; goto done; }
    memcpy(nonce, frame + 8, 32);
    result = 0;
done:
    wipe(frame, sizeof(frame));
    if (fcntl(fd, F_SETFL, flags) != 0) result = 4;
    return result;
}

int32_t zr_install_health_sender_open(const void *owner) {
    if (!owner) return 1;
    int32_t locked = try_lock(); if (locked != 0) return locked;
    if (sender.state == POISONED) return unlock_result(4);
    if (sender.state != EMPTY) return unlock_result(3);
    int read_fd = -1, write_fd = -1;
    struct stat original_read, original_write, copy_read, copy_write, check;
    int read_flags = fcntl(3, F_GETFL), write_flags = fcntl(4, F_GETFL);
    int32_t result = 1;
    if (read_flags < 0 || write_flags < 0 || (read_flags & O_ACCMODE) != O_RDONLY || (write_flags & O_ACCMODE) != O_WRONLY ||
        fstat(3, &original_read) != 0 || fstat(4, &original_write) != 0 || !S_ISFIFO(original_read.st_mode) || !S_ISFIFO(original_write.st_mode) ||
        same_pipe(&original_read, &original_write)) goto done;
    read_fd = fcntl(3, F_DUPFD_CLOEXEC, 5);
    write_fd = fcntl(4, F_DUPFD_CLOEXEC, 5);
    result = 2;
    if (read_fd < 0 || write_fd < 0 || fstat(read_fd, &copy_read) != 0 || fstat(write_fd, &copy_write) != 0 ||
        !same_pipe(&original_read, &copy_read) || !same_pipe(&original_write, &copy_write)) goto done;
    result = read_challenge(read_fd, sender.nonce);
    if (result != 0) goto done;
    if (fcntl(write_fd, F_SETFL, write_flags | O_NONBLOCK) != 0) { result = 2; goto done; }
    if (fstat(3, &check) != 0 || !same_pipe(&original_read, &check) || fstat(4, &check) != 0 || !same_pipe(&original_write, &check)) { result = 4; goto done; }
    int read_close = close(3), write_close = close(4);
    if (read_close != 0 || write_close != 0) { result = 4; goto done; }
    if (!close_owned(&read_fd)) { result = 4; goto done; }
    sender.response = write_fd; write_fd = -1; sender.owner = owner; sender.state = ARMED;
done:;
    bool read_closed = close_owned(&read_fd), write_closed = close_owned(&write_fd);
    if (!read_closed || !write_closed) result = 4;
    if (result != 0) {
        wipe(sender.nonce, sizeof(sender.nonce));
        sender.state = result == 4 ? POISONED : CONSUMED;
        if (result == 4) atomic_store(&sender_poisoned, true);
    }
    return unlock_result(result);
}

int32_t zr_install_health_sender_confirm(const void *owner) {
    if (!owner) return 1;
    int32_t locked = try_lock(); if (locked != 0) return locked;
    if (sender.state == POISONED) return unlock_result(4);
    if (sender.state != ARMED || sender.owner != owner) return unlock_result(3);
    unsigned char frame[40]; memcpy(frame, "ZRWHEA01", 8); memcpy(frame + 8, sender.nonce, 32);
    int write_err = 0;
    bool mask_failed = false;
    ssize_t written = write_pipe_no_sigpipe(sender.response, frame, sizeof(frame), &write_err, &mask_failed);
    int32_t result = mask_failed ? 4 : written == (ssize_t)sizeof(frame) ? 0 : written < 0 && (write_err == EAGAIN || write_err == EPIPE) ? 2 : 4;
    wipe(frame, sizeof(frame)); wipe(sender.nonce, sizeof(sender.nonce)); sender.owner = NULL;
    if (!close_owned(&sender.response)) result = 4;
    sender.state = result == 4 ? POISONED : CONSUMED;
    if (result == 4) atomic_store(&sender_poisoned, true);
    return unlock_result(result);
}

int32_t zr_install_health_sender_close(const void *owner) {
    if (!owner) return 1;
    int32_t locked = try_lock(); if (locked != 0) return locked;
    if (sender.state == POISONED) return unlock_result(4);
    if (sender.state == EMPTY || sender.state == CONSUMED) return unlock_result(0);
    if (sender.owner != owner) return unlock_result(3);
    wipe(sender.nonce, sizeof(sender.nonce)); sender.owner = NULL;
    bool closed = close_owned(&sender.response);
    sender.state = closed ? CONSUMED : POISONED;
    if (!closed) atomic_store(&sender_poisoned, true);
    return unlock_result(closed ? 0 : 4);
}
