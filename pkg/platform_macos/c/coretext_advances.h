// The face's layout tables (zr_ct_face_table), the advances of the glyphs its substitutions make of printable ASCII (zr_ct_glyph_advances) and the
// typesetter's advances of a printable ASCII run (zr_ct_ascii_run, the pair kerning of text/ascii_shaper.zig); coretext.h, text/ascii_gsub.zig.
// Included by coretext.m only, after `ascii_entry`.
#pragma once

int zr_ct_glyph_advances(zr_ct *c, const zr_ct_font *fd, const uint16_t *glyphs, size_t n, double *out) {
    if ((n && (!glyphs || !out)) || n > 65536) return ZR_CT_INVALID;
    int rc;
    font_entry *e = ascii_entry(c, fd, &rc);
    if (!e) return rc;
    CGSize *adv = n ? malloc(n * sizeof *adv) : NULL;
    if (n && !adv) return ZR_CT_NOMEM;
    CTFontGetAdvancesForGlyphs(e->font, kCTFontOrientationHorizontal, (const CGGlyph *)glyphs, adv, (CFIndex)n);
    for (size_t i = 0; i < n; i++) out[i] = adv[i].width;
    free(adv);
    return ZR_CT_OK;
}

int zr_ct_face_table(zr_ct *c, const zr_ct_font *fd, uint32_t tag, uint8_t *buf, size_t cap, size_t *len) {
    if (!len || (cap && !buf)) return ZR_CT_INVALID;
    *len = 0;
    int rc;
    font_entry *e = ascii_entry(c, fd, &rc);
    if (!e) return rc;
    CFDataRef data = CTFontCopyTable(e->font, (CTFontTableTag)tag, kCTFontTableOptionNoOptions);
    if (!data) return ZR_CT_OK; // the face has no such table
    size_t n = (size_t)CFDataGetLength(data);
    *len = n;
    if (n <= cap) CFDataGetBytes(data, CFRangeMake(0, (CFIndex)n), buf);
    CFRelease(data);
    return ZR_CT_OK;
}

int zr_ct_ascii_run(zr_ct *c, const zr_ct_font *fd, const char *chars, size_t n, uint16_t *glyphs, double *advances, double *x, double *width) {
    if (!c || !chars || !glyphs || !advances || !x || !width || n == 0 || n > ZR_CT_ASCII_RUN_MAX) return ZR_CT_INVALID;
    for (size_t i = 0; i < n; i++) if (chars[i] < 0x20 || chars[i] > 0x7e) return ZR_CT_INVALID;
    int rc;
    font_entry *e = ascii_entry(c, fd, &rc);
    if (!e) return rc;
    rc = ZR_CT_FAILED;
    @autoreleasepool {
        NSString *s = [[NSString alloc] initWithBytes:chars length:n encoding:NSASCIIStringEncoding];
        NSMutableAttributedString *as = s ? [[NSMutableAttributedString alloc] initWithString:s attributes:@{(__bridge NSString *)kCTFontAttributeName : (__bridge id)e->font}] : nil;
        const zr_ct_para ltr = {0, 0};
        CTTypesetterRef ts = NULL;
        CTLineRef line = NULL;
        if (as && paragraph_styles(c->style_ltr, c->style_rtl, as, s, 0, e->font, 0, 8, &ltr, 1) == ZR_CT_OK) ts = CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)as);
        if (ts) line = CTTypesetterCreateLine(ts, CFRangeMake(0, (CFIndex)n));
        CFArrayRef runs = line ? CTLineGetGlyphRuns(line) : NULL;
        if (runs && CFArrayGetCount(runs) == 1) {
            CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, 0);
            CTFontRef rf = (CTFontRef)CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName);
            if (CTRunGetGlyphCount(run) == (CFIndex)n && rf && CFEqual(rf, e->font) && !(CTRunGetStatus(run) & kCTRunStatusRightToLeft)) {
                CGGlyph g[ZR_CT_ASCII_RUN_MAX];
                CGSize a[ZR_CT_ASCII_RUN_MAX];
                CGPoint p[ZR_CT_ASCII_RUN_MAX];
                CFIndex at[ZR_CT_ASCII_RUN_MAX];
                CTRunGetGlyphs(run, CFRangeMake(0, 0), g);
                CTRunGetAdvances(run, CFRangeMake(0, 0), a);
                CTRunGetPositions(run, CFRangeMake(0, 0), p);
                CTRunGetStringIndices(run, CFRangeMake(0, 0), at);
                rc = ZR_CT_OK;
                // The positions are the run's unmatrixed ones: in device pixels times the face's matrix, as a shape reports them (`run_scale`).
                const CGFloat k = run_scale(run);
                for (size_t i = 0; i < n; i++) {
                    if (at[i] != (CFIndex)i || p[i].y != 0) {
                        rc = ZR_CT_FAILED;
                        break;
                    }
                    glyphs[i] = g[i];
                    advances[i] = a[i].width;
                    x[i] = p[i].x * k;
                }
                *width = CTLineGetTypographicBounds(line, NULL, NULL, NULL) - CTLineGetTrailingWhitespaceWidth(line);
            }
        }
        if (line) CFRelease(line);
        if (ts) CFRelease(ts);
    }
    return rc;
}
