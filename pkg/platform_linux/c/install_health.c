#define _POSIX_C_SOURCE 200809L
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "install_health.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int64_t health_now(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) == 0 ? (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000 : -1;
}

static int observe(zr_install_child *child) {
    if (child->reaped) return -1;
    if (child->exited) return 1;
    siginfo_t info = {0};
    int result = -1;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        result = waitid(P_PID, (id_t)child->pid, &info, WEXITED | WNOHANG | WNOWAIT);
        if (result >= 0 || errno != EINTR) break;
    }
    if (result != 0) return -1;
    if (info.si_pid == 0) return 0;
    if (info.si_pid != child->pid) return -1;
    if (info.si_code == CLD_STOPPED || info.si_code == CLD_CONTINUED) return 0;
    if (info.si_code != CLD_EXITED && info.si_code != CLD_KILLED && info.si_code != CLD_DUMPED) return -1;
    child->exited = true;
    child->code = info.si_code;
    child->status = info.si_status;
    return 1;
}

static zr_health_result restore(int fd, int flags, zr_health_result result) {
    return fcntl(fd, F_SETFL, flags) == 0 ? result : ZR_HEALTH_UNCERTAIN;
}

zr_health_result zr_install_health_wait(zr_install_child *child, int fd, const uint8_t nonce[32], uint32_t timeout_ms) {
    if (!child || child->pid <= 1 || child->reaped || fd < 0 || !nonce || timeout_ms > 120000) return ZR_HEALTH_INVALID;
    struct stat info;
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || (flags & O_ACCMODE) != O_RDONLY || fstat(fd, &info) != 0 || !S_ISFIFO(info.st_mode)) return ZR_HEALTH_INVALID;
    if (observe(child) < 0) return ZR_HEALTH_UNCERTAIN;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return ZR_HEALTH_FAILED;
    int64_t now = health_now();
    if (now < 0) return restore(fd, flags, ZR_HEALTH_FAILED);
    int64_t deadline = now + timeout_ms;
    unsigned char frame[41];
    size_t used = 0;
    bool empty_eof = false;
    for (;;) {
        now = health_now();
        if (now < 0) return restore(fd, flags, ZR_HEALTH_FAILED);
        if (now > deadline) return restore(fd, flags, child->exited ? ZR_HEALTH_EXITED : ZR_HEALTH_TIMEOUT);
        int64_t remaining = deadline > now ? deadline - now : 0;
        int wait = remaining > 100 ? 100 : (int)remaining;
        if (empty_eof) {
            if (observe(child) < 0) return restore(fd, flags, ZR_HEALTH_UNCERTAIN);
            if (child->exited) return restore(fd, flags, ZR_HEALTH_EXITED);
            (void)poll(NULL, 0, wait);
            continue;
        }
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int ready = poll(&p, 1, wait);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) return restore(fd, flags, ZR_HEALTH_FAILED);
        if (ready && (p.revents & (POLLIN | POLLHUP))) {
            ssize_t n = read(fd, frame + used, sizeof(frame) - used);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n < 0) return restore(fd, flags, ZR_HEALTH_FAILED);
            if (n == 0) {
                if (used == 0) { empty_eof = true; continue; }
                if (used != 40 || memcmp(frame, "ZRWHEA01", 8) != 0) {
                    int ended = observe(child);
                    if (ended < 0) return restore(fd, flags, ZR_HEALTH_UNCERTAIN);
                    return restore(fd, flags, ended ? ZR_HEALTH_EXITED : ZR_HEALTH_INVALID);
                }
                unsigned diff = 0;
                for (size_t i = 0; i < 32; ++i) diff |= frame[8 + i] ^ nonce[i];
                return restore(fd, flags, diff == 0 ? ZR_HEALTH_CONFIRMED : ZR_HEALTH_INVALID);
            }
            used += (size_t)n;
            if (used == sizeof(frame)) return restore(fd, flags, ZR_HEALTH_INVALID);
            continue;
        }
        if (ready && (p.revents & (POLLERR | POLLNVAL))) return restore(fd, flags, ZR_HEALTH_FAILED);
        if (observe(child) < 0) return restore(fd, flags, ZR_HEALTH_UNCERTAIN);
        now = health_now();
        if (now < 0) return restore(fd, flags, ZR_HEALTH_FAILED);
        if (now >= deadline) return restore(fd, flags, child->exited ? ZR_HEALTH_EXITED : ZR_HEALTH_TIMEOUT);
    }
}

static bool numeric_name(const char *s) {
    if (!s || !*s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) if (!isdigit(*p)) return false;
    return true;
}

