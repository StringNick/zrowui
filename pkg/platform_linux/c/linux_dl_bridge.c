#define _GNU_SOURCE
#include "linux_dl_bridge.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#ifndef SYS_renameat2
#if defined(__aarch64__)
#define SYS_renameat2 276
#else
#define SYS_renameat2 316
#endif
#endif
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1u << 0)
#endif

static char *dup_cstr(const uint8_t *s, size_t len, char *stack, size_t stack_cap) {
    if (s == NULL) return NULL;
    if (len > 0 && memchr(s, 0, len) != NULL) return NULL;
    char *dst = (len + 1u <= stack_cap) ? stack : (char *)malloc(len + 1u);
    if (dst == NULL) return NULL;
    if (len > 0) memcpy(dst, s, len);
    dst[len] = '\0';
    return dst;
}

static void free_cstr(char *p, char *stack) {
    if (p != NULL && p != stack) free(p);
}

// ------------------------------------------------------------------ Clocks & POSIX

int32_t zr_linux_clock_monotonic_ns(uint64_t *out_ns) {
    if (out_ns == NULL) return ZR_LINUX_ERR_INVALID;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return ZR_LINUX_ERR_UNAVAILABLE;
    *out_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    return ZR_LINUX_OK;
}

int32_t zr_linux_clock_raw_ns(uint64_t *out_ns) {
    if (out_ns == NULL) return ZR_LINUX_ERR_INVALID;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) != 0) return ZR_LINUX_ERR_UNAVAILABLE;
    *out_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    return ZR_LINUX_OK;
}

int32_t zr_linux_getenv(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len == NULL || name == NULL || name_len == 0) return ZR_LINUX_ERR_INVALID;
    *out_len = 0;
    char sbuf[128];
    char *cname = dup_cstr(name, name_len, sbuf, sizeof(sbuf));
    if (cname == NULL) return ZR_LINUX_ERR_INVALID;
    const char *val = getenv(cname);
    free_cstr(cname, sbuf);
    if (val == NULL) return ZR_LINUX_ERR_UNAVAILABLE;
    size_t vlen = strlen(val);
    if (out != NULL && out_cap > 0) {
        size_t copy = vlen < out_cap ? vlen : out_cap;
        memcpy(out, val, copy);
        *out_len = copy;
    } else {
        *out_len = vlen;
    }
    return ZR_LINUX_OK;
}

int32_t zr_linux_getpid(void) { return (int32_t)getpid(); }
uint32_t zr_linux_getuid(void) { return (uint32_t)getuid(); }

int32_t zr_linux_access(const uint8_t *path, size_t path_len, int32_t mode) {
    if (path == NULL || path_len == 0) return ZR_LINUX_ERR_INVALID;
    char sbuf[512];
    char *cpath = dup_cstr(path, path_len, sbuf, sizeof(sbuf));
    if (cpath == NULL) return ZR_LINUX_ERR_INVALID;
    int rc = access(cpath, mode);
    free_cstr(cpath, sbuf);
    return rc == 0 ? ZR_LINUX_OK : ZR_LINUX_ERR_UNAVAILABLE;
}

int32_t zr_linux_readlink(const uint8_t *path, size_t path_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (path == NULL || path_len == 0 || out == NULL || out_cap == 0 || out_len == NULL) {
        return ZR_LINUX_ERR_INVALID;
    }
    *out_len = 0;
    char sbuf[512];
    char *cpath = dup_cstr(path, path_len, sbuf, sizeof(sbuf));
    if (cpath == NULL) return ZR_LINUX_ERR_INVALID;
    ssize_t n = readlink(cpath, (char *)out, out_cap);
    free_cstr(cpath, sbuf);
    if (n <= 0) return ZR_LINUX_ERR_FAILED;
    *out_len = (size_t)n;
    return ZR_LINUX_OK;
}

int32_t zr_linux_rename_noreplace(
    int32_t old_dirfd,
    const uint8_t *old_name,
    size_t old_len,
    int32_t new_dirfd,
    const uint8_t *new_name,
    size_t new_len
) {
    if (old_name == NULL || old_len == 0 || new_name == NULL || new_len == 0) {
        return ZR_LINUX_ERR_INVALID;
    }
    char obuf[256], nbuf[256];
    char *o = dup_cstr(old_name, old_len, obuf, sizeof(obuf));
    char *n = dup_cstr(new_name, new_len, nbuf, sizeof(nbuf));
    if (o == NULL || n == NULL) {
        free_cstr(o, obuf);
        free_cstr(n, nbuf);
        return ZR_LINUX_ERR_INVALID;
    }
    long rc = syscall(SYS_renameat2, old_dirfd, o, new_dirfd, n, RENAME_NOREPLACE);
    int err = errno;
    free_cstr(o, obuf);
    free_cstr(n, nbuf);
    return rc == 0 ? ZR_LINUX_OK : -err;
}

