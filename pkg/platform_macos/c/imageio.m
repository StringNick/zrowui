// See imageio.h. Objective-C with ARC; CoreFoundation and ImageIO objects are created and released inside each call.
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>
#include <string.h>
#include "imageio.h"

@interface ZrImg : NSObject {
@public
    CGImageRef image; // retained
    uint32_t width, height;
}
@end
@implementation ZrImg
- (void)dealloc {
    if (image) CGImageRelease(image);
}
@end

// The uniform type identifier ImageIO gives each format of the contract (what it sniffs from the bytes, not from a name), by ZR_IMG_*.
static NSString *format_type(uint32_t format) {
    switch (format) {
    case ZR_IMG_PNG: return @"public.png";
    case ZR_IMG_JPEG: return @"public.jpeg";
    case ZR_IMG_GIF: return @"com.compuserve.gif";
    case ZR_IMG_BMP: return @"com.microsoft.bmp";
    case ZR_IMG_WEBP: return @"org.webmproject.webp";
    case ZR_IMG_HEIC: return @"public.heic";
    default: return nil;
    }
}

static bool supported_type(NSString *t) {
    for (uint32_t f = ZR_IMG_PNG; f <= ZR_IMG_HEIC; f++)
        if ([t isEqualToString:format_type(f)]) return true;
    return false;
}

uint32_t zr_img_formats(void) {
    static uint32_t bits;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        @autoreleasepool {
            CFArrayRef types = CGImageSourceCopyTypeIdentifiers();
            if (!types) return;
            NSArray *list = (__bridge NSArray *)types;
            uint32_t found = 0;
            for (uint32_t f = ZR_IMG_PNG; f <= ZR_IMG_HEIC; f++)
                if ([list containsObject:format_type(f)]) found |= 1u << (f - 1);
            CFRelease(types);
            bits = found;
        }
    });
    return bits;
}

int zr_img_source_open(const uint8_t *bytes, size_t len, uint32_t format, zr_img_source **out) {
    if (!out) return ZR_IMG_FAILED;
    *out = NULL;
    NSString *want = format_type(format); // nil for 0: only the classification below
    if (!bytes || len == 0 || (format != 0 && !want)) return ZR_IMG_MALFORMED;
    @autoreleasepool {
        CFDataRef data = CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, bytes, (CFIndex)len, kCFAllocatorNull);
        if (!data) return ZR_IMG_NO_MEMORY;
        CGImageSourceRef src = CGImageSourceCreateWithData(data, NULL);
        CFRelease(data); // the source retains it; the bytes stay the caller's until zr_img_source_close
        if (!src) return ZR_IMG_MALFORMED;
        CFStringRef t = CGImageSourceGetType(src); // owned by the source
        int rc = ZR_IMG_OK;
        if (!t) rc = ZR_IMG_MALFORMED;
        else if (!want || ![(__bridge NSString *)t isEqualToString:want]) rc = supported_type((__bridge NSString *)t) ? ZR_IMG_MALFORMED : ZR_IMG_UNSUPPORTED;
        if (rc != ZR_IMG_OK) {
            CFRelease(src);
            return rc;
        }
        *out = (zr_img_source *)src;
        return ZR_IMG_OK;
    }
}

int zr_img_source_header(zr_img_source *source, zr_img_header *h) {
    if (!source || !h) return ZR_IMG_FAILED;
    memset(h, 0, sizeof *h);
    @autoreleasepool {
        CGImageSourceRef src = (CGImageSourceRef)source;
        size_t count = CGImageSourceGetCount(src);
        if (count == 0) return ZR_IMG_MALFORMED;
        size_t index = CGImageSourceGetPrimaryImageIndex(src);
        if (index >= count || index > UINT32_MAX) index = 0;
        CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(src, index, NULL);
        if (!props) return ZR_IMG_MALFORMED;
        NSDictionary *p = (__bridge_transfer NSDictionary *)props;
        NSNumber *pw = p[(__bridge NSString *)kCGImagePropertyPixelWidth];
        NSNumber *ph = p[(__bridge NSString *)kCGImagePropertyPixelHeight];
        NSNumber *po = p[(__bridge NSString *)kCGImagePropertyOrientation];
        if (![pw isKindOfClass:NSNumber.class] || ![ph isKindOfClass:NSNumber.class]) return ZR_IMG_MALFORMED;
        uint64_t sw = pw.unsignedLongLongValue, sh = ph.unsignedLongLongValue;
        if (sw == 0 || sh == 0) return ZR_IMG_MALFORMED;
        h->width = sw;
        h->height = sh;
        h->orientation = [po isKindOfClass:NSNumber.class] && po.intValue >= 1 && po.intValue <= 8 ? (uint32_t)po.intValue : 0;
        h->index = (uint32_t)index;
        // FR-6: an animation is a GIF, PNG or WebP with more than one image; a HEIC with several is a collection, shown by its primary image.
        h->frames = 1;
        h->loops = 0;
        NSString *t = (__bridge NSString *)CGImageSourceGetType(src);
        NSString *dict = nil, *loopKey = nil;
        if ([t isEqualToString:@"com.compuserve.gif"]) { dict = (__bridge NSString *)kCGImagePropertyGIFDictionary; loopKey = (__bridge NSString *)kCGImagePropertyGIFLoopCount; }
        else if ([t isEqualToString:@"public.png"]) { dict = (__bridge NSString *)kCGImagePropertyPNGDictionary; loopKey = (__bridge NSString *)kCGImagePropertyAPNGLoopCount; }
        else if ([t isEqualToString:@"org.webmproject.webp"]) { dict = (__bridge NSString *)kCGImagePropertyWebPDictionary; loopKey = (__bridge NSString *)kCGImagePropertyWebPLoopCount; }
        if (dict && count > 1) {
            h->frames = count > UINT32_MAX ? UINT32_MAX : (uint32_t)count;
            CFDictionaryRef fileProps = CGImageSourceCopyProperties(src, NULL);
            if (fileProps) {
                NSDictionary *fp = (__bridge_transfer NSDictionary *)fileProps;
                NSDictionary *d = fp[dict];
                NSNumber *loops = [d isKindOfClass:NSDictionary.class] ? d[loopKey] : nil;
                if ([loops isKindOfClass:NSNumber.class] && loops.longLongValue > 0) h->loops = loops.longLongValue > UINT32_MAX ? UINT32_MAX : (uint32_t)loops.longLongValue;
            }
        }
        return ZR_IMG_OK;
    }
}

