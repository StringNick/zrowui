#include "thread_watch.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>

typedef struct {
    void *token;
    zl_thread_exit_fn fn;
} slot;

static pthread_key_t key;
static pthread_once_t key_once = PTHREAD_ONCE_INIT;
static int key_status;

static void on_exit_thread(void *value) {
    slot s = *(slot *)value;
    free(value);
    s.fn(s.token);
}

// The destructor runs on a thread that can outlive any caller's idea of "done" (a JS close event precedes
// it). Pin this image so its code can never be unmapped under a pending destructor; this also bounds the
// pthread key to one per process instead of one per load.
static void pin_image(void) {
    Dl_info info;
    if (dladdr((void *)on_exit_thread, &info) && info.dli_fname) {
        void *h = dlopen(info.dli_fname, RTLD_NOLOAD | RTLD_NODELETE);
        (void)h;  // intentionally never dlclosed
    }
}

static void make_key(void) {
    pin_image();
    key_status = pthread_key_create(&key, on_exit_thread);
}

int zl_thread_watch(void *token, zl_thread_exit_fn fn) {
    pthread_once(&key_once, make_key);
    if (key_status != 0) return -1;
    if (pthread_getspecific(key) != NULL) return 1;
    slot *s = malloc(sizeof *s);
    if (!s) return -1;
    s->token = token;
    s->fn = fn;
    if (pthread_setspecific(key, s) != 0) {
        free(s);
        return -1;
    }
    return 0;
}

int zl_thread_unwatch(void) {
    pthread_once(&key_once, make_key);
    if (key_status != 0) return 1;
    slot *s = pthread_getspecific(key);
    if (s == NULL) return 1;
    if (pthread_setspecific(key, NULL) != 0) return 1;
    on_exit_thread(s);
    return 0;
}

int zl_thread_watch_matches(const void *token) {
    if (!token) return 0;
    pthread_once(&key_once, make_key);
    if (key_status != 0) return 0;
    const slot *s = pthread_getspecific(key);
    return s != NULL && s->token == token;
}
