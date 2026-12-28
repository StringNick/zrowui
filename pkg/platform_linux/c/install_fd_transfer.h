#pragma once
#include <stdint.h>
enum {
    ZR_INSTALL_FD_PARENT = 0, ZR_INSTALL_FD_APP, ZR_INSTALL_FD_STAGE, ZR_INSTALL_FD_STATE,
    ZR_INSTALL_FD_TRUST_LOCK, ZR_INSTALL_FD_INSTALL_LOCK, ZR_INSTALL_FD_APP_LOCK, ZR_INSTALL_FD_METADATA, ZR_INSTALL_FD_COUNT,
    ZR_INSTALL_FD_TRUNCATED_EXIT = 73
};
typedef enum { ZR_FD_OK, ZR_FD_TIMEOUT, ZR_FD_INVALID, ZR_FD_FAILED, ZR_FD_UNCERTAIN } zr_fd_result;
__attribute__((visibility("hidden"))) zr_fd_result zr_install_fds_send(int socket_fd, const int fds[ZR_INSTALL_FD_COUNT], uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_fd_result zr_install_fds_receive(int socket_fd, int out[ZR_INSTALL_FD_COUNT], uint32_t timeout_ms);
