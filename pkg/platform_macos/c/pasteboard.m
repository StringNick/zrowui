// See services.h (pasteboard). Objective-C with ARC; main thread only. Every write carries its bytes up front, so AppKit
// never calls back for lazy data and nothing is pending at quit.
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>

#include <stdatomic.h>
#include "services_internal.h"

@implementation ZSPasteboard
@end

// Test seam: pasteboard operations counted by thread (the clipboard service must never run them on the main thread).
#ifdef ZR_TEST_HOOKS
static _Atomic uint32_t pb_count_main, pb_count_other;
#define ZS_PB_COUNT() atomic_fetch_add(zs_is_main() ? &pb_count_main : &pb_count_other, 1)
#else
#define ZS_PB_COUNT() ((void)0)
#endif

void zs_free(void *p) { free(p); }


// ---------------------------------------------------------------- shared readers (also used by file drops)

NSString *zs_file_url_path(NSString *urlString) {
    if (!urlString || urlString.length == 0 || urlString.length > 8192) return nil;
    NSURL *u = [NSURL URLWithString:urlString];
    if (!u || !u.isFileURL) return nil;
    // A file-reference URL (file:///.file/id=...) names a file by identity: resolve it to the current path, refuse it when it no longer resolves.
    if (u.isFileReferenceURL) {
        u = u.filePathURL;
        if (!u) return nil;
    }
    NSString *host = u.host;
    if (host.length != 0 && ![host isEqualToString:@"localhost"]) return nil;  // a remote host is not a local file
    if (u.user || u.password || u.query || u.fragment || u.port) return nil;
    // %00 would put a NUL in the path and %2F a slash that is not a separator (u.path decodes both): neither names a file reliably.
    NSString *encoded = [NSURLComponents componentsWithURL:u resolvingAgainstBaseURL:NO].percentEncodedPath;
    if (!encoded || [encoded rangeOfString:@"%00" options:NSCaseInsensitiveSearch].location != NSNotFound ||
        [encoded rangeOfString:@"%2F" options:NSCaseInsensitiveSearch].location != NSNotFound) return nil;
    NSString *path = u.path;
    if (!path || ![path hasPrefix:@"/"]) return nil;
    NSData *utf8 = [path dataUsingEncoding:NSUTF8StringEncoding];
    if (!utf8 || utf8.length == 0 || utf8.length > ZS_PATH_MAX_BYTES || memchr(utf8.bytes, 0, utf8.length)) return nil;
    return path;
}

BOOL zs_path_list_append(NSMutableData *out, NSString *path) {
    NSData *utf8 = [path dataUsingEncoding:NSUTF8StringEncoding];
    if (!utf8 || utf8.length == 0 || utf8.length > ZS_PATH_MAX_BYTES) return NO;
    uint32_t n = (uint32_t)utf8.length;
    uint8_t le[4] = {(uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24)};
    [out appendBytes:le length:4];
    [out appendData:utf8];
    return YES;
}

// Mirrors core/path_list.zig: exactly `count` entries, each 1..4096 bytes of UTF-8, absolute, no NUL, no trailing bytes.
NSArray<NSString *> *zs_path_list_parse(const uint8_t *b, size_t len, uint32_t count, uint32_t max_items) {
    if (count == 0 || count > max_items || (!b && len)) return nil;
    NSMutableArray<NSString *> *paths = [NSMutableArray arrayWithCapacity:count];
    size_t at = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (len - at < 4) return nil;
        uint32_t n = (uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
        at += 4;
        if (n == 0 || n > ZS_PATH_MAX_BYTES || n > len - at || b[at] != '/' || memchr(b + at, 0, n)) return nil;
        NSString *p = [[NSString alloc] initWithBytes:b + at length:n encoding:NSUTF8StringEncoding];
        if (!p) return nil;
        [paths addObject:p];
        at += n;
    }
    return at == len ? paths : nil;
}

// A PNG's claimed size straight from its IHDR (no decoder involved): ImageIO reports nothing for a PNG whose data contradicts its header,
// and a claimed size over the cap must be refused as such, not as garbage. NO when the bytes are not a PNG start.
static BOOL png_claimed_size(NSData *d, uint32_t *w, uint32_t *h) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (d.length < 33) return NO;
    const uint8_t *b = d.bytes;
    if (memcmp(b, sig, 8) != 0 || memcmp(b + 12, "IHDR", 4) != 0 || b[8] != 0 || b[9] != 0 || b[10] != 0 || b[11] != 13) return NO;
    *w = (uint32_t)b[16] << 24 | (uint32_t)b[17] << 16 | (uint32_t)b[18] << 8 | b[19];
    *h = (uint32_t)b[20] << 24 | (uint32_t)b[21] << 16 | (uint32_t)b[22] << 8 | b[23];
    return *w != 0 && *h != 0;
}

// Header probe: type and pixel size without decoding. NO when ImageIO cannot read a header.
static BOOL image_header(NSData *d, NSString **type, uint32_t *w, uint32_t *h) {
    CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)d, NULL);
    if (!src) return NO;
    BOOL ok = NO;
    if (CGImageSourceGetCount(src) >= 1) {
        NSDictionary *props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, 0, NULL));
        NSNumber *pw = props[(__bridge NSString *)kCGImagePropertyPixelWidth];
        NSNumber *ph = props[(__bridge NSString *)kCGImagePropertyPixelHeight];
        if ([pw isKindOfClass:NSNumber.class] && [ph isKindOfClass:NSNumber.class] && pw.longLongValue > 0 && ph.longLongValue > 0 &&
            pw.longLongValue <= UINT32_MAX && ph.longLongValue <= UINT32_MAX) {
            *w = (uint32_t)pw.longLongValue;
            *h = (uint32_t)ph.longLongValue;
            *type = (__bridge NSString *)CGImageSourceGetType(src);
            ok = YES;
        }
    }
    CFRelease(src);
    return ok;
}

