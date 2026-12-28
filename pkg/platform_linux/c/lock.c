#include <pthread.h>
#include <stdlib.h>

// Separate native-owned storage: the portable Context and the public ABI do not change.
void *zl_mutex_create(void) {
    pthread_mutex_t *m = malloc(sizeof *m);
    if (!m) return NULL;
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) != 0) { free(m); return NULL; }
    int rc = pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_NONE);
    if (rc == 0) rc = pthread_mutex_init(m, &attr);
    pthread_mutexattr_destroy(&attr);
    if (rc != 0) { free(m); return NULL; }
    return m;
}
void zl_mutex_destroy(void *m) {
    if (pthread_mutex_destroy(m) != 0) abort();
    free(m);
}
void zl_mutex_lock(void *m) { if (pthread_mutex_lock(m) != 0) abort(); }
void zl_mutex_unlock(void *m) { if (pthread_mutex_unlock(m) != 0) abort(); }
