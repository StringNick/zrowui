#pragma once
#include <stddef.h>
#include <stdint.h>
/* Internal helper-only bounded read/write on inherited pipes. */
typedef enum { ZR_META_OK, ZR_META_TIMEOUT, ZR_META_INVALID, ZR_META_FAILED, ZR_META_UNCERTAIN } zr_meta_result;
__attribute__((visibility("hidden"))) zr_meta_result zr_install_metadata_read(
    int fd, uint8_t *buffer, size_t capacity, size_t *used, uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_meta_result zr_install_ack_write(int fd, const uint8_t nonce[32], uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_meta_result zr_install_hello_write(int socket_fd, int ack_fd, uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_meta_result zr_install_hello_read(int socket_fd, int ack_fd, uint32_t timeout_ms);
__attribute__((visibility("hidden"))) zr_meta_result zr_install_metadata_write(int fd, const uint8_t *bytes, size_t length, uint32_t timeout_ms);
