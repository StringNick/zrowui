#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
/* Helper-only wait for a child the helper itself spawned, with a dedicated pipe and native nonce.
 * This does not authenticate the executable, launch a process, authorize journal confirmation or roll back. */
typedef struct { pid_t pid; bool exited; bool reaped; int code; int status; } zr_install_child;
typedef enum { ZR_HEALTH_CONFIRMED, ZR_HEALTH_EXITED, ZR_HEALTH_TIMEOUT, ZR_HEALTH_INVALID, ZR_HEALTH_FAILED, ZR_HEALTH_UNCERTAIN } zr_health_result;
/* On success the child can still be alive. Observation never reaps the child: its PID stays reserved
 * until controlled group cleanup. On every non-success the caller retains cleanup ownership. */
__attribute__((visibility("hidden"))) zr_health_result zr_install_health_wait(zr_install_child *child, int pipe_fd, const uint8_t nonce[32], uint32_t timeout_ms);
typedef enum { ZR_CHILD_STOPPED, ZR_CHILD_INVALID, ZR_CHILD_UNCERTAIN } zr_child_stop_result;
/* Only for a child spawned as leader of its own process group. It attempts termination but
 * currently always returns UNCERTAIN: process-group inspection cannot prove that no descendant
 * detached. The caller must keep rollback and resource release fail-closed. */
__attribute__((visibility("hidden"))) zr_child_stop_result zr_install_child_stop(zr_install_child *child, uint32_t timeout_ms);
/* For a helper-owned START_SUSPENDED child only before any SIGCONT attempt. No application
 * instructions have run, so no descendants exist. Kills the exact unreaped PID and reaps it. */
__attribute__((visibility("hidden"))) zr_child_stop_result zr_install_suspended_stop(zr_install_child *child, uint32_t timeout_ms);