// A PNG whose first chunk is Apple's CgBI (iOS-optimized, BGRA, raw deflate) is not a PNG any other reader decodes: absent, never a failure.
static BOOL png_is_cgbi(NSData *d) { return d.length >= 16 && memcmp((const uint8_t *)d.bytes + 12, "CgBI", 4) == 0; }

// A TIFF's claimed size straight from IFD 0 (ImageWidth 256, ImageLength 257; SHORT or LONG), no decoder involved. NO for anything that is
// not a classic TIFF with both tags in its first directory (BigTIFF and the rest fall through to the ImageIO header probe).
static BOOL tiff_claimed_size(NSData *d, uint32_t *w, uint32_t *h) {
    const uint8_t *b = d.bytes;
    const size_t n = d.length;
    if (n < 8) return NO;
    BOOL le;
    if (b[0] == 'I' && b[1] == 'I') le = YES;
    else if (b[0] == 'M' && b[1] == 'M') le = NO;
    else return NO;
    uint32_t (^u16)(size_t) = ^uint32_t(size_t o) { return le ? (uint32_t)b[o] | (uint32_t)b[o + 1] << 8 : (uint32_t)b[o] << 8 | b[o + 1]; };
    uint32_t (^u32)(size_t) = ^uint32_t(size_t o) {
        return le ? (uint32_t)b[o] | (uint32_t)b[o + 1] << 8 | (uint32_t)b[o + 2] << 16 | (uint32_t)b[o + 3] << 24
                  : (uint32_t)b[o] << 24 | (uint32_t)b[o + 1] << 16 | (uint32_t)b[o + 2] << 8 | b[o + 3];
    };
    if (u16(2) != 42) return NO;
    uint64_t ifd = u32(4);
    if (ifd + 2 > n) return NO;
    uint32_t entries = u16((size_t)ifd);
    uint64_t got = 0;
    for (uint32_t i = 0; i < entries; i++) {
        uint64_t e = ifd + 2 + (uint64_t)i * 12;
        if (e + 12 > n) return NO;
        uint32_t tag = u16((size_t)e), type = u16((size_t)e + 2);
        if (tag != 256 && tag != 257) continue;
        uint32_t v;
        if (type == 3) v = u16((size_t)e + 8);
        else if (type == 4) v = u32((size_t)e + 8);
        else return NO;
        if (tag == 256) { *w = v; got |= 1; }
        else { *h = v; got |= 2; }
    }
    return got == 3 && *w != 0 && *h != 0;
}

// The cheap main-thread checks of an image candidate: byte cap, format claim, pixel claim from the container header (PNG IHDR, TIFF IFD 0, then the
// ImageIO header probe). Nothing is decoded or converted. OK, ZS_FORMAT_UNAVAILABLE (not an image, CgBI, a different type than claimed) or ZS_LIMIT.
static int image_check(NSData *data, BOOL is_png) {
    if (!data || data.length == 0) return ZS_FORMAT_UNAVAILABLE;
    if (data.length > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
    NSString *type = nil;
    uint32_t w = 0, h = 0;
    if (is_png) {
        if (png_is_cgbi(data)) return ZS_FORMAT_UNAVAILABLE;
        if (png_claimed_size(data, &w, &h) && (uint64_t)w * h > ZS_IMAGE_MAX_PIXELS) return ZS_LIMIT;
    } else if (tiff_claimed_size(data, &w, &h) && (uint64_t)w * h > ZS_IMAGE_MAX_PIXELS) {
        return ZS_LIMIT;
    }
    if (!image_header(data, &type, &w, &h)) return ZS_FORMAT_UNAVAILABLE;  // not an image: as good as absent
    if ((uint64_t)w * h > ZS_IMAGE_MAX_PIXELS) return ZS_LIMIT;
    if (is_png && ![type isEqualToString:@"public.png"]) return ZS_FORMAT_UNAVAILABLE;
    return ZS_OK;
}

// ImageIO decode of the first image + PNG encode. Any thread, no AppKit; this is the expensive step (tens of ms to seconds for a big TIFF).
#ifdef ZR_TEST_HOOKS
static uint32_t result_cap = ZS_MAX_RESULT_BYTES;
void zs_image_test_result_cap(uint32_t cap) { result_cap = cap ? cap : ZS_MAX_RESULT_BYTES; }
#define RESULT_CAP result_cap
#else
#define RESULT_CAP ZS_MAX_RESULT_BYTES
#endif
int zs_image_png_convert(NSData *data, NSData **png) {
    // The result must outlive the pool: it is a strong local declared outside it (storing into *png inside the pool would hand the caller an
    // autoreleased object that the pool frees on exit).
    NSData *result = nil;
    int rc = ZS_FAILED;
    @autoreleasepool {
        CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
        CGImageRef image = NULL;
        if (src) {
            NSDictionary *opts = @{(__bridge NSString *)kCGImageSourceShouldCache : @NO};
            if (CGImageSourceGetCount(src) >= 1) image = CGImageSourceCreateImageAtIndex(src, 0, (__bridge CFDictionaryRef)opts);
            CFRelease(src);
        }
        if (!image) {
            rc = ZS_FORMAT_UNAVAILABLE;
        } else {
            NSMutableData *out = [NSMutableData data];
            CGImageDestinationRef dst = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)out, CFSTR("public.png"), 1, NULL);
            if (dst) {
                CGImageDestinationAddImage(dst, image, NULL);
                if (CGImageDestinationFinalize(dst)) rc = out.length > RESULT_CAP ? ZS_LIMIT : ZS_OK;
                CFRelease(dst);
            }
            CGImageRelease(image);
            if (rc == ZS_OK) result = out;
        }
    }
    if (rc == ZS_OK) *png = result;
    return rc;
}

