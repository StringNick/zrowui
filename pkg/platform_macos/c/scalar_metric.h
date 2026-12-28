#ifndef ZR_SCALAR_METRIC_H
#define ZR_SCALAR_METRIC_H
#include <stdint.h>

// Scalar ASCII single-line CoreText measurement (service 13 ops 2 and 3).
// Borrowed bytes and output pointers are valid only for the duration of the call.
// Returns 0 on success, 1 on invalid input, 2 on native failure (including ObjC exceptions);
// outputs are unchanged on failure. Call on the main thread.
int zr_scalar_metric(const uint8_t *bytes, uint32_t length, float *width, float *height);

// No-wrap line-fit certificate for ASCII bytes against a finite positive float width.
// Outputs are unchanged on failure. Call on the main thread.
int zr_scalar_metric_one_line(const uint8_t *bytes, uint32_t length, float width, int *one_line);

#endif
