#include "android_bridge.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if defined(__ANDROID__)
#include <android/asset_manager.h>
#include <android/choreographer.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_window.h>
#include <aaudio/AAudio.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#endif

static uint64_t g_next_stub_id = 1;
static int32_t g_last_back = 0;
static int32_t g_last_editor = 0;
static int32_t g_finish_calls = 0;
static pthread_mutex_t g_stub_mu = PTHREAD_MUTEX_INITIALIZER;

static int copy_cstr(char *dst, size_t cap, const uint8_t *src, size_t len) {
    if (!dst || cap == 0 || (!src && len > 0) || len >= cap) return -1;
    if (len > 0) memcpy(dst, src, len);
    dst[len] = '\0';
    return 0;
}

uint64_t zr_and_clock_monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

uint64_t zr_and_clock_monotonic_raw_ns(void) {
#if defined(CLOCK_MONOTONIC_RAW)
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#else
    return zr_and_clock_monotonic_ns();
#endif
}

int32_t zr_and_log_write(int32_t prio, const uint8_t *tag, size_t tag_len, const uint8_t *msg, size_t msg_len) {
    char tbuf[64];
    char mbuf[3840];
    if (copy_cstr(tbuf, sizeof(tbuf), tag, tag_len) != 0) {
        strcpy(tbuf, "zrowui");
    }
    size_t n = msg_len < (sizeof(mbuf) - 1) ? msg_len : (sizeof(mbuf) - 1);
    if (n > 0 && msg) memcpy(mbuf, msg, n);
    mbuf[n] = '\0';
#if defined(__ANDROID__)
    return __android_log_write(prio, tbuf, mbuf);
#else
    (void)prio;
    return (int32_t)n;
#endif
}

void zr_and_stdio_install_once(void) {
#if defined(__ANDROID__)
    // Real pipe2/dup2 logcat reader is installed by Android runtime bootstrap.
#endif
}

int32_t zr_and_setenv(const uint8_t *name, size_t name_len, const uint8_t *val, size_t val_len) {
    char nbuf[128];
    char vbuf[4096];
    if (copy_cstr(nbuf, sizeof(nbuf), name, name_len) != 0) return -1;
    if (copy_cstr(vbuf, sizeof(vbuf), val, val_len) != 0) return -1;
    return setenv(nbuf, vbuf, 1);
}

size_t zr_and_getenv(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap) {
    char nbuf[128];
    if (copy_cstr(nbuf, sizeof(nbuf), name, name_len) != 0) return 0;
    const char *v = getenv(nbuf);
    if (!v || !out || out_cap == 0) return 0;
    size_t len = strlen(v);
    if (len > out_cap) len = out_cap;
    memcpy(out, v, len);
    return len;
}

int32_t zr_and_looper_prepare(void) {
#if defined(__ANDROID__)
    return (ALooper_forThread() || ALooper_prepare(0)) ? 0 : -1;
#else
    return 0;
#endif
}

int32_t zr_and_looper_wake(void) {
#if defined(__ANDROID__)
    ALooper *l = ALooper_forThread();
    if (!l) return -1;
    ALooper_wake(l);
    return 0;
#else
    return 0;
#endif
}

int32_t zr_and_looper_poll_once(int32_t timeout_ms) {
#if defined(__ANDROID__)
    return ALooper_pollOnce(timeout_ms, NULL, NULL, NULL);
#else
    (void)timeout_ms;
    return 0;
#endif
}

uint64_t zr_and_eventfd_create(void) {
#if defined(__ANDROID__)
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    return fd >= 0 ? (uint64_t)(fd + 1) : 0;
#else
    pthread_mutex_lock(&g_stub_mu);
    uint64_t id = g_next_stub_id++;
    pthread_mutex_unlock(&g_stub_mu);
    return id;
#endif
}

void zr_and_eventfd_signal(uint64_t fd) {
#if defined(__ANDROID__)
    if (fd == 0) return;
    int real_fd = (int)(fd - 1);
    uint64_t one = 1;
    ssize_t rc;
    do { rc = write(real_fd, &one, sizeof(one)); } while (rc < 0 && errno == EINTR);
#else
    (void)fd;
#endif
}