double zr_img_source_delay(zr_img_source *source, uint32_t index) {
    if (!source) return -1;
    @autoreleasepool {
        CGImageSourceRef src = (CGImageSourceRef)source;
        if (index >= CGImageSourceGetCount(src)) return -1;
        CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(src, index, NULL);
        if (!props) return -1;
        NSDictionary *p = (__bridge_transfer NSDictionary *)props;
        NSString *const pairs[3][3] = {
            {(__bridge NSString *)kCGImagePropertyGIFDictionary, (__bridge NSString *)kCGImagePropertyGIFUnclampedDelayTime, (__bridge NSString *)kCGImagePropertyGIFDelayTime},
            {(__bridge NSString *)kCGImagePropertyPNGDictionary, (__bridge NSString *)kCGImagePropertyAPNGUnclampedDelayTime, (__bridge NSString *)kCGImagePropertyAPNGDelayTime},
            {(__bridge NSString *)kCGImagePropertyWebPDictionary, (__bridge NSString *)kCGImagePropertyWebPUnclampedDelayTime, (__bridge NSString *)kCGImagePropertyWebPDelayTime},
        };
        for (int i = 0; i < 3; i++) {
            NSDictionary *d = p[pairs[i][0]];
            if (![d isKindOfClass:NSDictionary.class]) continue;
            for (int k = 1; k < 3; k++) {
                NSNumber *n = d[pairs[i][k]];
                if ([n isKindOfClass:NSNumber.class] && n.doubleValue > 0) return n.doubleValue * 1000.0;
            }
            return 0;
        }
        return -1;
    }
}

