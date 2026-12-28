#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

/* Internal helper primitive. An armed watch owns its kqueue fd until closed. */
typedef struct {
    int queue_fd;
    pid_t pid;
    bool observed;
} zr_install_parent_watch;
typedef enum {
    ZR_PARENT_OK = 0,
    ZR_PARENT_TIMEOUT = 1,
    ZR_PARENT_INVALID = 2,
    ZR_PARENT_FAILED = 3,
    ZR_PARENT_UNCERTAIN = 4
} zr_parent_result;
/* Initialize exactly once before use; a live watch must be closed before reinitializing. */
__attribute__((visibility("hidden"))) void zr_install_parent_init(zr_install_parent_watch *watch);
/* The connected Unix socket peer supplies the kernel audit token, never a caller-provided PID.
 * Arm before ACK and keep the socket peer authenticated by the encompassing handoff protocol. */
__attribute__((visibility("hidden"))) zr_parent_result zr_install_parent_arm(zr_install_parent_watch *watch, int peer_socket);
/* Monotonic deadline, bounded to two minutes. Only NOTE_EXIT is proof of exit. */
__attribute__((visibility("hidden"))) zr_parent_result zr_install_parent_wait(zr_install_parent_watch *watch, uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_parent_result zr_install_parent_close(zr_install_parent_watch *watch);
