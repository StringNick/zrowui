#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // F_DUPFD_CLOEXEC, which -std=c11 hides
#endif
// Bounded sender for inherited pending-update health capability (fds 3 & 4).
// Uses F_SETNOSIGPIPE on Darwin and MSG_NOSIGNAL / safe handling on Linux.
// All symbols prefixed zr_posix_* to avoid Wave 4 collisions.
#include "install_health_sender.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { S_EMPTY = 0, S_ARMED = 1, S_CONSUMED = 2, S_POISONED = 3 };

static pthread_mutex_t g_sender_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic bool g_sender_poisoned = false;
static struct {
    uint64_t owner;
    int response_fd;
    unsigned char nonce[32];
    int state;
} g_sender = { .owner = 0, .response_fd = -1, .state = S_EMPTY };

static void wipe(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

static bool same_pipe(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           S_ISFIFO(a->st_mode) && S_ISFIFO(b->st_mode);
}

static bool close_owned(int *fd) {
    if (*fd < 0) return true;
    int old = *fd;
    *fd = -1;
    return close(old) == 0;
}

static int32_t unlock_result(int32_t result) {
    int rc = pthread_mutex_unlock(&g_sender_mu);
    if (rc == 0) return atomic_load_explicit(&g_sender_poisoned, memory_order_acquire) ? 4 : result;
    atomic_store_explicit(&g_sender_poisoned, true, memory_order_release);
    return 4;
}

static int32_t try_lock(void) {
    if (atomic_load_explicit(&g_sender_poisoned, memory_order_acquire)) return 4;
    int rc = pthread_mutex_trylock(&g_sender_mu);
    if (rc == EBUSY) return 3;
    if (rc != 0) {
        atomic_store_explicit(&g_sender_poisoned, true, memory_order_release);
        return 4;
    }
    if (atomic_load_explicit(&g_sender_poisoned, memory_order_acquire)) {
        (void)pthread_mutex_unlock(&g_sender_mu);
        return 4;
    }
    return 0;
}

static int read_challenge(int fd, unsigned char nonce[32]) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return 2;
    int result = 2;
    unsigned char frame[41];
    size_t used = 0;
    unsigned interrupted = 0;
    for (;;) {
        struct pollfd p = { .fd = fd, .events = POLLIN, .revents = 0 };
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

int32_t zr_posix_health_sender_open(uint64_t owner_token) {
    if (owner_token == 0u) return 1;
    int32_t locked = try_lock();
    if (locked != 0) return locked;
    if (g_sender.state == S_POISONED) return unlock_result(4);
    if (g_sender.state != S_EMPTY) return unlock_result(3);
    int read_fd = -1, write_fd = -1;
    struct stat orig_r, orig_w, copy_r, copy_w, chk;
    int r_fl = fcntl(3, F_GETFL), w_fl = fcntl(4, F_GETFL);
    int32_t result = 1;
    if (r_fl < 0 || w_fl < 0 || (r_fl & O_ACCMODE) != O_RDONLY || (w_fl & O_ACCMODE) != O_WRONLY ||
        fstat(3, &orig_r) != 0 || fstat(4, &orig_w) != 0 ||
        !S_ISFIFO(orig_r.st_mode) || !S_ISFIFO(orig_w.st_mode) ||
        same_pipe(&orig_r, &orig_w)) {
        goto done;
    }
    read_fd = fcntl(3, F_DUPFD_CLOEXEC, 5);
    write_fd = fcntl(4, F_DUPFD_CLOEXEC, 5);
    result = 2;
    if (read_fd < 0 || write_fd < 0 ||
        fstat(read_fd, &copy_r) != 0 || fstat(write_fd, &copy_w) != 0 ||
        !same_pipe(&orig_r, &copy_r) || !same_pipe(&orig_w, &copy_w)) {
        goto done;
    }
    result = read_challenge(read_fd, g_sender.nonce);
    if (result != 0) goto done;
#if defined(F_SETNOSIGPIPE)
    if (fcntl(write_fd, F_SETNOSIGPIPE, 1) != 0) { result = 2; goto done; }
#endif
    if (fcntl(write_fd, F_SETFL, w_fl | O_NONBLOCK) != 0) { result = 2; goto done; }
    if (fstat(3, &chk) != 0 || !same_pipe(&orig_r, &chk) ||
        fstat(4, &chk) != 0 || !same_pipe(&orig_w, &chk)) {
        result = 4;
        goto done;
    }
    if (close(3) != 0 || close(4) != 0) { result = 4; goto done; }
    if (!close_owned(&read_fd)) { result = 4; goto done; }
    g_sender.response_fd = write_fd;
    write_fd = -1;
    g_sender.owner = owner_token;
    g_sender.state = S_ARMED;
done:;
    bool rc_ok = close_owned(&read_fd);
    bool wc_ok = close_owned(&write_fd);
    if (!rc_ok || !wc_ok) result = 4;
    if (result != 0) {
        wipe(g_sender.nonce, sizeof(g_sender.nonce));
        g_sender.state = (result == 4) ? S_POISONED : S_CONSUMED;
        if (result == 4) atomic_store_explicit(&g_sender_poisoned, true, memory_order_release);
    }
    return unlock_result(result);
}

int32_t zr_posix_health_sender_confirm(uint64_t owner_token) {
    if (owner_token == 0u) return 1;
    int32_t locked = try_lock();
    if (locked != 0) return locked;
    if (g_sender.state == S_POISONED) return unlock_result(4);
    if (g_sender.state != S_ARMED || g_sender.owner != owner_token) return unlock_result(3);
    unsigned char frame[40];
    memcpy(frame, "ZRWHEA01", 8);
    memcpy(frame + 8, g_sender.nonce, 32);
    ssize_t written = write(g_sender.response_fd, frame, sizeof(frame));
    int32_t result = (written == (ssize_t)sizeof(frame)) ? 0
                   : (written < 0 && (errno == EAGAIN || errno == EPIPE)) ? 2
                   : 4;
    wipe(frame, sizeof(frame));
    wipe(g_sender.nonce, sizeof(g_sender.nonce));
    g_sender.owner = 0;
    if (!close_owned(&g_sender.response_fd)) result = 4;
    g_sender.state = (result == 4) ? S_POISONED : S_CONSUMED;
    if (result == 4) atomic_store_explicit(&g_sender_poisoned, true, memory_order_release);
    return unlock_result(result);
}

int32_t zr_posix_health_sender_close(uint64_t owner_token) {
    if (owner_token == 0u) return 1;
    int32_t locked = try_lock();
    if (locked != 0) return locked;
    if (g_sender.state == S_POISONED) return unlock_result(4);
    if (g_sender.state == S_EMPTY || g_sender.state == S_CONSUMED) return unlock_result(0);
    if (g_sender.owner != owner_token) return unlock_result(3);
    wipe(g_sender.nonce, sizeof(g_sender.nonce));
    g_sender.owner = 0;
    bool closed = close_owned(&g_sender.response_fd);
    g_sender.state = closed ? S_CONSUMED : S_POISONED;
    if (!closed) atomic_store_explicit(&g_sender_poisoned, true, memory_order_release);
    return unlock_result(closed ? 0 : 4);
}
