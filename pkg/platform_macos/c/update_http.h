#ifndef ZR_UPDATE_HTTP_H
#define ZR_UPDATE_HTTP_H

#include <stddef.h>
#include <stdint.h>

/* Internal only. The caller owns one handle and must serialize API calls.
 * Data are provisional until independently authenticated against signed metadata.
 * Foundation's own networking buffers are outside the bounded adapter queue.
 * Before creating a session, the exact native image is pinned until process exit:
 * terminal destruction does not prove all callbacks and ARC releases returned. */
typedef struct zr_http_source zr_http_source;
enum zr_http_result {
    ZR_HTTP_DATA = 0,
    ZR_HTTP_PENDING = 1,
    ZR_HTTP_EOF = 2,
    ZR_HTTP_FAILED = 3,
    ZR_HTTP_CANCELLED = 4,
    ZR_HTTP_INVALID = 5,
    /* A resumed (Range) request was not answered by the same object: 200 instead of 206,
     * a different Content-Range, validator or length, or a body past the requested range.
     * No byte of that response may be used; the caller restarts from zero. */
    ZR_HTTP_RESTART = 6,
};

/* HTTPS only, no URL credentials or fragments; deadline is 1..86400 seconds.
 * A successful start returns an owned handle, even if the task fails later. */
int zr_http_start(const uint8_t *url, size_t url_len, uint64_t expected_size,
                  uint32_t deadline_seconds, zr_http_source **out);
/* As zr_http_start, with expected_size the size of the WHOLE artifact. A nonzero offset (< size)
 * requests `Range: bytes=offset-` with `If-Range: validator` (1..256 printable ASCII bytes,
 * never a weak ETag) and delivers only bytes offset..size-1. offset 0 is a plain start and
 * validator may be empty. Bounded (metadata) sources cannot be resumed. */
int zr_http_start_range(const uint8_t *url, size_t url_len, uint64_t expected_size, uint32_t deadline_seconds,
                        uint64_t offset, const uint8_t *validator, size_t validator_len, zr_http_source **out);
/* Copies the validator of the accepted response (strong ETag, else Last-Modified) into out and
 * sets *len (0 when the response had none or has not arrived). Capacity must be 256. */
int zr_http_validator(zr_http_source *source, uint8_t *out, size_t capacity, size_t *len);
/* Why the transfer failed, for a source whose result was FAILED (UNKNOWN until then or when nothing more is known). The reason is one of
 * ZR_HTTP_FAILURE_*; status is the HTTP status when the server answered with one that was refused, else 0. */
enum zr_http_failure_reason {
    ZR_HTTP_FAILURE_UNKNOWN = 0,
    ZR_HTTP_FAILURE_OFFLINE = 1,
    ZR_HTTP_FAILURE_UNREACHABLE = 2,
    ZR_HTTP_FAILURE_TIMEOUT = 3,
    ZR_HTTP_FAILURE_RESPONSE = 4,
};
int zr_http_failure(zr_http_source *source, uint32_t *reason, uint32_t *status);
/* Nonblocking. Capacity is 1..65536. Count is set only for DATA. */
int zr_http_read(zr_http_source *source, uint8_t *out, size_t capacity, size_t *count);
/* Borrowed nonblocking read-end wake fd signaled when data arrives or state changes; -1 if unavailable. */
int zr_http_wake_fd(zr_http_source *source);
/* Idempotent; cancellation does not imply delegate completion. */
void zr_http_cancel(zr_http_source *source);
/* Returns PENDING without releasing until task completion AND session invalidation.
 * On EOF or FAILED/CANCELLED it releases the handle exactly once; do not reuse
 * the pointer. It does not establish that the native image can be unloaded.
 * Destroy may discard unread queued bytes even on EOF. Read until EOF first
 * when delivery of every byte is required. */
int zr_http_destroy(zr_http_source *source);

#endif