// Synchronous check + convert, for callers that are not on a hot main-thread path (host tests). Clipboard reads and drops use the async API.
int zs_image_png_from_data(NSData *data, BOOL is_png, NSData **png) {
    int rc = image_check(data, is_png);
    if (rc != ZS_OK) return rc;
    if (is_png) {
        *png = data;
        return ZS_OK;
    }
    return zs_image_png_convert(data, png);
}

// PNG wins over TIFF; a PNG that is over the cap, not a PNG, CgBI or unreadable falls back to the TIFF, and only when there is none its own
// status is returned. dataForType loads the board's whole item data (a promised type is fulfilled by the owner first): that is the one
// unavoidable main-thread cost, bounded here by checking the length right after.
int zs_pasteboard_image_source(id src, NSData **data, BOOL *is_png) {
    NSArray<NSPasteboardType> *types = [src types];
    int first = ZS_FORMAT_UNAVAILABLE;
    if ([types containsObject:NSPasteboardTypePNG]) {
        NSData *d = [src dataForType:NSPasteboardTypePNG];
        int rc = d ? image_check(d, YES) : ZS_FORMAT_UNAVAILABLE;
        if (rc == ZS_OK) {
            *data = d;
            *is_png = YES;
            return ZS_OK;
        }
        first = rc;
    }
    if ([types containsObject:NSPasteboardTypeTIFF]) {
        NSData *d = [src dataForType:NSPasteboardTypeTIFF];
        int rc = d ? image_check(d, NO) : ZS_FORMAT_UNAVAILABLE;
        if (rc == ZS_OK) {
            *data = d;
            *is_png = NO;
            return ZS_OK;
        }
        if (first == ZS_FORMAT_UNAVAILABLE) first = rc;
    }
    return first;
}

// Synchronous convenience (the original signature): converts a TIFF ON THE CALLING THREAD. Not for the clipboard service or file drops.
int zs_pasteboard_image_png(id src, NSData **png) {
    NSData *d = nil;
    BOOL is_png = NO;
    int rc = zs_pasteboard_image_source(src, &d, &is_png);
    if (rc != ZS_OK) return rc;
    if (is_png) {
        *png = d;
        return ZS_OK;
    }
    return zs_image_png_convert(d, png);
}

// ---- asynchronous conversion
static dispatch_group_t image_group(void) {
    static dispatch_group_t g;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ g = dispatch_group_create(); });
    return g;
}
static _Atomic uint32_t image_inflight;

// Main only. `done` runs on the main thread, exactly once, never before this call returns, and only while the services generation is
// the one that began the work; otherwise it is dropped and the result discarded (the block owns the bytes, never a context pointer).
int zs_image_png_async(NSData *data, BOOL is_png, void (^done)(int status, NSData *png)) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    const uint64_t gen = zs_generation();
    if (!gen) return ZS_UNAVAILABLE;
    if (!data || !done) return ZS_INVALID;
    if (atomic_fetch_add(&image_inflight, 1) >= ZS_IMAGE_MAX_INFLIGHT) {
        atomic_fetch_sub(&image_inflight, 1);
        return ZS_BUSY;  // back-pressure (retry later), not a limit of the data
    }
    dispatch_group_t group = image_group();
    dispatch_group_enter(group);
    NSData *owned = [data copy];  // immutable snapshot owned by the block
    void (^finish)(int, NSData *) = [done copy];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        int status;
        NSData *png = nil;
        @autoreleasepool {
            if (is_png) {
                status = ZS_OK;
                png = owned;
            } else {
                status = zs_image_png_convert(owned, &png);
            }
        }
        atomic_fetch_sub(&image_inflight, 1);
        zs_perform_main(^{
            if (zs_generation() == gen) finish(status, status == ZS_OK ? png : nil);
        });
        dispatch_group_leave(group);  // after the post: past this point the background work touches nothing
    });
    return ZS_OK;
}

void zs_image_png_drain(void) { dispatch_group_wait(image_group(), DISPATCH_TIME_FOREVER); }

int zs_image_png_begin(const uint8_t *bytes, uint32_t len, uint32_t is_png, uint64_t token, zs_image_done done, void *user) {
    if (!done || (!bytes && len)) return ZS_INVALID;
    NSData *d = [NSData dataWithBytes:bytes ? (const void *)bytes : (const void *)"" length:len];
    return zs_image_png_async(d, is_png != 0, ^(int status, NSData *png) { done(user, token, status, png.bytes, (uint32_t)png.length); });
}

// A written image must be a PNG ImageIO can read, within the pixel cap.
static int check_png_for_write(zs_span data) {
    NSData *d = [NSData dataWithBytesNoCopy:(void *)data.ptr length:data.len freeWhenDone:NO];
    NSString *type = nil;
    uint32_t w, h;
    if (png_is_cgbi(d)) return ZS_INVALID;
    if (png_claimed_size(d, &w, &h) && (uint64_t)w * h > ZS_IMAGE_MAX_PIXELS) return ZS_LIMIT;
    if (!image_header(d, &type, &w, &h) || ![type isEqualToString:@"public.png"]) return ZS_INVALID;
    return (uint64_t)w * h > ZS_IMAGE_MAX_PIXELS ? ZS_LIMIT : ZS_OK;
}


static NSPasteboardType standard_type(uint32_t kind) {
    switch (kind) {
    case ZS_REP_TEXT: return NSPasteboardTypeString;
    case ZS_REP_HTML: return NSPasteboardTypeHTML;
    case ZS_REP_RTF: return NSPasteboardTypeRTF;
    case ZS_REP_IMAGE: return NSPasteboardTypePNG;
    case ZS_REP_FILE_URLS: return NSPasteboardTypeFileURL;
    default: return nil;
    }
}

