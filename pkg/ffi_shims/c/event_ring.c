#include "event_ring.h"

#ifdef __wasm__

int32_t zrowui_shim_event_ring_create(uint64_t *out_handle) {
    if (out_handle) *out_handle = 0u;
    return -1;
}
void zrowui_shim_event_ring_destroy(uint64_t handle) { (void)handle; }
uint64_t zrowui_shim_event_ring_base_ptr(uint64_t handle) { (void)handle; return 0u; }
uint32_t zrowui_shim_event_ring_size(uint64_t handle) { (void)handle; return 0u; }
int32_t zrowui_shim_event_ring_read_fd(uint64_t handle) { (void)handle; return -1; }
int32_t zrowui_shim_event_ring_take_read_fd(uint64_t handle) { (void)handle; return -1; }
int32_t zrowui_shim_event_ring_ring_doorbell(uint64_t handle) { (void)handle; return -1; }
int32_t zrowui_shim_event_ring_drain_doorbell(uint64_t handle) { (void)handle; return -1; }
int32_t zrowui_shim_event_ring_shutdown_write(uint64_t handle) { (void)handle; return -1; }
int32_t zrowui_shim_event_ring_write_u32(uint64_t handle, uint32_t offset, uint32_t value) {
    (void)handle; (void)offset; (void)value; return -1;
}
uint64_t zrowui_shim_event_ring_guard_addr(uint64_t handle, uint32_t which) {
    (void)handle; (void)which; return 0u;
}
uint64_t zrowui_shim_event_ring_page_size(void) { return 65536u; }

#else

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef struct ZrowuiEventRing {
    uint8_t *map_base;
    size_t map_len;
    size_t page_size;
    uint8_t *data_ptr;
    uint32_t data_size;
    HANDLE event;
    int read_taken;
    volatile LONG pending;
    volatile LONG write_closed;
} ZrowuiEventRing;

uint64_t zrowui_shim_event_ring_page_size(void) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (si.dwPageSize > 0) ? (uint64_t)si.dwPageSize : 4096u;
}

int32_t zrowui_shim_event_ring_create(uint64_t *out_handle) {
    if (out_handle == NULL) {
        return -EINVAL;
    }
    *out_handle = 0;

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    size_t page_size = (si.dwPageSize > 0) ? (size_t)si.dwPageSize : 4096u;
    if ((ZROWUI_EVENT_RING_BYTES % page_size) != 0) {
        return -EINVAL;
    }

    size_t map_len = (size_t)ZROWUI_EVENT_RING_BYTES + 2u * page_size;
    void *raw = VirtualAlloc(NULL, map_len, MEM_RESERVE, PAGE_NOACCESS);
    if (raw == NULL) {
        DWORD err = GetLastError();
        return -(err != 0 ? (int32_t)err : ENOMEM);
    }

    uint8_t *base = (uint8_t *)raw;
    uint8_t *data = base + page_size;
    if (VirtualAlloc(data, ZROWUI_EVENT_RING_BYTES, MEM_COMMIT, PAGE_READWRITE) == NULL) {
        DWORD err = GetLastError();
        VirtualFree(raw, 0, MEM_RELEASE);
        return -(err != 0 ? (int32_t)err : ENOMEM);
    }

    HANDLE ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (ev == NULL) {
        DWORD err = GetLastError();
        VirtualFree(raw, 0, MEM_RELEASE);
        return -(err != 0 ? (int32_t)err : EIO);
    }

    ZrowuiEventRing *er = (ZrowuiEventRing *)calloc(1, sizeof(ZrowuiEventRing));
    if (er == NULL) {
        CloseHandle(ev);
        VirtualFree(raw, 0, MEM_RELEASE);
        return -ENOMEM;
    }
    er->map_base = base;
    er->map_len = map_len;
    er->page_size = page_size;
    er->data_ptr = data;
    er->data_size = ZROWUI_EVENT_RING_BYTES;
    er->event = ev;
    er->read_taken = 0;
    er->pending = 0;
    er->write_closed = 0;

    *out_handle = (uint64_t)(uintptr_t)er;
    return 0;
}

void zrowui_shim_event_ring_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->event != NULL && !er->read_taken) {
        CloseHandle(er->event);
    }
    er->event = NULL;
    if (er->map_base != NULL) {
        VirtualFree(er->map_base, 0, MEM_RELEASE);
        er->map_base = NULL;
        er->map_len = 0;
        er->data_ptr = NULL;
    }
    free(er);
}