int zr_img_source_decode(zr_img_source *source, uint32_t index, uint32_t side, zr_img **out, uint32_t *width, uint32_t *height) {
    if (!source || !out || !width || !height) return ZR_IMG_FAILED;
    *out = NULL;
    *width = 0;
    *height = 0;
    if (side == 0) return ZR_IMG_MALFORMED;
    @autoreleasepool {
        NSDictionary *opts = @{
            (__bridge NSString *)kCGImageSourceCreateThumbnailFromImageAlways : @YES,
            (__bridge NSString *)kCGImageSourceCreateThumbnailWithTransform : @YES,
            (__bridge NSString *)kCGImageSourceShouldCacheImmediately : @YES,
            (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize : @(side),
        };
        CGImageRef img = CGImageSourceCreateThumbnailAtIndex((CGImageSourceRef)source, index, (__bridge CFDictionaryRef)opts);
        if (!img) return ZR_IMG_MALFORMED;
        size_t w = CGImageGetWidth(img), ht = CGImageGetHeight(img);
        if (w == 0 || ht == 0 || w > UINT32_MAX || ht > UINT32_MAX) {
            CGImageRelease(img);
            return ZR_IMG_MALFORMED;
        }
        ZrImg *z = [ZrImg new];
        z->image = img; // z owns it
        z->width = (uint32_t)w;
        z->height = (uint32_t)ht;
        *width = z->width;
        *height = z->height;
        *out = (zr_img *)CFBridgingRetain(z);
        return ZR_IMG_OK;
    }
}

void zr_img_source_close(zr_img_source *source) {
    if (source) CFRelease((CGImageSourceRef)source);
}

int zr_img_read(zr_img *handle, uint8_t *pixels, size_t len) {
    ZrImg *z = (__bridge ZrImg *)handle;
    if (!z || !pixels || len != (size_t)z->width * z->height * 4) return ZR_IMG_FAILED;
    @autoreleasepool {
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!cs) return ZR_IMG_FAILED;
        memset(pixels, 0, len);
        // Straight copy into premultiplied RGBA: the colour space converts, the blend mode keeps transparent pixels at zero.
        CGContextRef cg = CGBitmapContextCreate(pixels, z->width, z->height, 8, (size_t)z->width * 4, cs,
                                                (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(cs);
        if (!cg) return ZR_IMG_FAILED;
        CGContextSetBlendMode(cg, kCGBlendModeCopy);
        CGContextSetInterpolationQuality(cg, kCGInterpolationNone);
        CGContextDrawImage(cg, CGRectMake(0, 0, z->width, z->height), z->image);
        CGContextRelease(cg);
        return ZR_IMG_OK;
    }
}

void zr_img_close(zr_img *handle) {
    if (!handle) return;
    @autoreleasepool {
        ZrImg *z = (ZrImg *)CFBridgingRelease(handle);
        (void)z;
    }
}

int zr_img_encode_png(const uint8_t *rgba, uint32_t width, uint32_t height, const volatile int *cancel, uint8_t **out, size_t *len) {
    if (out) *out = NULL;
    if (len) *len = 0;
    if (!rgba || !out || !len || width == 0 || height == 0 || (uint64_t)width * height > (1ull << 28)) return ZR_IMG_FAILED;
    if (cancel && *cancel) return ZR_IMG_CANCELED;
    @autoreleasepool {
        size_t bytes = (size_t)width * height * 4;
        CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, rgba, bytes, NULL);
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!provider || !cs) {
            if (provider) CGDataProviderRelease(provider);
            if (cs) CGColorSpaceRelease(cs);
            return ZR_IMG_NO_MEMORY;
        }
        // Straight alpha, R G B A byte order: the pixels are the PNG's samples as they are.
        CGImageRef image = CGImageCreate(width, height, 8, 32, (size_t)width * 4, cs, (CGBitmapInfo)kCGImageAlphaLast | kCGBitmapByteOrder32Big, provider, NULL, false,
                                         kCGRenderingIntentDefault);
        CGColorSpaceRelease(cs);
        CGDataProviderRelease(provider);
        if (!image) return ZR_IMG_FAILED;
        NSMutableData *data = [NSMutableData data];
        CGImageDestinationRef dest = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data, CFSTR("public.png"), 1, NULL);
        if (!dest) {
            CGImageRelease(image);
            return ZR_IMG_FAILED;
        }
        CGImageDestinationAddImage(dest, image, NULL);
        bool finished = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        CGImageRelease(image);
        if (!finished || data.length == 0) return ZR_IMG_FAILED;
        if (cancel && *cancel) return ZR_IMG_CANCELED;
        uint8_t *copy = malloc(data.length);
        if (!copy) return ZR_IMG_NO_MEMORY;
        memcpy(copy, data.bytes, data.length);
        *out = copy;
        *len = data.length;
        return ZR_IMG_OK;
    }
}

void zr_img_free(uint8_t *bytes) { free(bytes); }

static dispatch_queue_t encode_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0);
        q = dispatch_queue_create("zrowui.png-encode", attr);
    });
    return q;
}

zr_img_group *zr_img_group_create(void) {
    dispatch_group_t g = dispatch_group_create();
    return g ? (zr_img_group *)CFBridgingRetain(g) : NULL;
}

void zr_img_group_destroy(zr_img_group *group) {
    if (!group) return;
    dispatch_group_t g = (dispatch_group_t)CFBridgingRelease(group);
    (void)g;
}

int zr_img_group_wait(zr_img_group *group, uint32_t timeout_ms) {
    if (!group) return 0;
    dispatch_group_t g = (__bridge dispatch_group_t)group;
    return dispatch_group_wait(g, dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout_ms * NSEC_PER_MSEC)) == 0 ? 0 : -1;
}

int zr_img_encode_png_async(const uint8_t *rgba, uint32_t width, uint32_t height, const volatile int *cancel, zr_img_group *group, zr_img_encode_done done, void *user) {
    if (!rgba || !done) return ZR_IMG_FAILED;
    dispatch_queue_t q = encode_queue();
    if (!q) return ZR_IMG_FAILED;
    dispatch_group_t g = group ? (__bridge dispatch_group_t)group : NULL;
    if (g) dispatch_group_enter(g);
    dispatch_async(q, ^{
        uint8_t *png = NULL;
        size_t n = 0;
        int rc = zr_img_encode_png(rgba, width, height, cancel, &png, &n);
        done(user, rc, png, n);
        if (g) dispatch_group_leave(g);
    });
    return ZR_IMG_OK;
}