static int parse_proc_pgrp(int proc_fd, const char *pid_str, pid_t *out_pgrp, char *out_state) {
    char stat_path[64];
    size_t len = strlen(pid_str);
    if (len == 0 || len > 20) return 0;
    memcpy(stat_path, pid_str, len);
    memcpy(stat_path + len, "/stat", 6);
    int fd = openat(proc_fd, stat_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    char buf[512];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    (void)close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';
    char *rparen = strrchr(buf, ')');
    if (!rparen || rparen[1] != ' ' || !rparen[2]) return -1;
    *out_state = rparen[2];
    const char *p = rparen + 3;
    while (*p == ' ') ++p;
    char *end = NULL;
    (void)strtol(p, &end, 10); /* ppid */
    if (!end || *end != ' ') return -1;
    p = end + 1;
    long pgrp = strtol(p, &end, 10);
    if (!end || (*end != ' ' && *end != '\0')) return -1;
    *out_pgrp = (pid_t)pgrp;
    return 1;
}

static int group_has_others(pid_t pid) {
    DIR *dir = opendir("/proc");
    if (!dir) return -1;
    int proc_fd = dirfd(dir);
    if (proc_fd < 0) { (void)closedir(dir); return -1; }
    int others = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) { if (errno != 0) others = -1; break; }
        if (!numeric_name(entry->d_name)) continue;
        pid_t entry_pid = (pid_t)atoi(entry->d_name);
        if (entry_pid <= 0 || entry_pid == pid) continue;
        pid_t pgrp = 0;
        char state = 0;
        int parsed = parse_proc_pgrp(proc_fd, entry->d_name, &pgrp, &state);
        if (parsed < 0) { others = -1; break; }
        if (parsed > 0 && pgrp == pid && state != 'Z') { others = 1; break; }
    }
    if (closedir(dir) != 0) return -1;
    return others;
}

zr_child_stop_result zr_install_child_stop(zr_install_child *child, uint32_t timeout_ms) {
    if (!child || child->pid <= 1 || child->reaped || timeout_ms == 0 || timeout_ms > 60000) return ZR_CHILD_INVALID;
    if (observe(child) < 0) return ZR_CHILD_UNCERTAIN;
    pid_t pgid = getpgid(child->pid);
    if (pgid != child->pid && !(pgid < 0 && errno == ESRCH && child->exited)) return ZR_CHILD_UNCERTAIN;
    int64_t start = health_now();
    if (start < 0) return ZR_CHILD_UNCERTAIN;
    int sent = 0;
    for (;;) {
        if (observe(child) < 0) return ZR_CHILD_UNCERTAIN;
        int others = group_has_others(child->pid);
        if (others < 0) return ZR_CHILD_UNCERTAIN;
        if (child->exited && others == 0) {
            int status;
            pid_t reaped = -1;
            for (unsigned attempt = 0; attempt < 8; ++attempt) {
                reaped = waitpid(child->pid, &status, WNOHANG);
                if (reaped >= 0 || errno != EINTR) break;
            }
            if (reaped != child->pid) return ZR_CHILD_UNCERTAIN;
            child->reaped = true;
            return ZR_CHILD_STOPPED;
        }
        int64_t now = health_now();
        if (now < 0 || now - start >= timeout_ms) return ZR_CHILD_UNCERTAIN;
        int signal_to_send = now - start >= timeout_ms / 2 ? SIGKILL : SIGTERM;
        if (signal_to_send != sent) {
            if (kill(-child->pid, signal_to_send) != 0 && errno != ESRCH) return ZR_CHILD_UNCERTAIN;
            sent = signal_to_send;
        }
        int remaining = (int)(timeout_ms - (now - start));
        (void)poll(NULL, 0, remaining < 20 ? remaining : 20);
    }
}

zr_child_stop_result zr_install_suspended_stop(zr_install_child *child, uint32_t timeout_ms) {
    if (!child || child->pid <= 1 || child->reaped || timeout_ms == 0 || timeout_ms > 60000) return ZR_CHILD_INVALID;
    int state = observe(child);
    if (state < 0) return ZR_CHILD_UNCERTAIN;
    if (!state && kill(child->pid, SIGKILL) != 0 && errno != ESRCH) return ZR_CHILD_UNCERTAIN;
    int64_t start = health_now();
    if (start < 0) return ZR_CHILD_UNCERTAIN;
    while (!child->exited) {
        state = observe(child);
        if (state < 0) return ZR_CHILD_UNCERTAIN;
        if (state > 0) break;
        int64_t now = health_now();
        if (now < 0 || now - start >= timeout_ms) return ZR_CHILD_UNCERTAIN;
        int remaining = (int)(timeout_ms - (now - start));
        (void)poll(NULL, 0, remaining < 20 ? remaining : 20);
    }
    int status;
    pid_t reaped = -1;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        reaped = waitpid(child->pid, &status, WNOHANG);
        if (reaped >= 0 || errno != EINTR) break;
    }
    if (reaped != child->pid) return ZR_CHILD_UNCERTAIN;
    child->reaped = true;
    return ZR_CHILD_STOPPED;
}

int zr_install_peer_cred(int sock_fd, int32_t *out_pid, uint32_t *out_uid) {
    if (sock_fd < 0 || !out_pid || !out_uid) return -1;
    struct ucred cred = {0};
    socklen_t len = sizeof(cred);
    if (getsockopt(sock_fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 || len != sizeof(cred)) return -1;
    if (cred.pid <= 1) return -1;
    *out_pid = (int32_t)cred.pid;
    *out_uid = (uint32_t)cred.uid;
    return 0;
}
