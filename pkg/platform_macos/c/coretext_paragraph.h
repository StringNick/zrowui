// The paragraph options of the CoreText shim (text-paragraph, docs/decisions/text-paragraph.md): paragraph styles with tab stops, the tailored
// line breaks, the indent and the balance/pretty wrap. Included once, by coretext.m (static helpers of that translation unit; not an ABI).
#ifndef ZROW_CORETEXT_PARAGRAPH_H
#define ZROW_CORETEXT_PARAGRAPH_H
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#include <math.h>
#include "coretext.h"

// ---- Paragraph options (text-paragraph, docs/decisions/text-paragraph.md; zr_ct_set_paragraph) ------------------------------------------------------

static CFIndex grapheme_length(NSString *s, CFIndex at);
static int word_space(unichar ch);
static void line_box(CGFloat a0, CGFloat d0, CGFloat lead0, CGFloat lineA, CGFloat lineD, float fixed, float *a, float *h);

// The advance of one U+0020 of `font` with letter spacing `kern`, laid out as the text is (typesetter units).
static CGFloat space_advance(CTFontRef font, float kern) {
    NSMutableDictionary *attrs = [@{(__bridge NSString *)kCTFontAttributeName : (__bridge id)font} mutableCopy];
    if (kern != 0) attrs[(__bridge NSString *)kCTKernAttributeName] = @(kern);
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:@" " attributes:attrs]);
    if (!line) return 0;
    double w = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
    CFRelease(line);
    return isfinite(w) && w > 0 ? (CGFloat)w : 0;
}

// The paragraph style of every paragraph of `as` (zr_ct_shape and zr_ct_measure build the same string): its base direction, and, when the text has a tab,
// tab stops every `tab_size` spaces with no explicit stops (CoreText's default is a stop every 28 points; the portable engine's rule is this one). A
// paragraph range out of order or out of the text is ZR_CT_INVALID.
static int paragraph_styles(CTParagraphStyleRef style_ltr, CTParagraphStyleRef style_rtl, NSMutableAttributedString *as, NSString *s, int has_tab, CTFontRef font, float kern, uint32_t tab_size, const zr_ct_para *paras, size_t npara) {
    CFIndex total = (CFIndex)s.length;
    CTParagraphStyleRef styles[2] = {style_ltr, style_rtl};
    int owned = 0;
    if (as && has_tab) {
        CGFloat interval = (CGFloat)tab_size * space_advance(font, kern);
        if (!(interval > 0)) interval = 0;
        CFArrayRef none = CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
        for (int rtl = 0; rtl < 2; rtl++) {
            CTWritingDirection d = rtl ? kCTWritingDirectionRightToLeft : kCTWritingDirectionLeftToRight;
            CTParagraphStyleSetting set[] = {
                {kCTParagraphStyleSpecifierBaseWritingDirection, sizeof d, &d},
                {kCTParagraphStyleSpecifierTabStops, sizeof none, &none},
                {kCTParagraphStyleSpecifierDefaultTabInterval, sizeof interval, &interval},
            };
            styles[rtl] = CTParagraphStyleCreate(set, 3);
        }
        if (none) CFRelease(none);
        owned = 1;
        if (!styles[0] || !styles[1]) {
            if (styles[0]) CFRelease(styles[0]);
            if (styles[1]) CFRelease(styles[1]);
            return ZR_CT_NOMEM;
        }
    }
    int rc = ZR_CT_OK;
    for (size_t pi = 0; pi < npara; pi++) {
        CFIndex a = paras[pi].utf16, b = pi + 1 < npara ? paras[pi + 1].utf16 : total;
        if (a < 0 || b > total || b < a || (pi == 0 && a != 0)) { rc = ZR_CT_INVALID; break; }
        if (as) [as addAttribute:(__bridge NSString *)kCTParagraphStyleAttributeName value:(__bridge id)styles[paras[pi].rtl ? 1 : 0]
                           range:NSMakeRange((NSUInteger)a, (NSUInteger)(b - a))];
    }
    if (owned) {
        CFRelease(styles[0]);
        CFRelease(styles[1]);
    }
    return rc;
}

