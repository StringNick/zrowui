#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Opens the general UIPasteboard (kind == 1) or a unique named pasteboard (kind == 3).
// Returns 0 on success, negative on error.
int zr_ios_pb_open(uint32_t kind, void **out);
void zr_ios_pb_close(void *pb);
int zr_ios_pb_change_count(void *pb, int64_t *out_change);
int zr_ios_pb_read_text(void *pb, uint8_t **out_data, uint32_t *out_len);
// If expect_change >= 0, writes only if changeCount matches (returns -4 on mismatch).
int zr_ios_pb_write_text(void *pb, const uint8_t *data, uint32_t len, int64_t expect_change, int64_t *out_change);
void zr_ios_pb_free(void *ptr);

#ifdef __cplusplus
}
#endif
