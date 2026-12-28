// Included only by coretext.m.
#pragma once

static int token_range(CTLineRef line, CFIndex *a, CFIndex *b);
static CTLineRef keep_cut_spaces(zr_ct *c, CTLineRef cut, CTLineRef token, CTLineTruncationType type, float width,
                                 NSAttributedString *source, NSString *s, CFIndex start, CTFontRef font, float spacing,
                                 const zr_ct_para *paras, size_t npara);

// Only a monotone run of the requested face. Leave bidi, font fallback and
// attachments to the native truncator. The line itself is never reshaped.
static CTRunRef fitting_run(CTLineRef line, CTFontRef font) {
    CFArrayRef runs = CTLineGetGlyphRuns(line);
    if (CFArrayGetCount(runs) != 1) return NULL;
    CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, 0);
    if (CTRunGetStatus(run) & (kCTRunStatusRightToLeft | kCTRunStatusNonMonotonic)) return NULL;
    CTFontRef actual = (CTFontRef)CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName);
    return actual && CFEqual(actual, font) ? run : NULL;
}

// Round the nominal advance through 26.6 device pixels, not the shaped
// advance. Kerning and tracking remain in the difference between the two.
static double fitting_delta(CTFontRef font, CGGlyph glyph) {
    double nominal = CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &glyph, NULL, 1);
    return round(round(nominal * 64) / 64) - nominal;
}

static double run_delta(CTRunRef run, CTFontRef font, CFIndex i) {
    CGGlyph glyph;
    CTRunGetGlyphs(run, CFRangeMake(i, 1), &glyph);
    return fitting_delta(font, glyph);
}

typedef struct {
    CFIndex first, end; // unconsumed glyphs
    double remaining, head, tail; // fitted budget, native widths
} cut_budget;

static bool fit_side(cut_budget *budget, CTRunRef run, CTFontRef font, double spacing, bool suffix) {
    double room = budget->remaining;
    while (budget->first < budget->end) {
        CFIndex i = suffix ? budget->end - 1 : budget->first;
        CGSize advance;
        CTRunGetAdvances(run, CFRangeMake(i, 1), &advance);
        double fitted = advance.width + run_delta(run, font, i);
        if (i == 0 || i == CTRunGetGlyphCount(run) - 1) fitted -= spacing / 2;
        if (!isfinite(fitted) || fitted < 0 || advance.width < 0) return false;
        if (fitted > room) break;
        room -= fitted;
        if (suffix) {
            budget->end--;
            budget->tail += advance.width;
        } else {
            budget->first++;
            budget->head += advance.width;
        }
    }
    budget->remaining = room;
    return true;
}

// The cut is in glyph space. Never turn a partial cluster or composed
// sequence into a source boundary, including an attached combining mark.
static CFIndex fitting_boundary(CTRunRef run, NSString *s, CFIndex i) {
    if (!i) return 0;
    if (i == CTRunGetGlyphCount(run)) return (CFIndex)s.length;
    CFIndex pair[2];
    CTRunGetStringIndices(run, CFRangeMake(i - 1, 2), pair);
    if (pair[0] >= pair[1] || pair[1] < 0 || pair[1] >= (CFIndex)s.length) return -1;
    return [s rangeOfComposedCharacterSequenceAtIndex:pair[1]].location == (NSUInteger)pair[1] ? pair[1] : -1;
}

