// See pdfio.h. Objective-C with ARC; CoreGraphics objects are created and released inside each call, except the document, which lives until zr_pdf_close.
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "pdfio.h"

struct zr_pdf {
    CGPDFDocumentRef doc; // owns the bytes through its provider
    uint32_t pages;
};

static void release_copy(void *info, const void *data, size_t size) {
    (void)info;
    (void)size;
    free((void *)data);
}

// The size of a page in points with its /Rotate applied (the crop box, as a viewer shows it).
static void page_size(CGPDFPageRef page, double *w, double *h) {
    CGRect box = CGPDFPageGetBoxRect(page, kCGPDFCropBox);
    double bw = fabs(box.size.width), bh = fabs(box.size.height);
    if (CGPDFPageGetRotationAngle(page) % 180 != 0) {
        double t = bw;
        bw = bh;
        bh = t;
    }
    *w = bw;
    *h = bh;
}

int zr_pdf_open(const uint8_t *bytes, size_t len, uint32_t max_pages, zr_pdf **out, uint32_t *pages, double *sizes) {
    *out = NULL;
    *pages = 0;
    if (!bytes || len == 0) {
        free((void *)bytes);
        return ZR_PDF_MALFORMED;
    }
    @autoreleasepool {
        CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, bytes, len, release_copy); // frees the bytes with the provider
        if (!provider) {
            free((void *)bytes);
            return ZR_PDF_NO_MEMORY;
        }
        CGPDFDocumentRef doc = CGPDFDocumentCreateWithProvider(provider);
        CGDataProviderRelease(provider);
        if (!doc) return ZR_PDF_MALFORMED;
        if (CGPDFDocumentIsEncrypted(doc) || !CGPDFDocumentIsUnlocked(doc)) {
            CGPDFDocumentRelease(doc);
            return ZR_PDF_ENCRYPTED;
        }
        size_t n = CGPDFDocumentGetNumberOfPages(doc);
        if (n == 0) {
            CGPDFDocumentRelease(doc);
            return ZR_PDF_MALFORMED;
        }
        if (n > max_pages) {
            CGPDFDocumentRelease(doc);
            return ZR_PDF_TOO_MANY_PAGES;
        }
        for (size_t i = 0; i < n; i++) {
            CGPDFPageRef page = CGPDFDocumentGetPage(doc, i + 1);
            double w = 0, h = 0;
            if (page) page_size(page, &w, &h);
            if (!page || !isfinite(w) || !isfinite(h) || w < 1.0 || h < 1.0) { // a page smaller than a point cannot be shown
                CGPDFDocumentRelease(doc);
                return ZR_PDF_MALFORMED;
            }
            sizes[2 * i] = w;
            sizes[2 * i + 1] = h;
        }
        zr_pdf *d = (zr_pdf *)calloc(1, sizeof(zr_pdf));
        if (!d) {
            CGPDFDocumentRelease(doc);
            return ZR_PDF_NO_MEMORY;
        }
        d->doc = doc;
        d->pages = (uint32_t)n;
        *out = d;
        *pages = (uint32_t)n;
        return ZR_PDF_OK;
    }
}

int zr_pdf_render(zr_pdf *d, uint32_t index, uint32_t width, uint32_t height, uint8_t *pixels, size_t len, const volatile int *cancel) {
    if (!d || index >= d->pages || width == 0 || height == 0 || !pixels || len != (size_t)width * height * 4) return ZR_PDF_BAD_ARG;
    if (cancel && *cancel) return ZR_PDF_CANCELED;
    @autoreleasepool {
        CGPDFPageRef page = CGPDFDocumentGetPage(d->doc, index + 1);
        if (!page) return ZR_PDF_FAILED;
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!cs) return ZR_PDF_NO_MEMORY;
        CGContextRef cg = CGBitmapContextCreate(pixels, width, height, 8, (size_t)width * 4, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(cs);
        if (!cg) return ZR_PDF_NO_MEMORY;
        double pw, ph;
        page_size(page, &pw, &ph);
        CGContextSetRGBFillColor(cg, 1, 1, 1, 1);
        CGContextFillRect(cg, CGRectMake(0, 0, width, height));
        CGContextSetInterpolationQuality(cg, kCGInterpolationHigh);
        // The bitmap is bottom-up in CoreGraphics' space. The drawing transform puts the page upright, rotation applied, into {0,0,pw,ph}; the rect is
        // then stretched to the pixel size (the size in points times the scale, rounded up to whole pixels).
        CGContextScaleCTM(cg, (CGFloat)width / pw, (CGFloat)height / ph);
        CGContextConcatCTM(cg, CGPDFPageGetDrawingTransform(page, kCGPDFCropBox, CGRectMake(0, 0, pw, ph), 0, false));
        CGContextClipToRect(cg, CGPDFPageGetBoxRect(page, kCGPDFCropBox));
        CGContextDrawPDFPage(cg, page);
        CGContextRelease(cg);
        return ZR_PDF_OK;
    }
}

void zr_pdf_close(zr_pdf *d) {
    if (!d) return;
    if (d->doc) CGPDFDocumentRelease(d->doc);
    free(d);
}