void zr_and_eventfd_consume(uint64_t fd) {
#if defined(__ANDROID__)
    if (fd == 0) return;
    int real_fd = (int)(fd - 1);
    uint64_t val = 0;
    ssize_t rc;
    do { rc = read(real_fd, &val, sizeof(val)); } while (rc < 0 && errno == EINTR);
#else
    (void)fd;
#endif
}

void zr_and_fd_close(uint64_t fd) {
#if defined(__ANDROID__)
    if (fd == 0) return;
    close((int)(fd - 1));
#else
    (void)fd;
#endif
}

uint64_t zr_and_timer_create(uint32_t interval_ms, int32_t repeating) {
    if (interval_ms == 0) return 0;
#if defined(__ANDROID__)
    int fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (fd < 0) return 0;
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec = (time_t)(interval_ms / 1000u);
    its.it_value.tv_nsec = (long)((interval_ms % 1000u) * 1000000u);
    if (repeating) its.it_interval = its.it_value;
    if (timerfd_settime(fd, 0, &its, NULL) != 0) {
        close(fd);
        return 0;
    }
    return (uint64_t)(fd + 1);
#else
    (void)repeating;
    pthread_mutex_lock(&g_stub_mu);
    uint64_t id = g_next_stub_id++;
    pthread_mutex_unlock(&g_stub_mu);
    return id;
#endif
}

int32_t zr_and_timer_arm(uint64_t handle, uint32_t ms, int32_t immediate) {
    if (handle == 0) return -1;
#if defined(__ANDROID__)
    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    if (immediate) {
        its.it_value.tv_nsec = 1;
    } else {
        its.it_value.tv_sec = (time_t)(ms / 1000u);
        its.it_value.tv_nsec = (long)((ms % 1000u) * 1000000u);
    }
    return timerfd_settime((int)(handle - 1), 0, &its, NULL);
#else
    (void)ms;
    (void)immediate;
    return 0;
#endif
}

void zr_and_timer_disarm(uint64_t handle) {
#if defined(__ANDROID__)
    if (handle == 0) return;
    struct itimerspec zero;
    memset(&zero, 0, sizeof(zero));
    timerfd_settime((int)(handle - 1), 0, &zero, NULL);
#else
    (void)handle;
#endif
}

void zr_and_timer_destroy(uint64_t handle) {
    zr_and_fd_close(handle);
}

void zr_and_native_window_release(uint64_t win) {
#if defined(__ANDROID__)
    if (win) ANativeWindow_release((ANativeWindow *)(uintptr_t)win);
#else
    (void)win;
#endif
}

int32_t zr_and_choreographer_post(uint64_t tag) {
#if defined(__ANDROID__)
    (void)tag;
    AChoreographer *ch = AChoreographer_getInstance();
    return ch ? 0 : -1;
#else
    (void)tag;
    return -1;
#endif
}

int32_t zr_and_audio_open_stream(uint32_t *out_rate, uint32_t *out_channels, uint64_t *out_stream) {
    if (out_rate) *out_rate = 48000u;
    if (out_channels) *out_channels = 2u;
    if (out_stream) *out_stream = 0;
#if defined(__ANDROID__)
    AAudioStreamBuilder *b = NULL;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK || !b) return -1;
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStream *s = NULL;
    aaudio_result_t rc = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (rc != AAUDIO_OK || !s) return -1;
    if (out_rate) *out_rate = (uint32_t)AAudioStream_getSampleRate(s);
    if (out_channels) *out_channels = (uint32_t)AAudioStream_getChannelCount(s);
    if (AAudioStream_requestStart(s) != AAUDIO_OK) {
        AAudioStream_close(s);
        return -1;
    }
    if (out_stream) *out_stream = (uint64_t)(uintptr_t)s;
    return 0;
#else
    return 0;
#endif
}