// ------------------------------------------------------------------ libwayland-client.so.0

typedef struct wl_display wl_display;
typedef struct wl_proxy wl_proxy;

static struct {
    pthread_mutex_t mu;
    _Atomic bool loaded;
    wl_display *(*display_connect)(const char *);
    void (*display_disconnect)(wl_display *);
    int (*display_get_fd)(wl_display *);
    int (*display_prepare_read)(wl_display *);
    int (*display_read_events)(wl_display *);
    void (*display_cancel_read)(wl_display *);
    int (*display_dispatch_pending)(wl_display *);
    int (*display_flush)(wl_display *);
    int (*display_get_error)(wl_display *);
    uint32_t (*proxy_get_id)(wl_proxy *);
    uint32_t (*proxy_get_version)(wl_proxy *);
    void (*proxy_destroy)(wl_proxy *);
} g_wl = { .mu = PTHREAD_MUTEX_INITIALIZER };

static bool load_sym(void *img, const char *name, void **slot) {
    void *p = dlsym(img, name);
    if (p == NULL) return false;
    *slot = p;
    return true;
}

#define WL_LOADED() atomic_load_explicit(&g_wl.loaded, memory_order_acquire)
#define XKB_LOADED() atomic_load_explicit(&g_xkb.loaded, memory_order_acquire)
#define GIO_LOADED() atomic_load_explicit(&g_gio.loaded, memory_order_acquire)