// A custom UTI: printable ASCII without spaces, 1..255 bytes, and not one of the types the standard kinds own.
static NSString *custom_type(zs_span uti) {
    if (uti.len == 0 || uti.len > 255 || !uti.ptr) return nil;
    const uint8_t *b = uti.ptr;
    for (uint32_t i = 0; i < uti.len; i++)
        if (b[i] <= 0x20 || b[i] >= 0x7f) return nil;
    NSString *s = zs_string(uti);
    if (!s) return nil;
    for (uint32_t k = ZS_REP_TEXT; k <= ZS_REP_FILE_URLS; k++)
        if ([s isEqualToString:standard_type(k)]) return nil;
    if ([s isEqualToString:NSPasteboardTypeTIFF]) return nil;
    return s;
}

int zs_pb_open(uint32_t kind, zs_span name, zs_pb **out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out) return ZS_INVALID;
    NSPasteboard *board = nil;
    BOOL unique = NO;
    switch (kind) {
    case ZS_PB_GENERAL: board = [NSPasteboard generalPasteboard]; break;
    case ZS_PB_NAMED: {
        NSString *n = zs_string(name);
        if (!n || n.length == 0 || name.len > 255) return ZS_INVALID;
        board = [NSPasteboard pasteboardWithName:n];
        break;
    }
    case ZS_PB_UNIQUE: board = [NSPasteboard pasteboardWithUniqueName]; unique = YES; break;
    default: return ZS_INVALID;
    }
    if (!board) return ZS_FAILED;
    ZSPasteboard *h = [ZSPasteboard new];
    h.board = board;
    h.unique = unique;
    *out = (zs_pb *)CFBridgingRetain(h);
    return ZS_OK;
}

static ZSPasteboard *handle(zs_pb *pb) { return pb ? (__bridge ZSPasteboard *)pb : nil; }

void zs_pb_close(zs_pb *pb) {
    if (!pb || !zs_is_main()) return;
    ZSPasteboard *h = CFBridgingRelease(pb);
    if (h.unique) [h.board releaseGlobally];
}

// Thread-agnostic body (the serial pasteboard queue runs it; the public entry below is the main-thread one).
static int pb_change_count_impl(zs_pb *pb, int64_t *out_change) {
    ZS_PB_COUNT();
    ZSPasteboard *h = handle(pb);
    if (!h || !out_change) return ZS_INVALID;
    *out_change = (int64_t)h.board.changeCount;
    return ZS_OK;
}
int zs_pb_change_count(zs_pb *pb, int64_t *out_change) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    return pb_change_count_impl(pb, out_change);
}

int zs_pb_name(zs_pb *pb, char *buf, uint32_t cap, uint32_t *out_len) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSPasteboard *h = handle(pb);
    if (!h || !out_len || (!buf && cap)) return ZS_INVALID;
    const char *s = h.board.name.UTF8String;
    size_t n = strlen(s);
    *out_len = (uint32_t)n;
    if (cap) {
        size_t c = n < cap - 1 ? n : cap - 1;
        memcpy(buf, s, c);
        buf[c] = 0;
    }
    return ZS_OK;
}

static int check_condition(ZSPasteboard *h, int64_t expect) {
    if (expect >= 0 && (int64_t)h.board.changeCount != expect) return ZS_CHANGED;
    return ZS_OK;
}

int zs_pb_clear(zs_pb *pb, int64_t expect_change, int64_t *out_change) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSPasteboard *h = handle(pb);
    if (!h || !out_change) return ZS_INVALID;
    int rc = check_condition(h, expect_change);
    if (rc) return rc;
    [h.board clearContents];
    *out_change = (int64_t)h.board.changeCount;
    return ZS_OK;
}

// The nspasteboard.org markers of a ZS_PB_WRITE_CONCEALED write (the convention password managers and clipboard managers share):
// concealed = the contents are a secret, transient = do not keep them in a history. Only their presence matters; the data is empty.
static NSString *const zs_pb_concealed_type = @"org.nspasteboard.ConcealedType";
static NSString *const zs_pb_transient_type = @"org.nspasteboard.TransientType";

