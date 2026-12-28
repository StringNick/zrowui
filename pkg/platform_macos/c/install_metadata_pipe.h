#pragma once
#include <stddef.h>
#include <stdint.h>
/* Internal helper-only bounded read. The dedicated pipe is borrowed and no other reader may consume it.
 * EOF is mandatory; no bytes, paths, claimed time or metadata from this pipe establish authority. */
typedef enum { ZR_META_OK, ZR_META_TIMEOUT, ZR_META_INVALID, ZR_META_FAILED, ZR_META_UNCERTAIN } zr_meta_result;
__attribute__((visibility("hidden"))) zr_meta_result zr_install_metadata_read(
    int fd, uint8_t *buffer, size_t capacity, size_t *used, uint32_t timeout_ms);
/* One-shot single-threaded helper only. Writes the nonce ACK under a deadline, temporarily ignoring SIGPIPE. */
__attribute__((visibility("hidden"))) zr_meta_result zr_install_ack_write(int fd, const uint8_t nonce[32], uint32_t timeout_ms);
/* Helper signals the socket only to establish kernel peer credentials; the host never reads that
 * direction. HELLO travels over the dedicated ACK pipe, which cannot transport SCM_RIGHTS. */
__attribute__((visibility("hidden"))) zr_meta_result zr_install_hello_write(int socket_fd, int ack_fd, uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_meta_result zr_install_hello_read(int socket_fd, int ack_fd, uint32_t timeout_ms);
/* Bounded write to the dedicated metadata pipe; a non-success after any write is uncertain. */
__attribute__((visibility("hidden"))) zr_meta_result zr_install_metadata_write(int fd, const uint8_t *bytes, size_t length, uint32_t timeout_ms);