// `line` stretched to `room` by CoreText's own justification (wider spaces; between characters without them; kashidas in Arabic): its trailing
// whitespace keeps no advance at the room's end. Only ever stretched: a line wider than its room (a forced break) is returned as it is. Takes `line`.
static CTLineRef justified_line(CTLineRef line, double room) {
    double content = CTLineGetTypographicBounds(line, NULL, NULL, NULL) - CTLineGetTrailingWhitespaceWidth(line);
    if (!(content > 0 && content < room - 1e-3)) return line;
    CTLineRef justified = CTLineCreateJustifiedLine(line, 1.0, room);
    if (!justified) return line;
    CFRelease(line);
    return justified;
}

static int hard_terminator(unichar ch) {
    return ch == '\n' || ch == '\r' || ch == 0x0B || ch == 0x0C || ch == 0x85 || ch == 0x2028 || ch == 0x2029;
}

// The end of the hard block (paragraph) holding `start`: past its terminator, or the text's end.
static CFIndex block_end(NSString *s, CFIndex start, CFIndex total) {
    for (CFIndex i = start; i < total; i++) {
        unichar ch = [s characterAtIndex:(NSUInteger)i];
        if (hard_terminator(ch)) return (ch == '\r' && i + 1 < total && [s characterAtIndex:(NSUInteger)i + 1] == '\n') ? i + 2 : i + 1;
    }
    return total;
}

// The URL tailoring (text_engine/uax14.zig `tailor`, the portable engine's rule; Chromium 159 does not break there): no break between a solidus
// and a letter after it, so `https://example.com/a/b` breaks at its spaces only. CoreText's line breaks allow it (UAX #14's default SY ÷ AL).
// The letters are CFCharacterSet's letter category outside the ideograph and Hangul ranges (the classes AL, AK and AS of the portable rule).
static int ideograph_or_hangul(UTF32Char c) {
    return (c >= 0x1100 && c <= 0x11FF) || (c >= 0x2E80 && c <= 0x2FFF) || (c >= 0x3000 && c <= 0x303F) || (c >= 0x3040 && c <= 0x30FF) ||
           (c >= 0x3130 && c <= 0x318F) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF);
}
// Whether no break may fall at `q` (UTF-16, 0 < q < total): the unit before it is a solidus and the character at `q` a letter.
static int no_break_after_solidus(NSString *s, CFIndex q, CFIndex total) {
    if (q <= 0 || q >= total) return 0;
    CFStringRef cs = (__bridge CFStringRef)s;
    if (CFStringGetCharacterAtIndex(cs, q - 1) != '/') return 0;
    UniChar hi = CFStringGetCharacterAtIndex(cs, q);
    UTF32Char c = hi;
    if (hi >= 0xD800 && hi <= 0xDBFF) {
        if (q + 1 >= total) return 0;
        UniChar lo = CFStringGetCharacterAtIndex(cs, q + 1);
        if (lo < 0xDC00 || lo > 0xDFFF) return 0;
        c = CFStringGetLongCharacterForSurrogatePair(hi, lo);
    } else if (hi >= 0xDC00 && hi <= 0xDFFF) {
        return 0;
    }
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (ideograph_or_hangul(c)) return 0;
    return CFCharacterSetIsLongCharacterMember(CFCharacterSetGetPredefined(kCFCharacterSetLetter), c) ? 1 : 0;
}

// The line-break tokenizer (CFStringTokenizer's UAX #14 units) of the calling thread, set to `range` of `s`; NULL when none can be made. Creating one
// opens an ICU break iterator (about 30 us, most of a short word's min-content shape); setting a string on a kept one costs about 1 us. It is kept per
// thread (a shim context has one owner thread) and made again when the current locale changes (CF hands out a new current locale object then, and a
// tokenizer made without a locale takes the current one when it is made). `line_tokenizer_done` drops the string after the walk.
static _Thread_local CFStringTokenizerRef tl_line_tok;
static _Thread_local CFLocaleRef tl_line_locale;
static CFStringTokenizerRef line_tokenizer(NSString *s, CFRange range) {
    CFLocaleRef locale = CFLocaleCopyCurrent();
    if (tl_line_tok && locale != tl_line_locale) {
        CFRelease(tl_line_tok);
        tl_line_tok = NULL;
    }
    if (tl_line_locale) CFRelease(tl_line_locale);
    tl_line_locale = locale; // the copy's reference is kept (a pointer comparison needs the object alive)
    if (!tl_line_tok) {
        tl_line_tok = CFStringTokenizerCreate(NULL, (__bridge CFStringRef)s, range, kCFStringTokenizerUnitLineBreak, NULL);
        return tl_line_tok;
    }
    CFStringTokenizerSetString(tl_line_tok, (__bridge CFStringRef)s, range);
    return tl_line_tok;
}