int32_t zr_linux_wl_load(const uint8_t *soname, size_t soname_len) {
    pthread_mutex_lock(&g_wl.mu);
    if (WL_LOADED() && soname_len == 0) {
        pthread_mutex_unlock(&g_wl.mu);
        return ZR_LINUX_OK;
    }
    char sbuf[256];
    const char *lib_name = "libwayland-client.so.0";
    char *allocated = NULL;
    if (soname != NULL && soname_len > 0) {
        allocated = dup_cstr(soname, soname_len, sbuf, sizeof(sbuf));
        if (allocated == NULL) {
            pthread_mutex_unlock(&g_wl.mu);
            return ZR_LINUX_ERR_INVALID;
        }
        lib_name = allocated;
    }
    void *img = dlopen(lib_name, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    free_cstr(allocated, sbuf);
    if (img == NULL) {
        pthread_mutex_unlock(&g_wl.mu);
        return ZR_LINUX_ERR_UNAVAILABLE;
    }
    bool ok = true;
    ok = ok && load_sym(img, "wl_display_connect", (void **)&g_wl.display_connect);
    ok = ok && load_sym(img, "wl_display_disconnect", (void **)&g_wl.display_disconnect);
    ok = ok && load_sym(img, "wl_display_get_fd", (void **)&g_wl.display_get_fd);
    ok = ok && load_sym(img, "wl_display_prepare_read", (void **)&g_wl.display_prepare_read);
    ok = ok && load_sym(img, "wl_display_read_events", (void **)&g_wl.display_read_events);
    ok = ok && load_sym(img, "wl_display_cancel_read", (void **)&g_wl.display_cancel_read);
    ok = ok && load_sym(img, "wl_display_dispatch_pending", (void **)&g_wl.display_dispatch_pending);
    ok = ok && load_sym(img, "wl_display_flush", (void **)&g_wl.display_flush);
    ok = ok && load_sym(img, "wl_display_get_error", (void **)&g_wl.display_get_error);
    ok = ok && load_sym(img, "wl_proxy_get_id", (void **)&g_wl.proxy_get_id);
    ok = ok && load_sym(img, "wl_proxy_get_version", (void **)&g_wl.proxy_get_version);
    ok = ok && load_sym(img, "wl_proxy_destroy", (void **)&g_wl.proxy_destroy);
    if (!ok) {
        dlclose(img);
        pthread_mutex_unlock(&g_wl.mu);
        return ZR_LINUX_ERR_UNAVAILABLE;
    }
    atomic_store_explicit(&g_wl.loaded, true, memory_order_release);
    pthread_mutex_unlock(&g_wl.mu);
    return ZR_LINUX_OK;
}

uint64_t zr_linux_wl_display_connect(const uint8_t *display_name, size_t name_len) {
    if (!WL_LOADED()) return 0;
    char sbuf[256];
    char *cname = NULL;
    if (display_name != NULL && name_len > 0) {
        cname = dup_cstr(display_name, name_len, sbuf, sizeof(sbuf));
        if (cname == NULL) return 0;
    }
    wl_display *d = g_wl.display_connect(cname);
    free_cstr(cname, sbuf);
    return (uint64_t)(uintptr_t)d;
}

void zr_linux_wl_display_disconnect(uint64_t display) {
    if (WL_LOADED() && display != 0) g_wl.display_disconnect((wl_display *)(uintptr_t)display);
}
int32_t zr_linux_wl_display_get_fd(uint64_t display) {
    return (WL_LOADED() && display != 0) ? g_wl.display_get_fd((wl_display *)(uintptr_t)display) : -1;
}
int32_t zr_linux_wl_display_prepare_read(uint64_t display) {
    return (WL_LOADED() && display != 0) ? g_wl.display_prepare_read((wl_display *)(uintptr_t)display) : -1;
}
int32_t zr_linux_wl_display_read_events(uint64_t display) {
    return (WL_LOADED() && display != 0) ? g_wl.display_read_events((wl_display *)(uintptr_t)display) : -1;
}
void zr_linux_wl_display_cancel_read(uint64_t display) {
    if (WL_LOADED() && display != 0) g_wl.display_cancel_read((wl_display *)(uintptr_t)display);
}
int32_t zr_linux_wl_display_dispatch_pending(uint64_t display) {
    return (WL_LOADED() && display != 0) ? g_wl.display_dispatch_pending((wl_display *)(uintptr_t)display) : -1;
}
int32_t zr_linux_wl_display_flush(uint64_t display) {
    return (WL_LOADED() && display != 0) ? g_wl.display_flush((wl_display *)(uintptr_t)display) : -1;
}
int32_t zr_linux_wl_display_get_error(uint64_t display) {
    return (WL_LOADED() && display != 0) ? g_wl.display_get_error((wl_display *)(uintptr_t)display) : -1;
}
uint32_t zr_linux_wl_proxy_get_id(uint64_t proxy) {
    return (WL_LOADED() && proxy != 0) ? g_wl.proxy_get_id((wl_proxy *)(uintptr_t)proxy) : 0;
}
uint32_t zr_linux_wl_proxy_get_version(uint64_t proxy) {
    return (WL_LOADED() && proxy != 0) ? g_wl.proxy_get_version((wl_proxy *)(uintptr_t)proxy) : 0;
}
void zr_linux_wl_proxy_destroy(uint64_t proxy) {
    if (WL_LOADED() && proxy != 0) g_wl.proxy_destroy((wl_proxy *)(uintptr_t)proxy);
}

// ------------------------------------------------------------------ libxkbcommon.so.0

static struct {
    pthread_mutex_t mu;
    _Atomic bool loaded;
    void *(*context_new)(int);
    void (*context_unref)(void *);
    void *(*keymap_new_from_buffer)(void *, const char *, size_t, int, int);
    void (*keymap_unref)(void *);
    uint32_t (*keymap_mod_get_index)(void *, const char *);
    int (*keymap_key_repeats)(void *, uint32_t);
    void *(*state_new)(void *);
    void (*state_unref)(void *);
    int (*state_update_mask)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    uint32_t (*state_key_get_one_sym)(void *, uint32_t);
    int (*state_key_get_utf8)(void *, uint32_t, char *, size_t);
    uint32_t (*state_serialize_mods)(void *, int);
    uint32_t (*state_serialize_layout)(void *, int);
    void *(*compose_table_new_from_locale)(void *, const char *, int);
    void (*compose_table_unref)(void *);
    void *(*compose_state_new)(void *, int);
    void (*compose_state_unref)(void *);
    int (*compose_state_feed)(void *, uint32_t);
    void (*compose_state_reset)(void *);
    int (*compose_state_get_status)(void *);
    int (*compose_state_get_utf8)(void *, char *, size_t);
    int (*keysym_to_utf8)(uint32_t, char *, size_t);
} g_xkb = { .mu = PTHREAD_MUTEX_INITIALIZER };

int32_t zr_linux_xkb_load(const uint8_t *soname, size_t soname_len) {
    pthread_mutex_lock(&g_xkb.mu);
    if (XKB_LOADED() && soname_len == 0) {
        pthread_mutex_unlock(&g_xkb.mu);
        return ZR_LINUX_OK;
    }
    char sbuf[256];
    const char *lib_name = "libxkbcommon.so.0";
    char *allocated = NULL;
    if (soname != NULL && soname_len > 0) {
        allocated = dup_cstr(soname, soname_len, sbuf, sizeof(sbuf));
        if (allocated == NULL) {
            pthread_mutex_unlock(&g_xkb.mu);
            return ZR_LINUX_ERR_INVALID;
        }
        lib_name = allocated;
    }
    void *img = dlopen(lib_name, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    free_cstr(allocated, sbuf);
    if (img == NULL) {
        pthread_mutex_unlock(&g_xkb.mu);
        return ZR_LINUX_ERR_UNAVAILABLE;
    }
    bool ok = true;
    ok = ok && load_sym(img, "xkb_context_new", (void **)&g_xkb.context_new);
    ok = ok && load_sym(img, "xkb_context_unref", (void **)&g_xkb.context_unref);
    ok = ok && load_sym(img, "xkb_keymap_new_from_buffer", (void **)&g_xkb.keymap_new_from_buffer);
    ok = ok && load_sym(img, "xkb_keymap_unref", (void **)&g_xkb.keymap_unref);
    ok = ok && load_sym(img, "xkb_keymap_mod_get_index", (void **)&g_xkb.keymap_mod_get_index);
    ok = ok && load_sym(img, "xkb_keymap_key_repeats", (void **)&g_xkb.keymap_key_repeats);
    ok = ok && load_sym(img, "xkb_state_new", (void **)&g_xkb.state_new);
    ok = ok && load_sym(img, "xkb_state_unref", (void **)&g_xkb.state_unref);
    ok = ok && load_sym(img, "xkb_state_update_mask", (void **)&g_xkb.state_update_mask);
    ok = ok && load_sym(img, "xkb_state_key_get_one_sym", (void **)&g_xkb.state_key_get_one_sym);
    ok = ok && load_sym(img, "xkb_state_key_get_utf8", (void **)&g_xkb.state_key_get_utf8);
    ok = ok && load_sym(img, "xkb_state_serialize_mods", (void **)&g_xkb.state_serialize_mods);
    ok = ok && load_sym(img, "xkb_state_serialize_layout", (void **)&g_xkb.state_serialize_layout);
    ok = ok && load_sym(img, "xkb_compose_table_new_from_locale", (void **)&g_xkb.compose_table_new_from_locale);
    ok = ok && load_sym(img, "xkb_compose_table_unref", (void **)&g_xkb.compose_table_unref);
    ok = ok && load_sym(img, "xkb_compose_state_new", (void **)&g_xkb.compose_state_new);
    ok = ok && load_sym(img, "xkb_compose_state_unref", (void **)&g_xkb.compose_state_unref);
    ok = ok && load_sym(img, "xkb_compose_state_feed", (void **)&g_xkb.compose_state_feed);
    ok = ok && load_sym(img, "xkb_compose_state_reset", (void **)&g_xkb.compose_state_reset);
    ok = ok && load_sym(img, "xkb_compose_state_get_status", (void **)&g_xkb.compose_state_get_status);
    ok = ok && load_sym(img, "xkb_compose_state_get_utf8", (void **)&g_xkb.compose_state_get_utf8);
    ok = ok && load_sym(img, "xkb_keysym_to_utf8", (void **)&g_xkb.keysym_to_utf8);
    if (!ok) {
        dlclose(img);
        pthread_mutex_unlock(&g_xkb.mu);
        return ZR_LINUX_ERR_UNAVAILABLE;
    }
    atomic_store_explicit(&g_xkb.loaded, true, memory_order_release);
    pthread_mutex_unlock(&g_xkb.mu);
    return ZR_LINUX_OK;
}

uint64_t zr_linux_xkb_context_new(int32_t flags) {
    return XKB_LOADED() ? (uint64_t)(uintptr_t)g_xkb.context_new(flags) : 0;
}
void zr_linux_xkb_context_unref(uint64_t ctx) {
    if (XKB_LOADED() && ctx != 0) g_xkb.context_unref((void *)(uintptr_t)ctx);
}
uint64_t zr_linux_xkb_keymap_from_fd(uint64_t ctx, int32_t fd, uint32_t size) {
    if (fd < 0) return 0;
    if (!XKB_LOADED() || ctx == 0 || size == 0 || size > (4u << 20)) {
        close(fd);
        return 0;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)size) {
        close(fd);
        return 0;
    }
    void *mapped = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapped == MAP_FAILED) return 0;
    const char *bytes = (const char *)mapped;
    const char *nul = (const char *)memchr(bytes, 0, size);
    size_t len = (nul != NULL) ? (size_t)(nul - bytes) : (size_t)size;
    void *km = g_xkb.keymap_new_from_buffer((void *)(uintptr_t)ctx, bytes, len, 1, 0);
    munmap(mapped, size);
    return (uint64_t)(uintptr_t)km;
}
void zr_linux_xkb_keymap_unref(uint64_t keymap) {
    if (XKB_LOADED() && keymap != 0) g_xkb.keymap_unref((void *)(uintptr_t)keymap);
}
uint32_t zr_linux_xkb_keymap_mod_get_index(uint64_t keymap, const uint8_t *name, size_t name_len) {
    if (!XKB_LOADED() || keymap == 0 || name == NULL || name_len == 0) return 0xFFFFFFFFu;
    char sbuf[64];
    char *cname = dup_cstr(name, name_len, sbuf, sizeof(sbuf));
    if (cname == NULL) return 0xFFFFFFFFu;
    uint32_t idx = g_xkb.keymap_mod_get_index((void *)(uintptr_t)keymap, cname);
    free_cstr(cname, sbuf);
    return idx;
}
int32_t zr_linux_xkb_keymap_key_repeats(uint64_t keymap, uint32_t xkb_code) {
    return (XKB_LOADED() && keymap != 0) ? g_xkb.keymap_key_repeats((void *)(uintptr_t)keymap, xkb_code) : 0;
}
uint64_t zr_linux_xkb_state_new(uint64_t keymap) {
    return (XKB_LOADED() && keymap != 0) ? (uint64_t)(uintptr_t)g_xkb.state_new((void *)(uintptr_t)keymap) : 0;
}
void zr_linux_xkb_state_unref(uint64_t state) {
    if (XKB_LOADED() && state != 0) g_xkb.state_unref((void *)(uintptr_t)state);
}
int32_t zr_linux_xkb_state_update_mask(
    uint64_t state, uint32_t depressed, uint32_t latched, uint32_t locked,
    uint32_t dep_layout, uint32_t lat_layout, uint32_t locked_layout
) {
    if (!XKB_LOADED() || state == 0) return 0;
    return g_xkb.state_update_mask((void *)(uintptr_t)state, depressed, latched, locked, dep_layout, lat_layout, locked_layout);
}
uint32_t zr_linux_xkb_state_key_get_one_sym(uint64_t state, uint32_t xkb_code) {
    return (XKB_LOADED() && state != 0) ? g_xkb.state_key_get_one_sym((void *)(uintptr_t)state, xkb_code) : 0;
}
int32_t zr_linux_xkb_state_key_get_utf8(uint64_t state, uint32_t xkb_code, uint8_t *out, size_t out_cap) {
    if (!XKB_LOADED() || state == 0 || out == NULL || out_cap == 0) return 0;
    return g_xkb.state_key_get_utf8((void *)(uintptr_t)state, xkb_code, (char *)out, out_cap);
}
uint32_t zr_linux_xkb_state_serialize_mods(uint64_t state, int32_t components) {
    return (XKB_LOADED() && state != 0) ? g_xkb.state_serialize_mods((void *)(uintptr_t)state, components) : 0;
}
uint32_t zr_linux_xkb_state_serialize_layout(uint64_t state, int32_t components) {
    return (XKB_LOADED() && state != 0) ? g_xkb.state_serialize_layout((void *)(uintptr_t)state, components) : 0;
}
uint64_t zr_linux_xkb_compose_table_from_locale(uint64_t ctx, const uint8_t *locale, size_t locale_len) {
    if (!XKB_LOADED() || ctx == 0 || locale == NULL || locale_len == 0) return 0;
    char sbuf[128];
    char *cloc = dup_cstr(locale, locale_len, sbuf, sizeof(sbuf));
    if (cloc == NULL) return 0;
    void *t = g_xkb.compose_table_new_from_locale((void *)(uintptr_t)ctx, cloc, 0);
    free_cstr(cloc, sbuf);
    return (uint64_t)(uintptr_t)t;
}
void zr_linux_xkb_compose_table_unref(uint64_t table) {
    if (XKB_LOADED() && table != 0) g_xkb.compose_table_unref((void *)(uintptr_t)table);
}
uint64_t zr_linux_xkb_compose_state_new(uint64_t table) {
    return (XKB_LOADED() && table != 0) ? (uint64_t)(uintptr_t)g_xkb.compose_state_new((void *)(uintptr_t)table, 0) : 0;
}
void zr_linux_xkb_compose_state_unref(uint64_t state) {
    if (XKB_LOADED() && state != 0) g_xkb.compose_state_unref((void *)(uintptr_t)state);
}
int32_t zr_linux_xkb_compose_state_feed(uint64_t state, uint32_t keysym) {
    return (XKB_LOADED() && state != 0) ? g_xkb.compose_state_feed((void *)(uintptr_t)state, keysym) : 0;
}
void zr_linux_xkb_compose_state_reset(uint64_t state) {
    if (XKB_LOADED() && state != 0) g_xkb.compose_state_reset((void *)(uintptr_t)state);
}
int32_t zr_linux_xkb_compose_state_get_status(uint64_t state) {
    return (XKB_LOADED() && state != 0) ? g_xkb.compose_state_get_status((void *)(uintptr_t)state) : 0;
}
int32_t zr_linux_xkb_compose_state_get_utf8(uint64_t state, uint8_t *out, size_t out_cap) {
    if (!XKB_LOADED() || state == 0 || out == NULL || out_cap == 0) return 0;
    return g_xkb.compose_state_get_utf8((void *)(uintptr_t)state, (char *)out, out_cap);
}
int32_t zr_linux_xkb_keysym_to_utf8(uint32_t keysym, uint8_t *out, size_t out_cap) {
    if (!XKB_LOADED() || out == NULL || out_cap == 0) return 0;
    return g_xkb.keysym_to_utf8(keysym, (char *)out, out_cap);
}