// Thread-agnostic body (the serial pasteboard queue runs it; the public entry below is the main-thread one).
static int pb_write_impl(zs_pb *pb, const zs_rep *reps, uint32_t count, int64_t expect_change, uint32_t flags, int64_t *out_change) {
    ZS_PB_COUNT();
    ZSPasteboard *h = handle(pb);
    if (!h || !out_change || !reps || count == 0 || (flags & ~(uint32_t)ZS_PB_WRITE_CONCEALED)) return ZS_INVALID;
    if (count > ZS_PB_MAX_REPS) return ZS_LIMIT;
    // Validate everything and build the items before touching the board: a refused write changes nothing.
    uint64_t total = 0;
    uint32_t seen_kinds = 0;
    NSMutableSet<NSString *> *types = [NSMutableSet set];
    NSPasteboardItem *main_item = nil;
    NSMutableArray<NSPasteboardItem *> *items = [NSMutableArray array];
    NSMutableArray<NSPasteboardItem *> *files = [NSMutableArray array];
    for (uint32_t i = 0; i < count; i++) {
        const zs_rep *r = &reps[i];
        if (r->reserved != 0 || r->kind < ZS_REP_TEXT || r->kind > ZS_REP_CUSTOM || !zs_span_valid(r->data)) return ZS_INVALID;
        total += r->data.len;
        if (total > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
        if (r->kind != ZS_REP_CUSTOM) {
            if (seen_kinds & (1u << r->kind) || r->uti.len != 0) return ZS_INVALID;
            seen_kinds |= 1u << r->kind;
        }
        NSString *type = r->kind == ZS_REP_CUSTOM ? custom_type(r->uti) : standard_type(r->kind);
        if (!type || [types containsObject:type]) return ZS_INVALID;
        [types addObject:type];
        if (r->kind == ZS_REP_FILE_URLS) {
            // {u32 count}{length-prefixed absolute paths}: any path may hold a newline (core/path_list.zig).
            if (r->data.len < 4) return ZS_INVALID;
            const uint8_t *fb = r->data.ptr;
            uint32_t n = (uint32_t)fb[0] | (uint32_t)fb[1] << 8 | (uint32_t)fb[2] << 16 | (uint32_t)fb[3] << 24;
            if (n > ZS_PB_MAX_FILES) return ZS_LIMIT;
            NSArray<NSString *> *paths = zs_path_list_parse(fb + 4, r->data.len - 4, n, ZS_PB_MAX_FILES);
            if (!paths) return ZS_INVALID;
            for (NSString *path in paths) {
                // Built from the caller's bytes: fileURLWithPath: would normalize Unicode (NFD) and the path must come back as it went in.
                NSString *enc = [path stringByAddingPercentEncodingWithAllowedCharacters:NSCharacterSet.URLPathAllowedCharacterSet];
                NSPasteboardItem *item = [NSPasteboardItem new];
                if (!enc || ![item setString:[@"file://" stringByAppendingString:enc] forType:NSPasteboardTypeFileURL]) return ZS_INVALID;
                [files addObject:item];
            }
            continue;
        }
        if (r->kind == ZS_REP_TEXT || r->kind == ZS_REP_HTML) {
            if (!zs_string(r->data)) return ZS_INVALID;  // not UTF-8
        }
        if (r->kind == ZS_REP_IMAGE) {
            int irc = check_png_for_write(r->data);
            if (irc != ZS_OK) return irc;
        }
        if (!main_item) {
            main_item = [NSPasteboardItem new];
            [items addObject:main_item];
        }
        NSData *data = r->data.len ? [NSData dataWithBytes:r->data.ptr length:r->data.len] : [NSData data];
        if (![main_item setData:data forType:type]) return ZS_FAILED;
    }
    [items addObjectsFromArray:files];
    if (flags & ZS_PB_WRITE_CONCEALED) {
        // On every item (the main one and each file URL's), so a reader of any item, or of the board's types, sees them.
        if ([types containsObject:zs_pb_concealed_type] || [types containsObject:zs_pb_transient_type]) return ZS_INVALID;  // a custom rep took the name
        for (NSPasteboardItem *item in items)
            if (![item setData:[NSData data] forType:zs_pb_concealed_type] || ![item setData:[NSData data] forType:zs_pb_transient_type]) return ZS_FAILED;
    }
    int rc = check_condition(h, expect_change);
    if (rc) return rc;
    // The condition above and this clear are not atomic (see services.h). If the platform then refuses the items the board
    // stays empty: report that distinctly rather than pretend nothing happened.
    [h.board clearContents];
    *out_change = (int64_t)h.board.changeCount;
    if (![h.board writeObjects:items]) return ZS_CLEARED;
    *out_change = (int64_t)h.board.changeCount;
    return ZS_OK;
}
int zs_pb_write(zs_pb *pb, const zs_rep *reps, uint32_t count, int64_t expect_change, int64_t *out_change) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    return pb_write_impl(pb, reps, count, expect_change, 0, out_change);
}

static BOOL has_type(NSPasteboard *board, NSPasteboardType type) { return [board.types containsObject:type]; }