static void line_tokenizer_done(CFStringTokenizerRef tok) {
    CFStringTokenizerSetString(tok, CFSTR(""), CFRangeMake(0, 0));
}

// The first line-break opportunity after `start` (UTF-16, at most `total`): the tailored table's when there is one, else CoreText's own UAX #14 line
// breaks (CFStringTokenizer's line-break units) without the URL tailoring's forbidden positions. Asked only when a word does not fit its line (`next_break`).
static CFIndex next_opportunity(const zr_ct_paragraph *para, NSString *s, CFIndex start, CFIndex total) {
    const uint8_t *brk = para->breaks;
    if (brk) {
        for (CFIndex q = start + 1; q < total; q++) if (brk[q] == ZR_CT_BRK_ALLOW) return q;
        return total;
    }
    CFStringTokenizerRef tok = line_tokenizer(s, CFRangeMake(start, total - start));
    if (!tok) return total;
    CFIndex out = total;
    while (CFStringTokenizerAdvanceToNextToken(tok) != kCFStringTokenizerTokenNone) {
        CFRange r = CFStringTokenizerGetCurrentTokenRange(tok);
        CFIndex q = r.location + r.length;
        if (r.length <= 0 || q > total) break;
        if (!no_break_after_solidus(s, q, total)) {
            out = q;
            break;
        }
    }
    line_tokenizer_done(tok);
    return out;
}

// The last opportunity in (`start`, `limit`] that the URL tailoring allows (`start` when there is none): the walk-back from a break it forbids.
static CFIndex last_opportunity_within(NSString *s, CFIndex start, CFIndex limit, CFIndex total) {
    CFStringTokenizerRef tok = line_tokenizer(s, CFRangeMake(start, total - start));
    if (!tok) return start;
    CFIndex best = start;
    while (CFStringTokenizerAdvanceToNextToken(tok) != kCFStringTokenizerTokenNone) {
        CFRange r = CFStringTokenizerGetCurrentTokenRange(tok);
        CFIndex q = r.location + r.length;
        if (r.length <= 0 || q > limit) break;
        if (!no_break_after_solidus(s, q, total)) best = q;
    }
    line_tokenizer_done(tok);
    return best;
}

// The UTF-16 units of the line that starts at `start` at wrap `wrap`: CoreText's own break, tailored by the paragraph options' opportunities
// (`para.breaks`): a break CoreText suggests where it is forbidden moves back to the last allowed position before it (a word longer than the line
// then breaks between clusters, as without the options); a later allowed position that still fits takes more of the line (break-all); with
// break-spaces the trailing spaces count, so a line whose spaces do not fit ends at the last allowed position that does. At least one unit.
// overflowWrap normal (no ZR_CT_PARA_BREAK_WITHIN): when no opportunity fits, CoreText breaks the word between clusters; the line takes the word to its
// next opportunity instead, so the word overflows its line (CSS overflow-wrap normal). break-word and anywhere keep CoreText's cluster break.
// The min-content line of the word at `start` (overflowWrap): the widest cluster under anywhere (each cluster a line of its own, text v28), else the
// word through its trailing spaces' start (the widest word, as CoreText's min-content takes it).
static CFIndex min_content_length(const zr_ct_paragraph *para, NSString *s, CFIndex start, CFIndex total) {
    if (para->flags & ZR_CT_PARA_ANYWHERE) return grapheme_length(s, start);
    CFIndex n = 0;
    while (start + n < total && !word_space([s characterAtIndex:start + n])) n++;
    return n;
}

