#include "install_bundle_instances.h"
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>

zr_instances_result zr_install_bundle_instances(int bundle_fd, pid_t ignore, uint32_t *count) {
    if (bundle_fd < 0 || count == NULL) return ZR_INSTANCES_FAILED;
    *count = 0;
    char root[MAXPATHLEN + 1];
    memset(root, 0, sizeof(root));
    if (fcntl(bundle_fd, F_GETPATH, root) != 0) return ZR_INSTANCES_FAILED;
    size_t length = strnlen(root, MAXPATHLEN);
    if (length == 0 || length >= MAXPATHLEN - 1 || root[0] != '/') return ZR_INSTANCES_FAILED;
    while (length > 1 && root[length - 1] == '/') root[--length] = 0;
    root[length++] = '/';
    root[length] = 0;
    /* The table can grow between the size query and the fill: ask again with headroom until it fits. */
    pid_t *pids = NULL;
    int used = 0;
    for (int attempt = 0; attempt < 8 && used == 0; attempt++) {
        int bytes = proc_listallpids(NULL, 0);
        if (bytes <= 0) { free(pids); return ZR_INSTANCES_FAILED; }
        /* proc_listallpids returns a number of pids (with NULL: the current count). The buffer gets that many slots plus headroom; a result
         * that does not fit below the capacity is retried, and eight failed attempts count as an incomplete enumeration (abandon). */
        size_t capacity = (size_t)bytes + 256;
        pid_t *grown = realloc(pids, capacity * sizeof(pid_t));
        if (grown == NULL) { free(pids); return ZR_INSTANCES_FAILED; }
        pids = grown;
        int filled = proc_listallpids(pids, (int)(capacity * sizeof(pid_t)));
        if (filled <= 0) { free(pids); return ZR_INSTANCES_FAILED; }
        if ((size_t)filled < capacity) used = filled;
    }
    if (used == 0) { free(pids); return ZR_INSTANCES_FAILED; }
    uint32_t found = 0;
    for (int i = 0; i < used; i++) {
        pid_t pid = pids[i];
        if (pid <= 0 || pid == ignore) continue;
        char path[PROC_PIDPATHINFO_MAXSIZE];
        int n = proc_pidpath(pid, path, sizeof(path));
        if (n <= 0) continue;
        if ((size_t)n >= sizeof(path)) n = (int)sizeof(path) - 1;
        path[n] = 0;
        if (strncmp(path, root, length) == 0) found++;
    }
    free(pids);
    *count = found;
    return found == 0 ? ZR_INSTANCES_NONE : ZR_INSTANCES_RUNNING;
}