// ------------------------------------------------------------------ GLib / GObject / GIO / GDBus

typedef struct { uint32_t domain; int code; char *message; } zr_gerror;

static struct {
    pthread_mutex_t mu;
    _Atomic bool loaded;
    int (*variant_is_object_path)(const char *);
    void (*error_free)(zr_gerror *);
    void *(*main_context_default)(void);
    int (*main_context_iteration)(void *, int);
    void (*object_unref)(void *);
    void *(*bus_get_sync)(int, void *, zr_gerror **);
    const char *(*dbus_connection_get_unique_name)(void *);
    int (*app_info_launch_default_for_uri)(const char *, void *, zr_gerror **);
} g_gio = { .mu = PTHREAD_MUTEX_INITIALIZER };

int32_t zr_linux_gio_load(const uint8_t *gio_soname, size_t soname_len) {
    pthread_mutex_lock(&g_gio.mu);
    if (GIO_LOADED() && soname_len == 0) {
        pthread_mutex_unlock(&g_gio.mu);
        return ZR_LINUX_OK;
    }
    void *glib_img = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    void *gobj_img = dlopen("libgobject-2.0.so.0", RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    char sbuf[256];
    const char *gio_name = "libgio-2.0.so.0";
    char *allocated = NULL;
    if (gio_soname != NULL && soname_len > 0) {
        allocated = dup_cstr(gio_soname, soname_len, sbuf, sizeof(sbuf));
        if (allocated == NULL) {
            pthread_mutex_unlock(&g_gio.mu);
            return ZR_LINUX_ERR_INVALID;
        }
        gio_name = allocated;
    }
    void *gio_img = dlopen(gio_name, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    free_cstr(allocated, sbuf);
    if (glib_img == NULL || gobj_img == NULL || gio_img == NULL) {
        pthread_mutex_unlock(&g_gio.mu);
        return ZR_LINUX_ERR_UNAVAILABLE;
    }
    bool ok = true;
    ok = ok && load_sym(glib_img, "g_variant_is_object_path", (void **)&g_gio.variant_is_object_path);
    ok = ok && load_sym(glib_img, "g_error_free", (void **)&g_gio.error_free);
    ok = ok && load_sym(glib_img, "g_main_context_default", (void **)&g_gio.main_context_default);
    ok = ok && load_sym(glib_img, "g_main_context_iteration", (void **)&g_gio.main_context_iteration);
    ok = ok && load_sym(gobj_img, "g_object_unref", (void **)&g_gio.object_unref);
    ok = ok && load_sym(gio_img, "g_bus_get_sync", (void **)&g_gio.bus_get_sync);
    ok = ok && load_sym(gio_img, "g_dbus_connection_get_unique_name", (void **)&g_gio.dbus_connection_get_unique_name);
    ok = ok && load_sym(gio_img, "g_app_info_launch_default_for_uri", (void **)&g_gio.app_info_launch_default_for_uri);
    if (!ok) {
        pthread_mutex_unlock(&g_gio.mu);
        return ZR_LINUX_ERR_UNAVAILABLE;
    }
    atomic_store_explicit(&g_gio.loaded, true, memory_order_release);
    pthread_mutex_unlock(&g_gio.mu);
    return ZR_LINUX_OK;
}

uint32_t zr_linux_dl_probe_mask(void) {
    uint32_t mask = 0;
    if (GIO_LOADED() || zr_linux_gio_load(NULL, 0) == ZR_LINUX_OK) mask |= 7u;
    if (WL_LOADED() || zr_linux_wl_load(NULL, 0) == ZR_LINUX_OK) mask |= 8u;
    if (XKB_LOADED() || zr_linux_xkb_load(NULL, 0) == ZR_LINUX_OK) mask |= 16u;
    return mask;
}

int32_t zr_linux_gio_bus_get_sync(int32_t bus_type, uint64_t *out_conn) {
    if (out_conn == NULL) return ZR_LINUX_ERR_INVALID;
    *out_conn = 0;
    if (!GIO_LOADED()) return ZR_LINUX_ERR_UNAVAILABLE;
    zr_gerror *err = NULL;
    void *conn = g_gio.bus_get_sync(bus_type, NULL, &err);
    if (err != NULL) g_gio.error_free(err);
    if (conn == NULL) return ZR_LINUX_ERR_UNAVAILABLE;
    *out_conn = (uint64_t)(uintptr_t)conn;
    return ZR_LINUX_OK;
}

void zr_linux_gio_object_unref(uint64_t obj) {
    if (GIO_LOADED() && obj != 0) g_gio.object_unref((void *)(uintptr_t)obj);
}

int32_t zr_linux_gio_unique_name(uint64_t conn, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!GIO_LOADED() || conn == 0 || out == NULL || out_cap == 0 || out_len == NULL) {
        return ZR_LINUX_ERR_UNAVAILABLE;
    }
    *out_len = 0;
    const char *name = g_gio.dbus_connection_get_unique_name((void *)(uintptr_t)conn);
    if (name == NULL) return ZR_LINUX_ERR_UNAVAILABLE;
    size_t n = strlen(name);
    if (n > out_cap) n = out_cap;
    memcpy(out, name, n);
    *out_len = n;
    return ZR_LINUX_OK;
}

int32_t zr_linux_gio_launch_default_uri(const uint8_t *uri, size_t uri_len) {
    if (!GIO_LOADED() || uri == NULL || uri_len == 0) return ZR_LINUX_ERR_UNAVAILABLE;
    char sbuf[1024];
    char *curi = dup_cstr(uri, uri_len, sbuf, sizeof(sbuf));
    if (curi == NULL) return ZR_LINUX_ERR_INVALID;
    zr_gerror *err = NULL;
    int ok = g_gio.app_info_launch_default_for_uri(curi, NULL, &err);
    if (err != NULL) g_gio.error_free(err);
    free_cstr(curi, sbuf);
    return ok ? ZR_LINUX_OK : ZR_LINUX_ERR_FAILED;
}

int32_t zr_linux_gio_main_context_iteration(int32_t may_block) {
    if (!GIO_LOADED()) return 0;
    return g_gio.main_context_iteration(g_gio.main_context_default(), may_block);
}

int32_t zr_linux_gio_variant_is_object_path(const uint8_t *path, size_t path_len) {
    if (!GIO_LOADED() || path == NULL || path_len == 0) return ZR_LINUX_ERR_UNAVAILABLE;
    char sbuf[512];
    char *cpath = dup_cstr(path, path_len, sbuf, sizeof(sbuf));
    if (cpath == NULL) return 0;
    int ok = g_gio.variant_is_object_path(cpath);
    free_cstr(cpath, sbuf);
    return ok;
}