static CFIndex next_break(const zr_ct_paragraph *para, CTTypesetterRef ts, NSString *s, CFIndex start, CFIndex total, double wrap) {
    CFIndex n = wrap > 0 ? CTTypesetterSuggestLineBreak(ts, start, wrap) : 0;
    const uint8_t *brk = para->breaks;
    if (brk && n > 0 && start + n < total) {
        CFIndex fit = CTTypesetterSuggestClusterBreak(ts, start, wrap); // the most that fits, spaces counted
        CFIndex end = start + n;
        int spaces = para->flags & ZR_CT_PARA_BREAK_SPACES;
        if (brk[end] == ZR_CT_BRK_FORBID || (spaces && end > start + fit)) {
            CFIndex limit = brk[end] == ZR_CT_BRK_FORBID ? end - 1 : start + fit;
            CFIndex q = limit;
            while (q > start && brk[q] != ZR_CT_BRK_ALLOW) q--;
            n = q > start ? q - start : fit;
        }
        for (CFIndex q = start + fit; q > start + n; q--) {
            if (brk[q] == ZR_CT_BRK_ALLOW) {
                n = q - start;
                break;
            }
        }
    }
    // A line that ends after a space ends at an opportunity (UAX #14 LB18): no solidus rule forbids it, no word overflows it, so the checks below are
    // skipped for it (an ordinary paragraph's line costs one character read more than before).
    if (n > 0 && start + n < total && CFStringGetCharacterAtIndex((__bridge CFStringRef)s, start + n - 1) != ' ') {
        // CoreText breaks after a solidus before a letter (a URL's `/a`): the line takes the last opportunity before it, or else the cluster break.
        if (no_break_after_solidus(s, start + n, total)) {
            CFIndex keep = last_opportunity_within(s, start, start + n, total) - start;
            n = keep > 0 ? keep : CTTypesetterSuggestClusterBreak(ts, start, wrap);
        }
        // The word does not fit its line (the line ends inside it): CoreText's cluster break, unless the word may break inside (break-word).
        if (n > 0 && start + n < total && !(para->flags & ZR_CT_PARA_BREAK_WITHIN) && n == CTTypesetterSuggestClusterBreak(ts, start, wrap)) {
            CFIndex opp = next_opportunity(para, s, start, total);
            if (opp > start + n) n = opp - start;
        }
    }
    return n;
}


// The wrap of the line from `start` of a paragraph whose first line starts at `first`: the paragraph wrap less the indent on its first line, less the
// hanging continuation indent on the others.
static double line_wrap_of(const zr_ct_paragraph *para, float wrap_indent, double wrap, int first) {
    if (first) return para->indent != 0 ? fmax(wrap - para->indent, 0) : wrap;
    return wrap_indent > 0 ? fmax(wrap - wrap_indent, 0) : wrap;
}

typedef struct {
    uint32_t lines;
    double last; // the last line's advance without trailing whitespace
    CFIndex first_end;
} probe_result;

// The greedy lines of the paragraph `start..end` at wrap `wrap` (no CTLine but the last one's).
static probe_result probe_lines(const zr_ct_paragraph *para, float wrap_indent, CTTypesetterRef ts, NSString *s, CFIndex start, CFIndex end, CFIndex total, double wrap) {
    probe_result r = {0};
    CFIndex at = start;
    while (at < end) {
        CFIndex n = next_break(para, ts, s, at, total, line_wrap_of(para, wrap_indent, wrap, at == start));
        if (n <= 0) n = grapheme_length(s, at);
        r.lines++;
        if (r.lines == 1) r.first_end = at + n;
        if (at + n >= end || r.lines > 4096) {
            CTLineRef line = CTTypesetterCreateLine(ts, CFRangeMake(at, end - at));
            if (line) {
                r.last = CTLineGetTypographicBounds(line, NULL, NULL, NULL) - CTLineGetTrailingWhitespaceWidth(line);
                CFRelease(line);
            }
            break;
        }
        at += n;
    }
    return r;
}