// Reads one representation. Returns ZS_OK with *data set, ZS_FORMAT_UNAVAILABLE, ZS_LIMIT or ZS_FAILED.
static int read_rep(NSPasteboard *board, const zs_rep *r, NSData **data) {
    switch (r->kind) {
    case ZS_REP_TEXT: {
        if (!has_type(board, NSPasteboardTypeString)) return ZS_FORMAT_UNAVAILABLE;
        NSString *s = [board stringForType:NSPasteboardTypeString];  // decodes legacy/UTF-16 text too
        if (!s) return ZS_FORMAT_UNAVAILABLE;
        *data = [s dataUsingEncoding:NSUTF8StringEncoding];
        return *data ? ZS_OK : ZS_FAILED;
    }
    case ZS_REP_HTML: {
        if (!has_type(board, NSPasteboardTypeHTML)) return ZS_FORMAT_UNAVAILABLE;
        *data = [board dataForType:NSPasteboardTypeHTML];
        // The contract returns UTF-8 html: bytes that are not (e.g. a legacy encoding) are as good as absent.
        if (*data && ![[NSString alloc] initWithData:*data encoding:NSUTF8StringEncoding]) return ZS_FORMAT_UNAVAILABLE;
        return *data ? ZS_OK : ZS_FORMAT_UNAVAILABLE;
    }
    case ZS_REP_RTF:
    case ZS_REP_CUSTOM: {
        NSPasteboardType type = r->kind == ZS_REP_CUSTOM ? custom_type(r->uti) : standard_type(r->kind);
        if (!type) return ZS_INVALID;
        if (!has_type(board, type)) return ZS_FORMAT_UNAVAILABLE;
        *data = [board dataForType:type];
        return *data ? ZS_OK : ZS_FORMAT_UNAVAILABLE;
    }
    case ZS_REP_IMAGE: {
        // Main-thread part only: the bytes and the cheap header checks. A TIFF comes back as ZS_PENDING for the async converter.
        BOOL is_png = NO;
        int rc = zs_pasteboard_image_source(board, data, &is_png);
        return rc == ZS_OK && !is_png ? ZS_PENDING : rc;
    }
    case ZS_REP_FILE_URLS: {
        // Item by item: every item that carries a file URL must carry a local absolute one, else the representation is absent.
        NSMutableData *list = [NSMutableData dataWithLength:4];
        uint32_t count = 0;
        for (NSPasteboardItem *item in board.pasteboardItems) {
            if (![item.types containsObject:NSPasteboardTypeFileURL]) continue;
            NSString *path = zs_file_url_path([item stringForType:NSPasteboardTypeFileURL]);
            if (!path) return ZS_FORMAT_UNAVAILABLE;
            if (count == ZS_PB_MAX_FILES) return ZS_LIMIT;
            if (!zs_path_list_append(list, path)) return ZS_FORMAT_UNAVAILABLE;
            if (list.length > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
            count++;
        }
        if (count == 0) return ZS_FORMAT_UNAVAILABLE;
        uint8_t *lb = list.mutableBytes;
        lb[0] = (uint8_t)count;
        lb[1] = (uint8_t)(count >> 8);
        lb[2] = (uint8_t)(count >> 16);
        lb[3] = (uint8_t)(count >> 24);
        *data = list;
        return ZS_OK;
    }
    default: return ZS_INVALID;
    }
}

// Thread-agnostic body (the serial pasteboard queue runs it; the public entry below is the main-thread one).
static int pb_read_impl(zs_pb *pb, const zs_rep *order, uint32_t count, uint32_t *out_index, uint8_t **out_data, uint32_t *out_len, int64_t *out_change) {
    ZS_PB_COUNT();
    ZSPasteboard *h = handle(pb);
    if (!h || !order || count == 0 || !out_index || !out_data || !out_len || !out_change) return ZS_INVALID;
    if (count > ZS_PB_MAX_REPS) return ZS_LIMIT;
    for (uint32_t i = 0; i < count; i++)
        if (order[i].kind < ZS_REP_TEXT || order[i].kind > ZS_REP_CUSTOM) return ZS_INVALID;
    NSPasteboard *board = h.board;
    NSInteger change = board.changeCount;
    for (uint32_t i = 0; i < count; i++) {
        NSData *data = nil;
        int rc = read_rep(board, &order[i], &data);
        if (rc == ZS_FORMAT_UNAVAILABLE) continue;
        if (rc != ZS_OK && rc != ZS_PENDING) return rc;
        if (data.length > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
        if (board.changeCount != change) return ZS_CHANGED;
        uint8_t *copy = malloc(data.length ? data.length : 1);
        if (!copy) return ZS_FAILED;
        memcpy(copy, data.bytes, data.length);
        *out_index = i;
        *out_data = copy;
        *out_len = (uint32_t)data.length;
        *out_change = (int64_t)change;
        return rc;  // ZS_OK, or ZS_PENDING: the bytes are a TIFF for zs_image_png_begin
    }
    return board.changeCount != change ? ZS_CHANGED : ZS_FORMAT_UNAVAILABLE;
}
int zs_pb_read(zs_pb *pb, const zs_rep *order, uint32_t count, uint32_t *out_index, uint8_t **out_data, uint32_t *out_len, int64_t *out_change) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    return pb_read_impl(pb, order, count, out_index, out_data, out_len, out_change);
}

// A type the board holds that is a custom one: not a standard kind's (nor TIFF, concealed markers, or AppKit-synthesized legacy/dynamic UTIs),
// and a valid custom name (printable ASCII, 1..255).
static BOOL is_custom_listed(NSString *t) {
    if ([t isEqualToString:zs_pb_concealed_type] || [t isEqualToString:zs_pb_transient_type]) return NO;
    if ([t hasPrefix:@"dyn."] || [t hasSuffix:@"PboardType"]) return NO;
    if ([t hasPrefix:@"com.apple.pasteboard."] || [t hasPrefix:@"com.apple.cocoa.pasteboard."]) return NO;
    if ([t isEqualToString:@"com.apple.NSFilePromiseItemMetaData"]) return NO;
    if ([t isEqualToString:@"public.utf16-external-plain-text"] || [t isEqualToString:@"public.utf16-plain-text"] ||
        [t isEqualToString:@"public.url-name"]) return NO;
    NSData *d = [t dataUsingEncoding:NSASCIIStringEncoding];
    if (!d) return NO;
    return custom_type((zs_span){d.bytes, (uint32_t)d.length}) != nil;
}

// Thread-agnostic body (the serial pasteboard queue runs it; the public entry below is the main-thread one). With `custom_list` non-nil the
// custom types are appended to it as `{u32 count}{u32 len, bytes}...` (at most ZS_PB_TYPES_MAX_CUSTOM; the custom bit is set whenever one
// exists).
#define ZS_PB_TYPES_MAX_CUSTOM 64u
static void put_u32(NSMutableData *d, uint32_t v) {
    uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    [d appendBytes:b length:4];
}
static int pb_types_list_impl(zs_pb *pb, uint32_t *out_mask, int64_t *out_change, NSMutableData *custom_list) {
    ZS_PB_COUNT();
    ZSPasteboard *h = handle(pb);
    if (!h || !out_mask || !out_change) return ZS_INVALID;
    NSPasteboard *board = h.board;
    NSInteger change = board.changeCount;
    uint32_t mask = 0;
    NSArray<NSPasteboardType> *types = board.types ?: @[];
    if ([types containsObject:NSPasteboardTypeString]) mask |= 1u << ZS_REP_TEXT;
    if ([types containsObject:NSPasteboardTypeHTML]) mask |= 1u << ZS_REP_HTML;
    if ([types containsObject:NSPasteboardTypeRTF]) mask |= 1u << ZS_REP_RTF;
    if ([types containsObject:NSPasteboardTypePNG] || [types containsObject:NSPasteboardTypeTIFF]) mask |= 1u << ZS_REP_IMAGE;
    for (NSPasteboardItem *item in board.pasteboardItems)
        if ([item.types containsObject:NSPasteboardTypeFileURL]) {
            mask |= 1u << ZS_REP_FILE_URLS;
            break;
        }
    uint32_t listed = 0;
    NSMutableData *body = [NSMutableData data];
    for (NSPasteboardType t in types) {
        if (!is_custom_listed(t)) continue;
        mask |= 1u << ZS_REP_CUSTOM;
        if (!custom_list || listed == ZS_PB_TYPES_MAX_CUSTOM) continue;
        NSData *d = [t dataUsingEncoding:NSASCIIStringEncoding];
        put_u32(body, (uint32_t)d.length);
        [body appendData:d];
        listed++;
    }
    if (custom_list && listed) {
        put_u32(custom_list, listed);
        [custom_list appendData:body];
    }
    *out_mask = mask;
    *out_change = (int64_t)change;
    return ZS_OK;
}
static int pb_types_impl(zs_pb *pb, uint32_t *out_mask, int64_t *out_change) { return pb_types_list_impl(pb, out_mask, out_change, nil); }

// Every representation of `reps` the board holds, under one changeCount, packed as `read_all` items (core/platform_wire.zig `ItemRecord`):
// `{u32 kind, u32 type_len, u32 data_len, u32 0}` type data. A TIFF-only image is converted here (the caller is the serial queue, never the
// main thread); one that cannot be converted is left out. ZS_LIMIT when the items exceed ZS_MAX_RESULT_BYTES, ZS_CHANGED when the board
// changed while reading. *out_count = items, *out_data malloc'd.
static int pb_read_all_impl(zs_pb *pb, const zs_rep *reps, uint32_t count, uint32_t *out_count, uint8_t **out_data, uint32_t *out_len, int64_t *out_change) {
    ZS_PB_COUNT();
    ZSPasteboard *h = handle(pb);
    if (!h || !reps || count == 0 || !out_count || !out_data || !out_len || !out_change) return ZS_INVALID;
    if (count > ZS_PB_MAX_REPS) return ZS_LIMIT;
    NSPasteboard *board = h.board;
    NSInteger change = board.changeCount;
    NSMutableData *out = [NSMutableData data];
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++) {
        const zs_rep *r = &reps[i];
        if (r->kind < ZS_REP_TEXT || r->kind > ZS_REP_CUSTOM) return ZS_INVALID;
        NSData *data = nil;
        int rc = read_rep(board, r, &data);
        if (rc == ZS_FORMAT_UNAVAILABLE) continue;
        if (rc == ZS_PENDING) {
            NSData *png = nil;
            if (zs_image_png_convert(data, &png) != ZS_OK) continue;  // an undecodable TIFF: the image is absent, the rest still reads
            data = png;
        } else if (rc != ZS_OK) {
            return rc;
        }
        uint32_t tl = r->kind == ZS_REP_CUSTOM ? r->uti.len : 0;
        if ((uint64_t)out.length + 16 + tl + data.length > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
        put_u32(out, r->kind);
        put_u32(out, tl);
        put_u32(out, (uint32_t)data.length);
        put_u32(out, 0);
        if (tl) [out appendBytes:r->uti.ptr length:tl];
        [out appendData:data];
        n++;
    }
    if (board.changeCount != change) return ZS_CHANGED;
    uint8_t *copy = malloc(out.length ? out.length : 1);
    if (!copy) return ZS_FAILED;
    memcpy(copy, out.bytes, out.length);
    *out_count = n;
    *out_data = copy;
    *out_len = (uint32_t)out.length;
    *out_change = (int64_t)change;
    return ZS_OK;
}
int zs_pb_types(zs_pb *pb, uint32_t *out_mask, int64_t *out_change) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    return pb_types_impl(pb, out_mask, out_change);
}

