#ifndef ZROWUI_CLI_HDIFF_H
#define ZROWUI_CLI_HDIFF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// On success, dst starts with one Zstd frame shorter than dst_len.
// On failure, return zero and discard the contents of dst.
uint64_t zr_cli_hdiff(const uint8_t *old, size_t old_len, const uint8_t *fresh,
                      size_t fresh_len, uint8_t *dst, size_t dst_len);

uint64_t zr_cli_hdiff_encode(const uint8_t *old, size_t old_len, const uint8_t *fresh,
                             size_t fresh_len, uint8_t *dst, size_t dst_len);

#ifdef __cplusplus
}
#endif
#endif
