#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#include <math.h>
#include "scalar_metric.h"

#define ZR_SCALAR_METRIC_LIMIT 4096

// Shaped runs are traversed in order; a predecessor remains live across runs.
static int pen_width(const float *x, float *advance, uint32_t count, float *width) {
    float pen = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (!isfinite(x[i]) || !isfinite(advance[i])) return 0;
        if (i) {
            float gap = x[i] - pen;
            if (!isfinite(gap)) return 0;
            if (gap > 1e-3f) {
                advance[i - 1] += gap;
                pen += gap;
                if (!isfinite(advance[i - 1]) || !isfinite(pen)) return 0;
            }
        } else {
            pen = x[i];
        }
        pen += advance[i];
        if (!isfinite(pen)) return 0;
    }
    float sum = 0;
    for (uint32_t i = 0; i < count; i++) {
        sum += advance[i];
        if (!isfinite(sum)) return 0;
    }
    *width = fmaxf(sum, 0);
    return 1;
}

typedef struct {
    CTParagraphStyleRef paragraph;
    CTTypesetterRef typesetter;
    CTLineRef line;
} metric_refs;

static int measure(const uint8_t *bytes, uint32_t length, float *width, float *height, float wrap, int *one_line, metric_refs *refs) {
    if (![NSThread isMainThread]) return 2;
    NSString *text = [[NSString alloc] initWithBytes:bytes length:length encoding:NSASCIIStringEncoding];
    NSFont *base = [NSFont systemFontOfSize:14 weight:NSFontWeightRegular];
    if (!text || !base) return 2;
    int8_t direction = kCTWritingDirectionLeftToRight;
    CTParagraphStyleSetting setting = {kCTParagraphStyleSpecifierBaseWritingDirection, sizeof(direction), &direction};
    refs->paragraph = CTParagraphStyleCreate(&setting, 1);
    if (!refs->paragraph) return 2;
    NSDictionary *attrs = @{(__bridge NSString *)kCTFontAttributeName: base,
                            (__bridge NSString *)kCTParagraphStyleAttributeName: (__bridge id)refs->paragraph};
    NSAttributedString *attributed = [[NSAttributedString alloc] initWithString:text attributes:attrs];
    if (!attributed) return 2;
    refs->typesetter = CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)attributed);
    if (!refs->typesetter) return 2;
    if (one_line) {
        CFIndex count = CTTypesetterSuggestLineBreak(refs->typesetter, 0, (double)wrap + 1.0 / 1024);
        if (count < 1) count = 1;
        *one_line = count >= (CFIndex)length;
    }
    refs->line = CTTypesetterCreateLine(refs->typesetter, CFRangeMake(0, length));
    if (!refs->line) return 2;
    CTLineRef line = refs->line;
    int ok = 1;
    CFRange range = CTLineGetStringRange(line);
    if (range.location != 0 || range.length != length) ok = 0;
    CTFontRef baseFont = (__bridge CTFontRef)base;
    float ascent = (float)CTFontGetAscent(baseFont), descent = (float)CTFontGetDescent(baseFont);
    float leading = (float)CTFontGetLeading(baseFont);
    if (!isfinite(ascent) || !isfinite(descent) || !isfinite(leading) || ascent <= 0) ok = 0;
    float baseHeight = (ascent + descent) + fmaxf(leading, 0);
    float xs[ZR_SCALAR_METRIC_LIMIT], advances[ZR_SCALAR_METRIC_LIMIT];
    uint32_t used = 0;
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    if (!runs) ok = 0;
    for (CFIndex i = 0; ok && i < CFArrayGetCount(runs); i++) {
        CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, i);
        if (!run || (CTRunGetStatus(run) & kCTRunStatusRightToLeft)) { ok = 0; break; }
        CFDictionaryRef runAttrs = CTRunGetAttributes(run);
        CTFontRef font = runAttrs ? CFDictionaryGetValue(runAttrs, kCTFontAttributeName) : NULL;
        if (!font) { ok = 0; break; }
        float a = (float)CTFontGetAscent(font), d = (float)CTFontGetDescent(font);
        if (!isfinite(a) || !isfinite(d)) { ok = 0; break; }
        ascent = fmaxf(ascent, a);
        descent = fmaxf(descent, d);
        CFIndex count = CTRunGetGlyphCount(run);
        if (count < 0 || (uint64_t)count > ZR_SCALAR_METRIC_LIMIT - used) { ok = 0; break; }
        for (CFIndex j = 0; j < count; j++) {
            CGPoint pos;
            CGSize adv;
            CTRunGetPositions(run, CFRangeMake(j, 1), &pos);
            CTRunGetAdvances(run, CFRangeMake(j, 1), &adv);
            if (!isfinite(pos.x) || !isfinite(pos.y) || !isfinite(adv.width) || !isfinite(adv.height)) { ok = 0; break; }
            xs[used] = (float)pos.x;
            advances[used++] = (float)adv.width;
        }
    }
    float w = 0, h = fmaxf(baseHeight, ascent + descent);
    if (!used || !isfinite(baseHeight) || !isfinite(h) || !pen_width(xs, advances, used, &w)) ok = 0;
    if (!ok) return 2;
    *width = w;
    *height = h;
    return 0;
}

static int run_metric(const uint8_t *bytes, uint32_t length, float *width, float *height, float wrap, int *one_line) {
    if (!bytes || !length || length > ZR_SCALAR_METRIC_LIMIT) return 1;
    for (uint32_t i = 0; i < length; i++) {
        if (bytes[i] != '\t' && (bytes[i] < 32 || bytes[i] > 126)) return 1;
    }
    metric_refs refs = {0};
    float w = 0, h = 0;
    int result = 0, status = 2;
    @try {
        @autoreleasepool {
            @try {
                @try {
                    status = measure(bytes, length, &w, &h, wrap, one_line ? &result : NULL, &refs);
                } @finally {
                    if (refs.line) CFRelease(refs.line);
                    if (refs.typesetter) CFRelease(refs.typesetter);
                    if (refs.paragraph) CFRelease(refs.paragraph);
                }
            } @catch (id exception) {
                (void)exception;
                status = 2;
            }
        }
    } @catch (id exception) {
        (void)exception;
        return 2;
    }
    if (status != 0) return status;
    if (one_line) *one_line = result;
    else { *width = w; *height = h; }
    return 0;
}

int zr_scalar_metric(const uint8_t *bytes, uint32_t length, float *width, float *height) {
    if (!width || !height || width == height) return 1;
    return run_metric(bytes, length, width, height, 0, NULL);
}

int zr_scalar_metric_one_line(const uint8_t *bytes, uint32_t length, float width, int *one_line) {
    if (!one_line || !isfinite(width) || width <= 0) return 1;
    return run_metric(bytes, length, NULL, NULL, width, one_line);
}
