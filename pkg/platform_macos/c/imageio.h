// ImageIO shim (G0b): decodes an encoded picture to premultiplied sRGB RGBA8 with the EXIF orientation applied. Plain C ABI,
// fixed-width types, no AppKit and no Metal. Native does no file or network I/O: the bytes are the caller's, borrowed, never kept
// past zr_img_source_close.
//
// Threads: every entry point may run on any thread (each runs in its own autorelease pool) and works on the calling thread. Since G0c the
// application Worker only reads headers (zr_img_source_open, zr_img_source_header); the decode thread of the context also decodes.
// Formats: PNG, JPEG, GIF, WebP, HEIC and BMP; GIF, APNG and WebP animations frame by frame (FR-6).
#ifndef ZROW_IMAGEIO_H
#define ZROW_IMAGEIO_H
#include <stddef.h>
#include <stdint.h>

typedef struct zr_img_source zr_img_source; // an encoded picture opened by ImageIO; borrows the caller's bytes until zr_img_source_close
typedef struct zr_img zr_img;               // a decoded picture, owned by the shim until zr_img_close

enum {
    ZR_IMG_OK = 0,
    ZR_IMG_UNSUPPORTED = 1, // ImageIO reads it as a format outside the six
    ZR_IMG_MALFORMED = 2,   // not readable as the format the caller named, or no usable header
    ZR_IMG_TOO_LARGE = 3,   // more source pixels than any decode may allocate (the input size is the caller's cap)
    ZR_IMG_NO_MEMORY = 4,
    ZR_IMG_FAILED = 5,      // ImageIO failed for another reason
    ZR_IMG_LIMIT = 6,       // the decoded picture would be larger than the caller's budget
    ZR_IMG_CANCELED = 7,    // the caller's cancel flag was set between phases
};

// The formats, numbered as the portable sniff (src/image/sniff.zig `Format`); imageio.zig checks the numbers at compile time.
enum {
    ZR_IMG_PNG = 1,
    ZR_IMG_JPEG = 2,
    ZR_IMG_GIF = 3,
    ZR_IMG_BMP = 4,
    ZR_IMG_WEBP = 5,
    ZR_IMG_HEIC = 6,
};

// What the header of the picture says, read by ImageIO without decoding a pixel: the stored size (before the EXIF turn), the EXIF
// orientation 1..8 (0 when it has none) and the index of the picture to decode (the primary image of a HEIC, else 0). FR-6: `frames`, the
// frames of an animation (GIF, PNG, WebP with more than one image; 1 for every other picture), and `loops`, how many times it plays (0: for ever).
typedef struct {
    uint64_t width, height;
    uint32_t orientation;
    uint32_t index;
    uint32_t frames;
    uint32_t loops;
} zr_img_header;

// Since LX7d the policy is the caller's (platform/macos/imageio.zig, on the portable code of src/image/): the format from the first
// bytes, the container walk that refuses a cut picture, the claim caps and the size of the decoded picture. The shim only asks ImageIO.
//
// Opens `bytes` (borrowed: valid until zr_img_source_close, which the caller calls before the bytes go) as a picture of `format`
// (ZR_IMG_*). ImageIO's own sniff must agree: no type is ZR_IMG_MALFORMED, a type outside the six ZR_IMG_UNSUPPORTED, another of the
// six ZR_IMG_MALFORMED. On ZR_IMG_OK *out is the source, otherwise NULL. `format` 0 (bytes the portable sniff does not know) only
// classifies them: ZR_IMG_UNSUPPORTED when ImageIO reads them as a format outside the six (ICO, JPEG 2000, ...), else ZR_IMG_MALFORMED.
int zr_img_source_open(const uint8_t *bytes, size_t len, uint32_t format, zr_img_source **out);

// The formats of the six that ImageIO decodes in this process (`CGImageSourceCopyTypeIdentifiers`), bit `1 << (ZR_IMG_* - 1)`. Asked of
// ImageIO once per process (the first call, on any thread); later calls return the same bits.
uint32_t zr_img_formats(void);

// The header of the opened picture (no pixel is read): ZR_IMG_MALFORMED when there is no picture or no size, or a side of 0.
int zr_img_source_header(zr_img_source *src, zr_img_header *out);

// Decodes picture `index` with CGImageSourceCreateThumbnailAtIndex: the EXIF transform applied, the longest side made `side` (the caller
// passes the picture's own longest side, or less to scale it down: never up). On ZR_IMG_OK *out is the decoded picture and *width,
// *height its size (zr_img_read needs width * height * 4 bytes); otherwise *out is NULL. A decode already inside ImageIO cannot be
// interrupted: the caller looks at its cancel flag before and after.
int zr_img_source_decode(zr_img_source *src, uint32_t index, uint32_t side, zr_img **out, uint32_t *width, uint32_t *height);

// FR-6: the delay of frame `index` of an animation in milliseconds as the container states it (the unclamped delay when there is one), or -1
// when it states none. The caller clamps it.
double zr_img_source_delay(zr_img_source *src, uint32_t index);

// Releases the source. NULL is ignored.
void zr_img_source_close(zr_img_source *src);

// Writes the picture as premultiplied sRGB RGBA8, rows tight, into `pixels` (exactly width * height * 4 bytes). ZR_IMG_FAILED on any other size.
int zr_img_read(zr_img *img, uint8_t *pixels, size_t len);

// Releases the picture. NULL is ignored.
void zr_img_close(zr_img *img);

// PNG encoder (offscreen render to PNG, docs/CONTRACT.md "Offscreen render to PNG"). `rgba` is width * height * 4 bytes of STRAIGHT-alpha sRGB RGBA8, rows
// tight. On ZR_IMG_OK *out is a malloc'd PNG of *len bytes (8-bit RGBA, sRGB) the caller releases with zr_img_free; otherwise *out is NULL. `cancel`, may be
// NULL, is read before the encoder starts and again before it finishes: non-zero ends the call with ZR_IMG_CANCELED and no output (an encode already
// inside ImageIO cannot be interrupted). Any thread, on the calling thread.
int zr_img_encode_png(const uint8_t *rgba, uint32_t width, uint32_t height, const volatile int *cancel, uint8_t **out, size_t *len);

// Releases a buffer zr_img_encode_png returned. NULL is ignored.
void zr_img_free(uint8_t *bytes);

// The same encode on a serial utility-QoS queue of the process. `done` runs exactly once on that queue (never inline) with the status of
// zr_img_encode_png and its output, which `done` owns; the call itself returns ZR_IMG_OK once the job is queued and ZR_IMG_FAILED (`done` never
// called) when it could not be. `rgba` and `cancel` must stay valid until `done` runs. Any thread.
typedef void (*zr_img_encode_done)(void *user, int status, uint8_t *png, size_t len);
// `group` (may be NULL) is a zr_img_group: the job belongs to it from this call until `done` has returned, so zr_img_group_wait observes it finished.
typedef struct zr_img_group zr_img_group;
int zr_img_encode_png_async(const uint8_t *rgba, uint32_t width, uint32_t height, const volatile int *cancel, zr_img_group *group, zr_img_encode_done done, void *user);
// A set of encode jobs a owner waits for at teardown. Destroying it does not wait; a queued job keeps it alive until it ran. NULL if out of memory.
zr_img_group *zr_img_group_create(void);
void zr_img_group_destroy(zr_img_group *group);
// 0 once every job started in the group has finished (done returned), -1 after timeout_ms.
int zr_img_group_wait(zr_img_group *group, uint32_t timeout_ms);
#endif
