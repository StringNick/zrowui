// Pipelines made on threads of their own, so that no frame waits for a compiler. The last thread writes the cache of the driver to disk.
#ifndef __wasm__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "vk_dl_bridge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__GLIBC__) || defined(__ANDROID__)
#include <malloc.h>
#endif
#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// pkg/ffi_shims/c/thread_shim.h
int32_t zrowui_shim_thread_spawn(uint64_t enter_fn, uint64_t entry_fn, uint64_t leave_fn, uint64_t ctx, uint64_t stack_bytes, uint64_t *out_handle);
int32_t zrowui_shim_thread_join(uint64_t handle, uint64_t *out_ret);
uint64_t zrowui_shim_monotonic_ns(void);
uint64_t zrowui_shim_mutex_create(void);
void zrowui_shim_mutex_destroy(uint64_t handle);
int32_t zrowui_shim_mutex_lock(uint64_t handle);
int32_t zrowui_shim_mutex_unlock(uint64_t handle);
uint64_t zrowui_shim_cond_create(void);
void zrowui_shim_cond_destroy(uint64_t handle);
int32_t zrowui_shim_cond_timedwait_ns(uint64_t cond_handle, uint64_t mutex_handle, uint64_t timeout_ns);
int32_t zrowui_shim_cond_broadcast(uint64_t cond_handle);

enum { LANES = 4 };
enum { WAITS, WORKS, OVER };

typedef struct {
    uint64_t layout, rp, vert, frag, pipe; // without `rp` it is a compute pipeline and `frag` its module
    uint32_t spec[7], use_spec, blend, lane;
    int32_t owns, result, state;
} Job;

typedef struct Builder Builder;
typedef struct { Builder *b; uint32_t index; int32_t runs; uint64_t thread; } Lane;

struct Builder {
    uint64_t dev, cache, lock, cond;
    char *path;
    Job **jobs;
    uint32_t count, room;
    uint32_t left, working, over; // jobs that are not over, that a thread has now, that are over
    void (*wake)(void); // called once, when the next job is over
    int32_t closed, unsaved, saving;
    Lane lanes[LANES];
};

static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