static CTLineRef fit_cut(zr_ct *c, CTLineRef cut, CTLineRef rest, CTLineRef token, CTLineTruncationType type,
                         float width, NSAttributedString *source, NSString *s, CTFontRef font, float spacing,
                         const zr_ct_para *paras, size_t npara, bool *fitted) {
    CTRunRef run = fitting_run(rest, font), dots = fitting_run(token, font);
    if (!run || !dots || CTRunGetGlyphCount(dots) != 1 ||
        [s rangeOfCharacterFromSet:[NSCharacterSet controlCharacterSet]].location != NSNotFound) return cut;
    double token_width = CTLineGetTypographicBounds(token, NULL, NULL, NULL);
    double room = width - token_width - run_delta(dots, font, 0);
    if (!(room > 0)) return cut;
    cut_budget budget = {.end = CTRunGetGlyphCount(run), .remaining = room};
    if (type != kCTLineTruncationEnd) {
        if (type == kCTLineTruncationMiddle) budget.remaining /= 2;
        if (!fit_side(&budget, run, font, spacing, true)) return cut;
        if (type == kCTLineTruncationMiddle) budget.remaining += room / 2;
    }
    if (type != kCTLineTruncationStart && !fit_side(&budget, run, font, spacing, false)) return cut;
    if (budget.first >= budget.end || budget.head + budget.tail + token_width > width) return cut;
    // Selection charges half tracking at the outer edges. Display charges
    // exactly one interval between each pair, including beside the token.
    double outer = (budget.first > 0) + (budget.end < CTRunGetGlyphCount(run));
    if (!outer || budget.remaining < outer * spacing / 2) return cut;
    CFIndex a = fitting_boundary(run, s, budget.first), b = fitting_boundary(run, s, budget.end);
    CFIndex x, y;
    if (a < 0 || b <= a || !token_range(cut, &x, &y)) return cut;
    if (x == a && y == b) {
        *fitted = true;
        return cut;
    }

    // Ask CoreText for the chosen range. Only accept an exact match, so all
    // glyphs, caret positions and the synthetic token's provenance stay native.
    double kept = type == kCTLineTruncationMiddle ? 2 * fmax(budget.head, budget.tail) : budget.head + budget.tail;
    double trial = token_width + kept + 1e-3;
    CTLineRef candidate = CTLineCreateTruncatedLine(rest, trial, type, token);
    if (!candidate) return cut;
    if ((a > 0 && [s characterAtIndex:a - 1] == ' ') || (b < (CFIndex)s.length && [s characterAtIndex:b] == ' '))
        candidate = keep_cut_spaces(c, candidate, token, type, trial, source, s, 0, font, spacing, paras, npara);
    if (token_range(candidate, &x, &y) && x == a && y == b && CTLineGetTypographicBounds(candidate, NULL, NULL, NULL) <= width) {
        CFRelease(cut);
        *fitted = true;
        return candidate;
    }
    CFRelease(candidate);
    return cut;
}

// Piecewise mapping of pen positions. A caret inside a ligature keeps its
// fraction of that glyph's advance; offsets within the glyph itself stay put.
static double fitted_offset(const CGPoint *edges, size_t n, double x) {
    if (x <= 0) return x;
    if (x >= edges[n].x) return edges[n].y + (x - edges[n].x);
    size_t lo = 0, hi = n;
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (edges[mid].x <= x) lo = mid;
        else hi = mid;
    }
    double fraction = (x - edges[lo].x) / (edges[hi].x - edges[lo].x);
    return edges[lo].y + fraction * (edges[hi].y - edges[lo].y);
}

// Called after build_caret, when the run position scratch is free. Build
// native/fitted pen pairs before changing any of the returned observations.
static int fit_cut_geometry(zr_ct *c, float spacing, float limit, float *width) {
    size_t n = c->nglyphs;
    if (!grow((void **)&c->run_pos, &c->cap_run_pos, n + 1, sizeof *c->run_pos)) return ZR_CT_NOMEM;
    CGPoint *edges = c->run_pos;
    edges[0] = CGPointZero;
    for (size_t i = 0; i < n; i++) {
        zr_ct_glyph g = c->glyphs[i];
        double advance = g.advance + fitting_delta(c->fonts[g.font], (CGGlyph)g.glyph);
        if (g.cluster == UINT32_MAX) advance += spacing;
        if (i + 1 == n) advance -= spacing;
        if (!isfinite(advance) || advance < 0 || g.advance < 0) return ZR_CT_OK;
        edges[i + 1] = CGPointMake(edges[i].x + g.advance, edges[i].y + advance);
    }
    zr_ct_line *line = &c->lines[0];
    if (edges[n].y > limit || fabs(edges[n].x - line->width) > 1e-3) return ZR_CT_OK;
    for (size_t i = 0; i < n; i++) {
        zr_ct_glyph *g = &c->glyphs[i];
        g->x += edges[i].y - edges[i].x;
        g->advance = edges[i + 1].y - edges[i].y;
    }
    for (size_t i = 0; i < c->nstops; i++) {
        c->stops[i].lead = fitted_offset(edges, n, c->stops[i].lead);
        c->stops[i].trail = fitted_offset(edges, n, c->stops[i].trail);
    }
    for (size_t i = 0; i < c->nvisual_edges; i++)
        c->visual_edges[i].offset = fitted_offset(edges, n, c->visual_edges[i].offset);
    for (size_t i = 0; i < c->nvisual_runs; i++) {
        zr_ct_visual_run *r = &c->visual_runs[i];
        if (!(r->flags & ZR_CT_VISUAL_SYNTHETIC)) continue;
        r->token_left = edges[r->glyph_first].y;
        r->token_right = edges[r->glyph_first + r->glyph_count].y;
    }
    line->width = edges[n].y;
    line->flags |= ZR_CT_LINE_FITTED_ELLIPSIS;
    *width = fmaxf(0, line->x + line->width);
    return ZR_CT_OK;
}