// ---------------------------------------------------------------- the clipboard service's serial pasteboard queue
static dispatch_queue_t pb_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("zrowui.pasteboard", DISPATCH_QUEUE_SERIAL); });
    return q;
}
static dispatch_group_t pb_group(void) {
    static dispatch_group_t g;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ g = dispatch_group_create(); });
    return g;
}
static _Atomic uint32_t pb_inflight;
uint32_t zs_pb_outstanding(void) { return atomic_load(&pb_inflight); }

#ifdef ZR_TEST_HOOKS
static _Atomic int pb_stall_on;
static dispatch_semaphore_t pb_stall_sem;
void zs_pb_test_counts(uint32_t *main_calls, uint32_t *queue_calls, int reset) {
    if (main_calls) *main_calls = atomic_load(&pb_count_main);
    if (queue_calls) *queue_calls = atomic_load(&pb_count_other);
    if (reset) {
        atomic_store(&pb_count_main, 0);
        atomic_store(&pb_count_other, 0);
    }
}
void zs_pb_test_stall(int on) {
    if (on) pb_stall_sem = dispatch_semaphore_create(0);
    atomic_store(&pb_stall_on, on);
}
void zs_pb_test_release(void) {
    atomic_store(&pb_stall_on, 0);
    if (pb_stall_sem)
        for (uint32_t i = 0; i < ZS_PB_MAX_INFLIGHT; i++) dispatch_semaphore_signal(pb_stall_sem);
}
int zs_pb_test_item_count_with_type(zs_pb *pb, zs_span uti) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSPasteboard *h = handle(pb);
    NSString *type = zs_string(uti);
    if (!h || !type) return ZS_INVALID;
    int n = 0;
    for (NSPasteboardItem *item in h.board.pasteboardItems)
        if ([item.types containsObject:type]) n++;
    return n;
}
#endif

int zs_pb_drain(uint32_t timeout_ms) {
    return dispatch_group_wait(pb_group(), dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout_ms * NSEC_PER_MSEC)) == 0 ? ZS_OK : ZS_TIMEOUT;
}

// The result and the malloc'd read bytes live in the posted block: freed with it when the generation changed or the block never runs.
@interface ZSPbOutcome : NSObject {
  @public
    zs_pb_result r;
}
@end
@implementation ZSPbOutcome
- (void)dealloc { free((void *)r.data); }
@end

