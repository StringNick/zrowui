#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
typedef struct { pid_t pid; bool exited; bool reaped; int code; int status; } zr_install_child;
typedef enum { ZR_HEALTH_CONFIRMED, ZR_HEALTH_EXITED, ZR_HEALTH_TIMEOUT, ZR_HEALTH_INVALID, ZR_HEALTH_FAILED, ZR_HEALTH_UNCERTAIN } zr_health_result;
__attribute__((visibility("hidden"))) zr_health_result zr_install_health_wait(zr_install_child *child, int pipe_fd, const uint8_t nonce[32], uint32_t timeout_ms);
typedef enum { ZR_CHILD_STOPPED, ZR_CHILD_INVALID, ZR_CHILD_UNCERTAIN } zr_child_stop_result;
__attribute__((visibility("hidden"))) zr_child_stop_result zr_install_child_stop(zr_install_child *child, uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_child_stop_result zr_install_suspended_stop(zr_install_child *child, uint32_t timeout_ms);
__attribute__((visibility("hidden"))) int zr_install_peer_cred(int sock_fd, int32_t *out_pid, uint32_t *out_uid);