// CTLineCreateTruncatedLine strips spaces next to the token even when they fit.
// Give the boundary spaces their own glyphs, without changing the string or
// splitting the surrounding words. Accept only a smaller hole in the same box.
static CTLineRef keep_cut_spaces(zr_ct *c, CTLineRef cut, CTLineRef token, CTLineTruncationType type, float width,
                                 NSAttributedString *source, NSString *s, CFIndex start, CTFontRef font, float spacing,
                                 const zr_ct_para *paras, size_t npara) {
    CFIndex a, b;
    if (!token_range(cut, &a, &b) || a < start || b <= a || b > (CFIndex)s.length) return cut;
    bool left = a > start && [s characterAtIndex:a] == ' ';
    bool right = b < (CFIndex)s.length && [s characterAtIndex:b - 1] == ' ';
    if ((!left && !right) || CTLineGetTypographicBounds(cut, NULL, NULL, NULL) >= width) return cut;

    NSMutableAttributedString *copy = [source mutableCopy];
    if (!copy) { // A retained plain typesetter has only the original string.
        copy = [[NSMutableAttributedString alloc] initWithString:s attributes:@{(__bridge NSString *)kCTFontAttributeName : (__bridge id)font}];
        if (spacing != 0) [copy addAttribute:(__bridge NSString *)kCTKernAttributeName value:@(spacing) range:NSMakeRange(0, s.length)];
        if (paragraph_styles(c->style_ltr, c->style_rtl, copy, s, [s containsString:@"\t"], font, spacing, c->para.tab_size, paras, npara)) return cut;
    }
    bool changed = false;
    for (int i = 0; i < 2; i++) {
        if (!(i ? right : left)) continue;
        NSUInteger at = i ? b - 1 : a;
        NSRange cluster = [s rangeOfComposedCharacterSequenceAtIndex:at];
        if (cluster.length != 1) continue;
        CTFontRef face = (__bridge CTFontRef)[copy attribute:(__bridge NSString *)kCTFontAttributeName atIndex:at effectiveRange:NULL];
        UniChar space = ' ';
        CGGlyph glyph;
        if (!face || !CTFontGetGlyphsForCharacters(face, &space, &glyph, 1)) continue;
        CTGlyphInfoRef info = CTGlyphInfoCreateWithGlyph(glyph, face, CFSTR(" "));
        if (!info) continue;
        [copy addAttribute:(__bridge NSString *)kCTGlyphInfoAttributeName value:(__bridge id)info range:cluster];
        CFRelease(info);
        changed = true;
    }
    if (!changed) return cut;
    CTLineRef rest;
    if (start == 0) {
        rest = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)copy);
    } else {
        // A continuation needs the original UTF-16 offsets, not a rebased substring.
        CTTypesetterRef ts = CTTypesetterCreateWithAttributedString((__bridge CFAttributedStringRef)copy);
        if (!ts) return cut;
        c->typesetters++;
        rest = CTTypesetterCreateLine(ts, CFRangeMake(start, (CFIndex)s.length - start));
        CFRelease(ts);
    }
    if (!rest) return cut;
    // A middle cut budgets each half separately. If the longer side needs
    // some of the shorter side's spare room, try it at the space's far edge.
    // The resulting line must still fit the original box.
    double budget = width;
    for (int i = 0; i < (type == kCTLineTruncationMiddle ? 2 : 1); i++) {
        if (i) {
            double full = CTLineGetTypographicBounds(rest, NULL, NULL, NULL);
            double head = left ? CTLineGetOffsetForStringIndex(rest, a + 1, NULL) : 0;
            double tail = right ? CTLineGetOffsetForStringIndex(rest, b - 1, NULL) : 0;
            double half = fmax(fmin(head, full - head), fmin(tail, full - tail));
            budget = ceil(2 * half + CTLineGetTypographicBounds(token, NULL, NULL, NULL));
            if (!(budget > width && budget < full)) break;
        }
        CTLineRef retry = CTLineCreateTruncatedLine(rest, budget, type, token);
        if (!retry) break;
        CFIndex x, y;
        if (token_range(retry, &x, &y) && x < y && (x == a || (left && x == a + 1)) &&
            (y == b || (right && y == b - 1)) && y - x < b - a &&
            CTLineGetTypographicBounds(retry, NULL, NULL, NULL) <= width) {
            CFRelease(cut);
            cut = retry;
            break;
        }
        CFRelease(retry);
    }
    CFRelease(rest);
    return cut;
}