// The wrap a paragraph is broken at (text-wrap; the portable engine's `blockBox` is the same rule): `wrap` for greedy lines; balance: the narrowest
// wrap keeping the greedy line count of a paragraph of 2..balance_max lines; pretty: for two lines constrain the first line's unused width to
// 90 logical pixels (WKWebView, scripts/pretty-wrap.swift); for 3 lines or more whose last is shorter than a third of the wrap,
// the widest narrower wrap that lengthens it to a third without adding a line. Bisection, 12 probes each.
static double paragraph_wrap(const zr_ct_paragraph *para, float wrap_indent, CTTypesetterRef ts, NSString *s, CFIndex start, CFIndex end, CFIndex total, double wrap) {
    uint32_t mode = para->flags & (ZR_CT_PARA_BALANCE | ZR_CT_PARA_PRETTY);
    if (!mode || end <= start) return wrap;
    probe_result greedy = probe_lines(para, wrap_indent, ts, s, start, end, total, wrap);
    if (greedy.lines < 2) return wrap;
    if ((mode & ZR_CT_PARA_BALANCE) && greedy.lines > para->balance_max) return wrap;
    const bool pair = (mode & ZR_CT_PARA_PRETTY) && greedy.lines == 2;
    if ((mode & ZR_CT_PARA_PRETTY) && !pair && greedy.last >= wrap / 3) return wrap;
    const double min_first = line_wrap_of(para, wrap_indent, wrap, 1) - 90;
    CTLineRef all = CTTypesetterCreateLine(ts, CFRangeMake(start, end - start));
    double whole = all ? CTLineGetTypographicBounds(all, NULL, NULL, NULL) : 0;
    if (all) CFRelease(all);
    double lo = fmax(whole / greedy.lines - 1, 0), hi = wrap;
    if (lo >= hi) return wrap;
    for (int i = 0; i < 12; i++) {
        double mid = (lo + hi) / 2;
        if (pair) mid = (float)mid; // shape_impl uses a float wrap; validate the same width.
        probe_result p = probe_lines(para, wrap_indent, ts, s, start, end, total, mid);
        bool fits = p.lines <= greedy.lines;
        if (pair && fits && p.first_end < greedy.first_end) {
            CTLineRef first = CTTypesetterCreateLine(ts, CFRangeMake(start, p.first_end - start));
            if (!first) return wrap;
            fits = CTLineGetTypographicBounds(first, NULL, NULL, NULL) - CTLineGetTrailingWhitespaceWidth(first) >= min_first;
            CFRelease(first);
        }
        if (fits) hi = mid; else lo = mid;
    }
    if ((mode & ZR_CT_PARA_BALANCE) || pair) return hi;
    probe_result tight = probe_lines(para, wrap_indent, ts, s, start, end, total, hi);
    if (!(tight.lines == greedy.lines && tight.last >= wrap / 3)) return wrap;
    double yes = hi, no = wrap;
    for (int i = 0; i < 12; i++) {
        double mid = (yes + no) / 2;
        probe_result p = probe_lines(para, wrap_indent, ts, s, start, end, total, mid);
        if (p.lines == greedy.lines && p.last >= wrap / 3) yes = mid; else no = mid;
    }
    return yes;
}


// The line loop of shape_impl for plain text without an ellipsis, minus the glyphs (see the header comment).
static int measure_lines(CTTypesetterRef ts, NSString *s, CGFloat a0, CGFloat d0, CGFloat l0, float max_width, float line_height, uint32_t max_lines, float *width, float *height, float *first, float *last) {
    CFIndex total = (CFIndex)s.length, start = 0;
    uint32_t nlines = 0;
    float top = 0, maxw = 0, wrap = max_width > 0 ? max_width : 1e9f;
    float first_base = 0; // the first line's baseline from the top of the block (its line box starts at 0)
    float last_base = 0;  // the last line's, the same way
    // A measure is of the default paragraph options (overflowWrap normal): the same line breaks as shape_impl's (next_break), so a word wider than
    // the line overflows it in both.
    zr_ct_paragraph plain;
    memset(&plain, 0, sizeof plain);
    while (start < total) {
        bool last = max_lines && nlines + 1 == max_lines;
        CFIndex n = wrap > 0 ? next_break(&plain, ts, s, start, total, wrap) : 0;
        if (n <= 0) n = grapheme_length(s, start);
        CTLineRef line = CTTypesetterCreateLine(ts, CFRangeMake(start, n));
        if (!line) return ZR_CT_FAILED;
        CGFloat asc, desc, lead;
        double tw = CTLineGetTypographicBounds(line, &asc, &desc, &lead);
        double trailing = CTLineGetTrailingWhitespaceWidth(line);
        CFRelease(line);
        float a, h;
        line_box(a0, d0, l0, asc, desc, line_height, &a, &h);
        if (nlines == 0) first_base = a;
        last_base = top + a;
        top += h;
        maxw = fmaxf(maxw, (float)(tw - trailing));
        nlines++;
        start += n;
        if (last) break;
    }
    unichar lastch = [s characterAtIndex:(NSUInteger)total - 1];
    if ((lastch == '\n' || lastch == '\r') && !(max_lines && nlines >= max_lines)) {
        float ea, eh;
        line_box(a0, d0, l0, a0, d0, line_height, &ea, &eh);
        last_base = top + ea; // the empty line after the trailing break is the last line
        top += eh;
    }
    *width = maxw;
    *height = top;
    *first = first_base;
    *last = last_base;
    return ZR_CT_OK;
}

#endif