// FNV-1a over 64 bits, as `cache_checksum` in cache_file.blood.
static uint64_t checksum(const uint8_t *p, uint64_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

enum { CACHE_FILE_MAX = 32 << 20 }; // CACHE_MAX_FILE_BYTES in cache_file.blood

// Where Metal and Direct3D have theirs: ZROWUI_PIPELINE_CACHE_DIR, "" for nowhere, or the folder for caches of the user. An app on Android names its own.
size_t zr_vk_default_cache_dir(uint8_t *out, size_t cap) {
    const char *own = getenv("ZROWUI_PIPELINE_CACHE_DIR");
    int n = 0;
    if (own) n = snprintf((char *)out, cap, "%s", own);
#if defined(__linux__) && !defined(__ANDROID__)
    else {
        const char *set = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
        if (set && *set == '/') n = snprintf((char *)out, cap, "%s/zrowui-pipelines", set);
        else if (home && *home == '/') n = snprintf((char *)out, cap, "%s/.cache/zrowui-pipelines", home);
    }
#endif
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static char *text_of(const uint8_t *s, size_t n, size_t more) {
    char *t = s && n ? malloc(n + 1 + more) : NULL;
    if (t) { memcpy(t, s, n); t[n] = 0; }
    return t;
}

// How long the file is, -1 without one that can be read. With room for all of it `out` gets it.
int64_t zr_vk_read_cache_file(const uint8_t *path, size_t path_len, uint8_t *out, size_t cap) {
    char *from = text_of(path, path_len, 0);
    if (!from) return -1;
#if defined(_WIN32)
    FILE *f = fopen(from, "rb");
#else
    struct stat st;
    // Neither a link nor something that would block.
    int fd = open(from, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    FILE *f = fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? fdopen(fd, "rb") : NULL;
    if (!f && fd >= 0) close(fd);
#endif
    free(from);
    if (!f) return -1;
    long n = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (n > CACHE_FILE_MAX) n = -1;
    if (n > 0 && (size_t)n <= cap && (fseek(f, 0, SEEK_SET) != 0 || fread(out, 1, (size_t)n, f) != (size_t)n)) n = -1;
    fclose(f);
    return n;
}

void zr_vk_remove_cache_file(const uint8_t *path, size_t path_len) {
    char *at = text_of(path, path_len, 0);
    if (at) remove(at);
    free(at);
}

enum { OTHERS_KEPT = 3, OTHERS_DAYS = 30, TMP_SECONDS = 600, NAME_LEN = 46 }; // NAME_LEN: CACHE_NAME_LEN in cache_file.blood

#if !defined(_WIN32)
// 1: a file of pipelines as `cache_file_name` in cache_file.blood names it, 2: one that is being written, 0: not ours.
static int kind_of(const char *s) {
    if (strlen(s) < NAME_LEN || strncmp(s, "pipelines-", 10) != 0 || strspn(s + 10, "0123456789abcdef") != 32 || strncmp(s + 42, ".bin", 4) != 0) return 0;
    s += NAME_LEN;
    if (!*s) return 1;
    size_t digits = *s == '.' ? strspn(s + 1, "0123456789") : 0;
    return digits && strcmp(s + 1 + digits, ".tmp") == 0 ? 2 : 0;
}
#endif

// Beside the file at `path` the newest OTHERS_KEPT stay, for another version of the app or another device, and none for longer than OTHERS_DAYS.
void zr_vk_drop_old_cache_files(const uint8_t *path, size_t path_len, int64_t now_s) {
#if !defined(_WIN32)
    char *dir = text_of(path, path_len, 0), *own = dir ? strrchr(dir, '/') : NULL;
    DIR *d = NULL;
    if (own) { *own++ = 0; d = opendir(*dir ? dir : "/"); }
    struct { struct timespec at; char name[NAME_LEN + 1]; } kept[OTHERS_KEPT];
    int n = 0;
    for (struct dirent *e; d && (e = readdir(d));) {
        struct stat st;
        int kind = strcmp(e->d_name, own) != 0 ? kind_of(e->d_name) : 0;
        if (!kind || fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode)) continue;
        int64_t age = now_s - (int64_t)st.st_mtime;
        if (kind == 2 || age > OTHERS_DAYS * INT64_C(86400)) {
            if (kind == 1 || age > TMP_SECONDS) unlinkat(dirfd(d), e->d_name, 0);
            continue;
        }
#if defined(__APPLE__)
        struct timespec at = st.st_mtimespec;
#else
        struct timespec at = st.st_mtim;
#endif
        int i = n; // the newest first
        while (i > 0 && (at.tv_sec > kept[i - 1].at.tv_sec || (at.tv_sec == kept[i - 1].at.tv_sec && at.tv_nsec > kept[i - 1].at.tv_nsec))) --i;
        if (n == OTHERS_KEPT) unlinkat(dirfd(d), i == n ? e->d_name : kept[n - 1].name, 0);
        if (i == OTHERS_KEPT) continue;
        if (n < OTHERS_KEPT) ++n;
        memmove(&kept[i + 1], &kept[i], (size_t)(n - 1 - i) * sizeof kept[0]);
        kept[i].at = at;
        memcpy(kept[i].name, e->d_name, NAME_LEN + 1);
    }
    if (d) closedir(d);
    free(dir);
#else
    (void)path; (void)path_len; (void)now_s;
#endif
}

// `cache_decode` in cache_file.blood reads it. The file appears whole or not at all, and is not written when it holds the same already.
int32_t zr_vk_write_cache_file(const uint8_t *path, size_t path_len, const uint8_t *data, size_t len) {
    char *to = data ? text_of(path, path_len, path_len + 33) : NULL;
    if (!to) return -1;
    char *tmp = to + path_len + 1;
#if defined(_WIN32)
    unsigned long pid = GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    snprintf(tmp, path_len + 33, "%s.%lu.tmp", to, pid);
    uint8_t head[32] = "ZRVKPC02", was[32];
    put64(head + 8, len);
    put64(head + 16, checksum(data, len));
    put64(head + 24, 0);
    FILE *f = fopen(to, "rb");
    int same = f && fread(was, 1, 32, f) == 32 && memcmp(head, was, 32) == 0;
    if (f) fclose(f);
    if (same) { free(to); return 0; }
    for (char *p = to + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = 0;
#if defined(_WIN32)
        _mkdir(to);
#else
        mkdir(to, 0700);
#endif
        *p = '/';
    }
    f = fopen(tmp, "wb");
    int ok = f && fwrite(head, 1, 32, f) == 32 && fwrite(data, 1, len, f) == len;
    if (f) ok = fclose(f) == 0 && ok;
#if defined(_WIN32)
    ok = ok && MoveFileExA(tmp, to, MOVEFILE_REPLACE_EXISTING);
#else
    ok = ok && rename(tmp, to) == 0;
#endif
    if (f && !ok) remove(tmp);
    free(to);
    return ok ? 1 : -1;
}

static void save(Builder *b) {
    uint64_t n = 0;
    if (zr_vk_get_pipeline_cache_data(b->dev, b->cache, NULL, 0, &n) != 0 || n == 0 || n > (uint64_t)CACHE_FILE_MAX - 32u) return;
    uint8_t *data = malloc((size_t)n);
    if (data && zr_vk_get_pipeline_cache_data(b->dev, b->cache, data, n, &n) == 0
        && zr_vk_write_cache_file((const uint8_t *)b->path, strlen(b->path), data, (size_t)n) == 1)
        zr_vk_drop_old_cache_files((const uint8_t *)b->path, strlen(b->path), (int64_t)time(NULL));
    free(data);
}

static int32_t make(Builder *b, Job *j) {
    int32_t r = j->rp ? zr_vk_make_graphics_pipeline(b->dev, b->cache, j->layout, j->rp, j->vert, j->frag, (int32_t)j->use_spec, j->spec, 7, j->blend, &j->pipe)
                      : zr_vk_make_compute_pipeline(b->dev, b->cache, j->layout, j->frag, &j->pipe);
    if (j->owns) { zr_vk_destroy_shader_module(b->dev, j->frag); j->owns = 0; }
    return r;
}

// The compiler of a driver takes tens of MB on its thread and frees them again, but the allocator keeps them for this process.
static void give_back(void) {
#if defined(__GLIBC__)
    // glibc gives the free end of an arena back when it is longer than M_TRIM_THRESHOLD, and `malloc_trim` does it for the main arena only. The runtime of Blood
    // sets 64 MB, and the arena of a thread is no longer than that. So the thread takes what is free in its arena once more and empties the pages.
    enum { PART = 2 << 20, PARTS = 32 };
    uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE), part[PARTS];
    for (int i = 0; i < PARTS; ++i) {
        part[i] = (uintptr_t)malloc(PART);
        uintptr_t from = (part[i] + page - 1) & ~(page - 1), to = (part[i] + PART) & ~(page - 1);
        if (part[i]) (void)madvise((void *)from, to - from, MADV_DONTNEED);
    }
    for (int i = 0; i < PARTS; ++i) free((void *)part[i]);
#elif defined(__ANDROID__) && defined(M_PURGE)
    mallopt(M_PURGE, 0);
#endif
}

static uint64_t run(uint64_t arg) {
    Lane *l = (Lane *)(uintptr_t)arg;
    Builder *b = l->b;
    int32_t freed = 0;
    zrowui_shim_mutex_lock(b->lock);
    for (;;) {
        Job *j = NULL;
        for (uint32_t i = 0; i < b->count && !j && !b->closed; ++i)
            if (b->jobs[i]->state == WAITS && b->jobs[i]->lane == l->index) j = b->jobs[i];
        if (j) {
            j->state = WORKS;
            b->working++;
            zrowui_shim_mutex_unlock(b->lock);
            int32_t r = make(b, j);
            zrowui_shim_mutex_lock(b->lock);
            j->result = r;
            j->state = OVER;
            b->working--;
            b->left--;
            b->over++;
            b->unsaved |= r == 0;
            freed = 1;
            zrowui_shim_cond_broadcast(b->cond);
            if (b->wake) b->wake();
            b->wake = NULL;
        } else if (b->path && b->unsaved && !b->saving && !b->working && (b->closed || !b->left)) {
            b->unsaved = 0;
            b->saving = 1;
            zrowui_shim_mutex_unlock(b->lock);
            save(b);
            zrowui_shim_mutex_lock(b->lock);
            b->saving = 0;
        } else if (freed && !b->closed) {
            freed = 0;
            zrowui_shim_mutex_unlock(b->lock);
            give_back();
            zrowui_shim_mutex_lock(b->lock);
        } else break;
    }
    l->runs = 0;
    zrowui_shim_mutex_unlock(b->lock);
    return 0;
}

// The pipelines belong to the builder until `zr_vk_builder_end`. With a `path` it keeps the cache there.
uint64_t zr_vk_builder_new(uint64_t dev, uint64_t cache, const uint8_t *path, size_t path_len) {
    Builder *b = calloc(1, sizeof *b);
    if (!b) return 0;
    b->dev = dev;
    b->cache = cache;
    b->lock = zrowui_shim_mutex_create();
    b->cond = zrowui_shim_cond_create();
    b->path = text_of(path, path_len, 0);
    for (uint32_t i = 0; i < LANES; ++i) { b->lanes[i].b = b; b->lanes[i].index = i; }
    return (uint64_t)(uintptr_t)b;
}

// Asks for a pipeline and gives its ticket, 0 when there is no memory. The jobs of one lane are made in turn, the lanes beside each other.
// With `owns` the builder destroys the module `frag` when it is done with it.
uint32_t zr_vk_builder_add(uint64_t builder, uint32_t lane, uint64_t layout, uint64_t rp, uint64_t vert, uint64_t frag, int32_t owns,
                           const uint32_t *spec, size_t spec_len, uint32_t blend) {
    Builder *b = (Builder *)(uintptr_t)builder;
    Job *j = b && lane < LANES ? calloc(1, sizeof *j) : NULL;
    if (!j) return 0;
    *j = (Job){ .layout = layout, .rp = rp, .vert = vert, .frag = frag, .owns = owns, .blend = blend, .lane = lane, .use_spec = spec_len == 7 };
    if (j->use_spec) memcpy(j->spec, spec, sizeof j->spec);
    zrowui_shim_mutex_lock(b->lock);
    if (b->count == b->room) {
        Job **more = realloc(b->jobs, (b->room + 32) * sizeof *more);
        if (!more) { zrowui_shim_mutex_unlock(b->lock); free(j); return 0; }
        b->jobs = more;
        b->room += 32;
    }
    b->jobs[b->count++] = j;
    b->left++;
    uint32_t ticket = b->count;
    Lane *l = &b->lanes[lane];
    int32_t inline_run = 0;
    if (!l->runs) {
        // A thread that does not run any more is at its end already.
        if (l->thread) zrowui_shim_thread_join(l->thread, NULL);
        l->thread = 0;
        l->runs = 1;
        // The compilers of the drivers need more stack than Android gives a thread.
        inline_run = zrowui_shim_thread_spawn(0, (uint64_t)(uintptr_t)run, 0, (uint64_t)(uintptr_t)l, 8u << 20, &l->thread) != 0;
    }
    zrowui_shim_mutex_unlock(b->lock);
    if (inline_run) run((uint64_t)(uintptr_t)l);
    return ticket;
}

// 1 with the pipeline, 0 while it is made, -1 when the driver refused it.
int32_t zr_vk_builder_look(uint64_t builder, uint32_t ticket, uint64_t *out_pipe) {
    Builder *b = (Builder *)(uintptr_t)builder;
    if (!b || !out_pipe) return -1;
    zrowui_shim_mutex_lock(b->lock);
    Job *j = ticket && ticket <= b->count ? b->jobs[ticket - 1] : NULL;
    int32_t r = !j || (j->state == OVER && j->result != 0) ? -1 : j->state == OVER;
    if (r == 1) *out_pipe = j->pipe;
    zrowui_shim_mutex_unlock(b->lock);
    return r;
}

// How many jobs are over: what `zr_vk_builder_wait` is told, so that nothing is missed in between.
uint32_t zr_vk_builder_over(uint64_t builder) {
    Builder *b = (Builder *)(uintptr_t)builder;
    if (!b) return 0;
    zrowui_shim_mutex_lock(b->lock);
    uint32_t n = b->over;
    zrowui_shim_mutex_unlock(b->lock);
    return n;
}

// Waits until another job than the first `seen` is over, or none is left, but no longer than `patience_ns`. Gives what is left of that.
uint64_t zr_vk_builder_wait(uint64_t builder, uint32_t seen, uint64_t patience_ns) {
    Builder *b = (Builder *)(uintptr_t)builder;
    if (!b) return 0;
    uint64_t from = zrowui_shim_monotonic_ns(), gone = 0;
    zrowui_shim_mutex_lock(b->lock);
    while (b->over == seen && b->left && !b->closed && gone < patience_ns) {
        uint64_t rest = patience_ns - gone;
        zrowui_shim_cond_timedwait_ns(b->cond, b->lock, rest < 100000000u ? rest : 100000000u);
        gone = zrowui_shim_monotonic_ns() - from;
    }
    zrowui_shim_mutex_unlock(b->lock);
    return gone < patience_ns ? patience_ns - gone : 0;
}

// Calls `wake_fn`, a `void (*)(void)`, once when another job than the first `seen` is over.
void zr_vk_builder_wake(uint64_t builder, uint32_t seen, uint64_t wake_fn) {
    Builder *b = (Builder *)(uintptr_t)builder;
    void (*wake)(void) = (void (*)(void))(uintptr_t)wake_fn;
    if (!b || !wake) return;
    zrowui_shim_mutex_lock(b->lock);
    b->wake = b->over == seen ? wake : NULL;
    if (b->over != seen) wake();
    zrowui_shim_mutex_unlock(b->lock);
}

// No thread runs after this. What waits is not made; what is being made cannot be broken off, and is kept in the cache.
void zr_vk_builder_stop(uint64_t builder) {
    Builder *b = (Builder *)(uintptr_t)builder;
    if (!b) return;
    zrowui_shim_mutex_lock(b->lock);
    b->closed = 1;
    b->wake = NULL;
    zrowui_shim_mutex_unlock(b->lock);
    for (uint32_t i = 0; i < LANES; ++i) {
        if (b->lanes[i].thread) zrowui_shim_thread_join(b->lanes[i].thread, NULL);
        b->lanes[i].thread = 0;
    }
}

// The device must not use its pipelines any more.
void zr_vk_builder_end(uint64_t builder) {
    Builder *b = (Builder *)(uintptr_t)builder;
    if (!b) return;
    zr_vk_builder_stop(builder);
    for (uint32_t i = 0; i < b->count; ++i) {
        Job *j = b->jobs[i];
        if (j->owns) zr_vk_destroy_shader_module(b->dev, j->frag);
        zr_vk_destroy_pipeline(b->dev, j->pipe);
        free(j);
    }
    zrowui_shim_cond_destroy(b->cond);
    zrowui_shim_mutex_destroy(b->lock);
    free(b->jobs);
    free(b->path);
    free(b);
}
#endif
