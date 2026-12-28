// Included by coretext.m only. A literal U+FFFC (including an ordinary inline
// object) retains CoreText's usual breaks. Only a prefix has an icon generation.
static const zr_ct_attribute *icon_before(const zr_ct_attribute *attrs, size_t count, CFIndex end) {
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (attrs[mid].end < end) lo = mid + 1;
        else hi = mid;
    }
    return lo < count && attrs[lo].end == end && (attrs[lo].mask & 2048u) && attrs[lo].icon_generation ? &attrs[lo] : NULL;
}

// U+FFFC is neutral: between LTR prose and an RTL name it can resolve
// opposite to the name. Probe with the paragraph's own typesetter so
// numbers, neutrals and explicit embeddings use CoreText's resolved bidi.
// Do not mutate the typesetter's string while probing the other icons.
static int icon_directions(CTTypesetterRef ts, NSMutableAttributedString *source, NSString *s,
                           const zr_ct_attribute *attrs, size_t count, NSMutableAttributedString **adjusted) {
    for (size_t i = 0; i < count; i++) {
        const zr_ct_attribute *a = &attrs[i];
        if (!(a->mask & 2048u) || !a->icon_generation || a->end >= s.length || hard_terminator([s characterAtIndex:a->end])) continue;
        NSRange first = [s rangeOfComposedCharacterSequenceAtIndex:a->end];
        CTLineRef probe = CTTypesetterCreateLine(ts, CFRangeMake(a->start, NSMaxRange(first) - a->start));
        if (!probe) return ZR_CT_FAILED;
        CFArrayRef runs = CTLineGetGlyphRuns(probe);
        int marker = -1, text = -1;
        for (CFIndex j = 0; j < CFArrayGetCount(runs); j++) {
            CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, j);
            CFRange range = CTRunGetStringRange(run);
            int rtl = (CTRunGetStatus(run) & kCTRunStatusRightToLeft) != 0;
            if (range.location == a->start) marker = rtl;
            if (range.location == a->end) text = rtl;
        }
        CFRelease(probe);
        if (text < 0 || marker == text) continue;
        if (!*adjusted) *adjusted = [source mutableCopy];
        int dir = text ? kCTWritingDirectionRightToLeft : kCTWritingDirectionLeftToRight;
        [*adjusted addAttribute:(__bridge NSString *)kCTWritingDirectionAttributeName
                          value:@[@(dir | kCTWritingDirectionOverride)] range:NSMakeRange(a->start, 1)];
    }
    return ZR_CT_OK;
}
