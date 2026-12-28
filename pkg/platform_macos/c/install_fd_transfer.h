#pragma once
#include <stdint.h>
/* Internal transport only: receipt does not authenticate a peer, authorize installation or transfer cleanup ownership. */
enum {
    ZR_INSTALL_FD_PARENT = 0, ZR_INSTALL_FD_APP, ZR_INSTALL_FD_STAGE, ZR_INSTALL_FD_STATE,
    ZR_INSTALL_FD_TRUST_LOCK, ZR_INSTALL_FD_INSTALL_LOCK, ZR_INSTALL_FD_APP_LOCK, ZR_INSTALL_FD_METADATA, ZR_INSTALL_FD_COUNT,
    ZR_INSTALL_FD_TRUNCATED_EXIT = 73
};
typedef enum { ZR_FD_OK, ZR_FD_TIMEOUT, ZR_FD_INVALID, ZR_FD_FAILED, ZR_FD_UNCERTAIN } zr_fd_result;
/* Send duplicates capabilities. Sender retains all fds. A failure after sendmsg is uncertain. */
__attribute__((visibility("hidden"))) zr_fd_result zr_install_fds_send(int socket_fd, const int fds[ZR_INSTALL_FD_COUNT], uint32_t timeout_ms);
/* Helper startup only: on success the caller owns all returned CLOEXEC fds; on failure none are returned.
 * The receiver must be single-threaded until CLOEXEC is set. Darwin may install undisclosed fds on MSG_CTRUNC;
 * in that case (or on unparseable/unexpected ancillary data) this function immediately
 * _exit(ZR_INSTALL_FD_TRUNCATED_EXIT), so the kernel closes them all.
 * The sender must observe actual process exit and retain ownership until authenticated acknowledgement.
 * Any other uncertain cleanup also requires terminating and reaping the receiver before reuse. */
__attribute__((visibility("hidden"))) zr_fd_result zr_install_fds_receive(int socket_fd, int out[ZR_INSTALL_FD_COUNT], uint32_t timeout_ms);