static int32_t win_handle_to_i32(HANDLE h) {
    uintptr_t v = (uintptr_t)h;
    if (h == NULL || v > 0x7fffffffu) {
        return -1;
    }
    return (int32_t)(uint32_t)v;
}

int32_t zrowui_shim_event_ring_read_fd(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->read_taken || er->event == NULL) {
        return -1;
    }
    return win_handle_to_i32(er->event);
}

int32_t zrowui_shim_event_ring_take_read_fd(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->read_taken || er->event == NULL) {
        return -1;
    }
    int32_t fd = win_handle_to_i32(er->event);
    if (fd < 0) {
        return -1;
    }
    er->read_taken = 1;
    return fd;
}

int32_t zrowui_shim_event_ring_ring_doorbell(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->event == NULL || InterlockedCompareExchange(&er->write_closed, 0, 0) != 0) {
        return 0;
    }
    InterlockedIncrement(&er->pending);
    SetEvent(er->event);
    return 1;
}

int32_t zrowui_shim_event_ring_drain_doorbell(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->event == NULL) {
        return -2;
    }
    LONG n = InterlockedExchange(&er->pending, 0);
    if (n > 0) {
        WaitForSingleObject(er->event, 0);
        return (int32_t)n;
    }
    if (InterlockedCompareExchange(&er->write_closed, 0, 0) != 0) {
        return -2;
    }
    return 0;
}

int32_t zrowui_shim_event_ring_shutdown_write(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->event == NULL) {
        return -1;
    }
    InterlockedExchange(&er->write_closed, 1);
    SetEvent(er->event);
    return 0;
}

#else

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MAP_ANON
#define MAP_ANON MAP_ANONYMOUS
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

typedef struct ZrowuiEventRing {
    uint8_t *map_base;
    size_t map_len;
    size_t page_size;
    uint8_t *data_ptr;
    uint32_t data_size;
    int native_fd;
    int worker_fd;
} ZrowuiEventRing;

static int set_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFD);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

uint64_t zrowui_shim_event_ring_page_size(void) {
    long ps = sysconf(_SC_PAGESIZE);
    return (ps > 0) ? (uint64_t)ps : 4096u;
}