int zs_pb_submit(zs_pb *pb, uint32_t op, const zs_rep *reps, uint32_t count, int64_t expect_change, uint32_t write_flags, uint64_t token, zs_pb_done done, void *user) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    const uint64_t gen = zs_generation();
    if (!gen) return ZS_UNAVAILABLE;
    ZSPasteboard *h = handle(pb);
    if (!h || !done || op < ZS_PB_OP_READ || op > ZS_PB_OP_READ_ALL) return ZS_INVALID;
    if ((op == ZS_PB_OP_READ || op == ZS_PB_OP_WRITE || op == ZS_PB_OP_READ_ALL) && (!reps || count == 0)) return ZS_INVALID;
    if (write_flags & ~(uint32_t)ZS_PB_WRITE_CONCEALED || (write_flags && op != ZS_PB_OP_WRITE)) return ZS_INVALID;
    if (count > ZS_PB_MAX_REPS) return ZS_LIMIT;
    // Snapshot the representations: the job owns every byte it uses (the NSData objects are retained by the block through `snap`).
    NSMutableArray<NSData *> *snap = [NSMutableArray arrayWithCapacity:count * 2];
    NSMutableData *table = [NSMutableData dataWithLength:(count ? count : 1) * sizeof(zs_rep)];
    zs_rep *copy = table.mutableBytes;
    uint64_t total = 0;
    for (uint32_t i = 0; i < count; i++) {
        total += reps[i].data.len;
        if (total > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
        if ((reps[i].uti.len && !reps[i].uti.ptr) || (reps[i].data.len && !reps[i].data.ptr)) return ZS_INVALID;
        NSData *u = [NSData dataWithBytes:reps[i].uti.len ? (const void *)reps[i].uti.ptr : (const void *)"" length:reps[i].uti.len];
        NSData *d = [NSData dataWithBytes:reps[i].data.len ? (const void *)reps[i].data.ptr : (const void *)"" length:reps[i].data.len];
        [snap addObject:u];
        [snap addObject:d];
        copy[i].kind = reps[i].kind;
        copy[i].reserved = reps[i].reserved;
        copy[i].uti = (zs_span){u.bytes, (uint32_t)u.length};
        copy[i].data = (zs_span){d.bytes, (uint32_t)d.length};
    }
    if (atomic_fetch_add(&pb_inflight, 1) >= ZS_PB_MAX_INFLIGHT) {
        atomic_fetch_sub(&pb_inflight, 1);
        return ZS_BUSY;
    }
    dispatch_group_t group = pb_group();
    dispatch_group_enter(group);
    ZSPbOutcome *out = [ZSPbOutcome new];
    zs_pb *board = (zs_pb *)CFBridgingRetain(h);  // the job's own reference: zs_pb_close and a stuck job are independent
    dispatch_async(pb_queue(), ^{
        @autoreleasepool {
#ifdef ZR_TEST_HOOKS
            if (atomic_load(&pb_stall_on)) dispatch_semaphore_wait(pb_stall_sem, DISPATCH_TIME_FOREVER);
#endif
            const zs_rep *rs = copy;  // table (and snap) are retained by this block
            zs_pb_result *r = &out->r;
            switch (op) {
            case ZS_PB_OP_READ: {
                uint8_t *data = NULL;
                for (uint32_t attempt = 0;; attempt++) {
                    r->status = pb_read_impl(board, rs, count, &r->index, &data, &r->len, &r->change);
                    if (r->status == ZS_CHANGED && attempt + 1 < 3) continue;  // another process wrote while we read
                    break;
                }
                r->data = data;
                break;
            }
            case ZS_PB_OP_WRITE:
                r->status = pb_write_impl(board, rs, count, expect_change, write_flags, &r->change);
                if (r->status == ZS_OK) {
                    r->value = 1;
                } else if (r->status == ZS_CHANGED) {
                    // The condition failed and the board is untouched: an answer, not an error. Report where the board is now.
                    r->value = 0;
                    r->status = pb_change_count_impl(board, &r->change);
                }
                break;
            case ZS_PB_OP_TYPES: {
                NSMutableData *list = [NSMutableData data];
                r->status = pb_types_list_impl(board, &r->value, &r->change, list);
                if (r->status == ZS_OK && list.length) {
                    uint8_t *copy = malloc(list.length);
                    if (!copy) {
                        r->status = ZS_FAILED;
                        break;
                    }
                    memcpy(copy, list.bytes, list.length);
                    r->data = copy;
                    r->len = (uint32_t)list.length;
                }
                break;
            }
            case ZS_PB_OP_READ_ALL: {
                uint8_t *data = NULL;
                for (uint32_t attempt = 0;; attempt++) {
                    r->status = pb_read_all_impl(board, rs, count, &r->value, &data, &r->len, &r->change);
                    if (r->status == ZS_CHANGED && attempt + 1 < 3) continue;
                    break;
                }
                r->data = data;
                break;
            }
            default: r->status = pb_change_count_impl(board, &r->change); break;
            }
            (void)snap;
            (void)table;
        }
        CFRelease(board);
        zs_perform_main(^{
            if (zs_generation() == gen) done(user, token, &out->r);
        });
        atomic_fetch_sub(&pb_inflight, 1);
        dispatch_group_leave(group);  // after the post: past this point the job touches nothing
    });
    return ZS_OK;
}

#ifdef ZR_TEST_HOOKS
// TEST ONLY. Replaces the board's contents with one TIFF item of a w x h RGBA picture (no foreign writer is available to the tests).
int zs_pb_test_put_tiff(zs_pb *pb, uint32_t w, uint32_t h) {
    ZSPasteboard *hd = handle(pb);
    if (!hd) return ZS_INVALID;
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:4
                                                                      hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    NSData *tiff = [rep TIFFRepresentationUsingCompression:NSTIFFCompressionNone factor:0];
    if (!tiff) return ZS_FAILED;
    [hd.board clearContents];
    return [hd.board setData:tiff forType:NSPasteboardTypeTIFF] ? ZS_OK : ZS_FAILED;
}
#endif