void zr_and_audio_close_stream(uint64_t stream) {
#if defined(__ANDROID__)
    if (stream) {
        AAudioStream *s = (AAudioStream *)(uintptr_t)stream;
        AAudioStream_requestStop(s);
        AAudioStream_close(s);
    }
#else
    (void)stream;
#endif
}

int32_t zr_and_asset_exists(const uint8_t *key, size_t key_len, uint64_t *out_size) {
    (void)key; (void)key_len;
    if (out_size) *out_size = 0;
    return -2; // UNAVAILABLE outside initialized Android AAssetManager
}

int32_t zr_and_asset_read(const uint8_t *key, size_t key_len, uint8_t *out_buf, size_t out_cap, uint32_t *out_len) {
    (void)key; (void)key_len; (void)out_buf; (void)out_cap;
    if (out_len) *out_len = 0;
    return -2;
}

uint64_t zr_and_mutex_create(void) {
    pthread_mutex_t *m = (pthread_mutex_t *)malloc(sizeof(*m));
    if (!m) return 0;
    if (pthread_mutex_init(m, NULL) != 0) {
        free(m);
        return 0;
    }
    return (uint64_t)(uintptr_t)m;
}

void zr_and_mutex_lock(uint64_t m) {
    if (m) pthread_mutex_lock((pthread_mutex_t *)(uintptr_t)m);
}

void zr_and_mutex_unlock(uint64_t m) {
    if (m) pthread_mutex_unlock((pthread_mutex_t *)(uintptr_t)m);
}

void zr_and_mutex_destroy(uint64_t m) {
    if (m) {
        pthread_mutex_t *pm = (pthread_mutex_t *)(uintptr_t)m;
        pthread_mutex_destroy(pm);
        free(pm);
    }
}

int32_t zr_and_mkdir_p_cache_subdir(const uint8_t *base, size_t base_len, const uint8_t *path, size_t path_len) {
    char pbuf[4096];
    if (copy_cstr(pbuf, sizeof(pbuf), path, path_len) != 0) return -1;
    if (base_len == 0 || path_len < base_len) return -1;
    (void)base;
    size_t i = base_len;
    if (pbuf[i] == '/') i++;
    while (i <= path_len) {
        if (pbuf[i] == '/' || pbuf[i] == '\0') {
            char saved = pbuf[i];
            pbuf[i] = '\0';
            if (mkdir(pbuf, 0700) != 0) {
                if (errno != EEXIST) return -1;
                struct stat st;
                if (stat(pbuf, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
            }
            pbuf[i] = saved;
        }
        if (pbuf[i] == '\0') break;
        i++;
    }
    return 0;
}

int32_t zr_and_file_write_atomic(const uint8_t *path, size_t path_len, const uint8_t *data, size_t data_len) {
    char dst[4096];
    char tmp[4160];
    if (copy_cstr(dst, sizeof(dst), path, path_len) != 0) return -1;
    pthread_mutex_lock(&g_stub_mu);
    uint64_t seq = g_next_stub_id++;
    pthread_mutex_unlock(&g_stub_mu);
    snprintf(tmp, sizeof(tmp), "%s.zrw-tmp-%d-%llu", dst, (int)getpid(), (unsigned long long)seq);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < data_len) {
        ssize_t n = write(fd, data + off, data_len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, dst) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int32_t zr_and_file_read_size(const uint8_t *path, size_t path_len, uint64_t *out_size) {
    char pbuf[4096];
    if (copy_cstr(pbuf, sizeof(pbuf), path, path_len) != 0) return -1;
    struct stat st;
    if (stat(pbuf, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    if (out_size) *out_size = (uint64_t)st.st_size;
    return 0;
}

uint64_t zr_and_fonts_count_system(void) {
    return 0;
}

void zr_and_activity_set_back(int32_t enabled) { g_last_back = enabled; }
void zr_and_activity_set_editor(int32_t active) { g_last_editor = active; }
void zr_and_activity_finish(void) { g_finish_calls++; }