int32_t zrowui_shim_event_ring_create(uint64_t *out_handle) {
    if (out_handle == NULL) {
        return -EINVAL;
    }
    *out_handle = 0;

    long ps_raw = sysconf(_SC_PAGESIZE);
    if (ps_raw <= 0) {
        return -ENOMEM;
    }
    size_t page_size = (size_t)ps_raw;
    if ((ZROWUI_EVENT_RING_BYTES % page_size) != 0) {
        return -EINVAL;
    }

    size_t map_len = (size_t)ZROWUI_EVENT_RING_BYTES + 2u * page_size;
    void *raw = mmap(NULL, map_len, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (raw == MAP_FAILED || raw == NULL) {
        return -(errno != 0 ? errno : ENOMEM);
    }

    uint8_t *base = (uint8_t *)raw;
    uint8_t *data = base + page_size;
    if (mprotect(data, ZROWUI_EVENT_RING_BYTES, PROT_READ | PROT_WRITE) != 0) {
        int err = errno != 0 ? errno : ENOMEM;
        munmap(raw, map_len);
        return -err;
    }

    int sv[2] = { -1, -1 };
    int sock_type = SOCK_STREAM;
#ifdef SOCK_CLOEXEC
    sock_type |= SOCK_CLOEXEC;
#endif
    if (socketpair(AF_UNIX, sock_type, 0, sv) != 0) {
        int err = errno != 0 ? errno : EIO;
        munmap(raw, map_len);
        return -err;
    }

#ifndef SOCK_CLOEXEC
    if (set_cloexec(sv[0]) != 0 || set_cloexec(sv[1]) != 0) {
        int err = errno != 0 ? errno : EIO;
        close(sv[0]);
        close(sv[1]);
        munmap(raw, map_len);
        return -err;
    }
#endif

    if (set_nonblock(sv[0]) != 0) {
        int err = errno != 0 ? errno : EIO;
        close(sv[0]);
        close(sv[1]);
        munmap(raw, map_len);
        return -err;
    }

#ifdef SO_NOSIGPIPE
    int one = 1;
    if (setsockopt(sv[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0) {
        int err = errno != 0 ? errno : EIO;
        close(sv[0]);
        close(sv[1]);
        munmap(raw, map_len);
        return -err;
    }
#endif

    ZrowuiEventRing *er = (ZrowuiEventRing *)calloc(1, sizeof(ZrowuiEventRing));
    if (er == NULL) {
        close(sv[0]);
        close(sv[1]);
        munmap(raw, map_len);
        return -ENOMEM;
    }
    er->map_base = base;
    er->map_len = map_len;
    er->page_size = page_size;
    er->data_ptr = data;
    er->data_size = ZROWUI_EVENT_RING_BYTES;
    er->native_fd = sv[0];
    er->worker_fd = sv[1];

    *out_handle = (uint64_t)(uintptr_t)er;
    return 0;
}

void zrowui_shim_event_ring_destroy(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->native_fd >= 0) {
        close(er->native_fd);
        er->native_fd = -1;
    }
    if (er->worker_fd >= 0) {
        close(er->worker_fd);
        er->worker_fd = -1;
    }
    if (er->map_base != NULL && er->map_len > 0) {
        munmap(er->map_base, er->map_len);
        er->map_base = NULL;
        er->map_len = 0;
        er->data_ptr = NULL;
    }
    free(er);
}
#endif

uint64_t zrowui_shim_event_ring_base_ptr(uint64_t handle) {
    if (handle == 0) {
        return 0;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    return (uint64_t)(uintptr_t)er->data_ptr;
}

uint32_t zrowui_shim_event_ring_size(uint64_t handle) {
    if (handle == 0) {
        return 0;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    return er->data_size;
}

#ifndef _WIN32
int32_t zrowui_shim_event_ring_read_fd(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    return (int32_t)er->worker_fd;
}

int32_t zrowui_shim_event_ring_take_read_fd(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    int fd = er->worker_fd;
    er->worker_fd = -1;
    return (int32_t)fd;
}

int32_t zrowui_shim_event_ring_ring_doorbell(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->native_fd < 0) {
        return 0;
    }
    const uint8_t byte = 1u;
    for (;;) {
        ssize_t rc = send(er->native_fd, &byte, 1, MSG_NOSIGNAL);
        if (rc >= 0) {
            return 1;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) {
            return 1;
        }
        return 0;
    }
}

int32_t zrowui_shim_event_ring_drain_doorbell(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->worker_fd < 0) {
        return -2;
    }
    int32_t total = 0;
    uint8_t buf[64];
    for (;;) {
        struct pollfd pfd;
        pfd.fd = er->worker_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int prc = poll(&pfd, 1, 0);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (prc == 0) {
            break;
        }
        ssize_t rc = recv(er->worker_fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (rc > 0) {
            if (rc > INT32_MAX - total) {
                total = INT32_MAX;
            } else {
                total += (int32_t)rc;
            }
            continue;
        }
        if (rc == 0) {
            return total > 0 ? total : -2;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }
        return total > 0 ? total : -2;
    }
    return total;
}

int32_t zrowui_shim_event_ring_shutdown_write(uint64_t handle) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->native_fd < 0) {
        return -1;
    }
    return (shutdown(er->native_fd, SHUT_WR) == 0) ? 0 : -errno;
}
#endif

int32_t zrowui_shim_event_ring_write_u32(uint64_t handle, uint32_t offset, uint32_t value) {
    if (handle == 0) {
        return -1;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (er->data_ptr == NULL || er->data_size < 4u || offset > er->data_size - 4u) {
        return -1;
    }
    uint8_t *dst = er->data_ptr + offset;
    dst[0] = (uint8_t)(value & 0xffu);
    dst[1] = (uint8_t)((value >> 8) & 0xffu);
    dst[2] = (uint8_t)((value >> 16) & 0xffu);
    dst[3] = (uint8_t)((value >> 24) & 0xffu);
    return 0;
}

uint64_t zrowui_shim_event_ring_guard_addr(uint64_t handle, uint32_t which) {
    if (handle == 0) {
        return 0;
    }
    ZrowuiEventRing *er = (ZrowuiEventRing *)(uintptr_t)handle;
    if (which == 0) {
        return (uint64_t)(uintptr_t)er->map_base;
    }
    if (which == 1) {
        return (uint64_t)(uintptr_t)(er->data_ptr + er->data_size);
    }
    return 0;
}
#endif
