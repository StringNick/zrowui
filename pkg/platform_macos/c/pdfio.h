// PDF shim (pdf-documents): CoreGraphics CGPDFDocument opened from bytes, the page sizes read once, pages rasterized to premultiplied sRGB RGBA8 on an
// opaque white sheet. Plain C ABI, fixed-width types, no AppKit and no Metal. Native does no file or network I/O: the bytes are the caller's:
// the caller makes them with malloc and zr_pdf_open takes them over (the shim frees them when the document is closed, or at once when the open fails).
//
// Threads: every entry point may run on any thread (each runs in its own autorelease pool). A zr_pdf is NOT safe for concurrent calls: zr_pdf_open
// and zr_pdf_close are the owner's, zr_pdf_render runs on the decode thread of a context and the caller serializes renders of one document
// (pdfio.zig holds a per-document mutex). The page sizes are read in zr_pdf_open and never again, so asking for them never touches CoreGraphics.
#ifndef ZROW_PDFIO_H
#define ZROW_PDFIO_H
#include <stddef.h>
#include <stdint.h>

typedef struct zr_pdf zr_pdf; // an opened document, owned by the shim until zr_pdf_close

enum {
    ZR_PDF_OK = 0,
    ZR_PDF_MALFORMED = 1,       // not a PDF, corrupt, no pages, or a page with no usable size
    ZR_PDF_ENCRYPTED = 2,       // encrypted and not openable without a password
    ZR_PDF_TOO_MANY_PAGES = 3,  // more pages than the caller's max_pages
    ZR_PDF_NO_MEMORY = 4,
    ZR_PDF_FAILED = 5,          // CoreGraphics failed for another reason
    ZR_PDF_CANCELED = 6,        // the caller's cancel flag was set before the raster started
    ZR_PDF_BAD_ARG = 7,         // page index out of range, or a pixel size that does not match
};

// Opens `bytes` (len > 0, malloc'd, owned by the shim from this call on, on every outcome). This is the slow call (xref, page tree, every page size): the caller
// runs it on a background thread, never on a thread of the application. On ZR_PDF_OK *out is the document, *pages its page count (1..max_pages) and `sizes` (2 * max_pages doubles, the
// caller's) holds {width, height} in points per page with the page's /Rotate and crop box applied. A document that is encrypted (or locked) is
// ZR_PDF_ENCRYPTED even when it opens with an empty password. Otherwise *out is NULL.
int zr_pdf_open(const uint8_t *bytes, size_t len, uint32_t max_pages, zr_pdf **out, uint32_t *pages, double *sizes);

// Rasterizes page `index` into `pixels` (exactly width * height * 4 bytes, rows tight, top row first): premultiplied sRGB RGBA8 on an opaque white
// sheet, the whole page stretched to width x height. `cancel` (may be NULL) is read before the raster starts; once CoreGraphics is drawing it cannot be
// interrupted.
int zr_pdf_render(zr_pdf *doc, uint32_t index, uint32_t width, uint32_t height, uint8_t *pixels, size_t len, const volatile int *cancel);

// Releases the document and the copy of its bytes. NULL is ignored.
void zr_pdf_close(zr_pdf *doc);
#endif
