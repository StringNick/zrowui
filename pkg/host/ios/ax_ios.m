// VoiceOver over the tree the app packs (`AppSession.ax_pack`): a u32 count, then 80 bytes and five strings for each node, parents first.
#include "zh_ios.h"

@interface ZhAxNode : UIAccessibilityElement
@property (nonatomic) uint32_t index, generation;
@property (nonatomic) CGRect box;
@property (nonatomic) BOOL presses;
@end

@implementation ZhAxNode
- (void)act:(uint32_t)what { zh_push(ZH_FIRST, ZH_EV_AX_ACTION, (uint32_t[]){ self.index, self.generation, what }, 3, NULL, 0, 0, NULL, 0); }
- (BOOL)accessibilityActivate { if (!self.presses) return NO; [self act:ZH_AX_PRESS]; return YES; }
- (void)accessibilityElementDidBecomeFocused { [self act:ZH_AX_SHOW]; }
- (BOOL)accessibilityScroll:(UIAccessibilityScrollDirection)way {
    if (way != UIAccessibilityScrollDirectionUp && way != UIAccessibilityScrollDirectionDown) return NO;
    [self act:way == UIAccessibilityScrollDirectionDown ? ZH_AX_SCROLL_UP : ZH_AX_SCROLL_DOWN];
    UIAccessibilityPostNotification(UIAccessibilityPageScrolledNotification, nil);
    return YES;
}
- (CGRect)accessibilityFrame { return UIAccessibilityConvertFrameToScreenCoordinates(self.box, zh_ios_view()); }
@end

@implementation ZhAxTree {
    NSData *_packed;
    NSMutableDictionary<NSNumber *, ZhAxNode *> *_nodes;
    NSArray *_elements;
}

- (void)takePacked:(NSData *)packed { _packed = packed; _elements = nil; }

static uint32_t u32_at(const uint8_t *b, size_t at) { uint32_t v; memcpy(&v, b + at, 4); return v; }
static float f32_at(const uint8_t *b, size_t at) { float v; memcpy(&v, b + at, 4); return v; }

static UIAccessibilityTraits traits_of(NSString *role, uint32_t flags, double number, BOOL has_number) {
    UIAccessibilityTraits t = UIAccessibilityTraitNone;
    if ([role isEqualToString:@"AXButton"] || [role isEqualToString:@"AXCheckBox"] || [role isEqualToString:@"AXRadioButton"] || [role isEqualToString:@"AXMenuItem"] ||
        [role isEqualToString:@"AXPopUpButton"]) t |= UIAccessibilityTraitButton;
    if ([role isEqualToString:@"AXLink"]) t |= UIAccessibilityTraitLink;
    if ([role isEqualToString:@"AXHeading"]) t |= UIAccessibilityTraitHeader;
    if ([role isEqualToString:@"AXImage"]) t |= UIAccessibilityTraitImage;
    if ([role isEqualToString:@"AXStaticText"]) t |= UIAccessibilityTraitStaticText;
    if (!(flags & 8u)) t |= UIAccessibilityTraitNotEnabled;
    if ((flags & 16u) || (has_number && number > 0 && [role isEqualToString:@"AXCheckBox"])) t |= UIAccessibilityTraitSelected;
    return t;
}

typedef struct { uint32_t index, generation, element, parent, value_kind, flags; double number; CGRect box; size_t words[4], lens[4]; BOOL group, text, field, acts; } ZhAxItem;

static NSString *words_of(const uint8_t *b, const ZhAxItem *it, int k) {
    return [[NSString alloc] initWithBytes:b + it->words[k] length:it->lens[k] encoding:NSUTF8StringEncoding] ?: @"";
}

/// What is read as one with all that is in it. Everything else, a row of tabs, a toolbar, a table, only holds others.
static NSSet<NSString *> *leaf_roles(void) {
    static NSSet<NSString *> *roles;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        roles = [NSSet setWithArray:@[ @"AXButton", @"AXMenuButton", @"AXRadioButton", @"AXTabButton", @"AXCheckBox", @"AXSwitch", @"AXToggle", @"AXMenuItem", @"AXPopUpButton", @"AXLink",
            @"AXHeading", @"AXImage", @"AXStaticText", @"AXTextField", @"AXTextArea", @"AXSecureTextField", @"AXSearchField", @"AXSlider", @"AXIncrementor", @"AXSplitter",
            @"AXProgressIndicator", @"AXLevelIndicator", @"AXRow", @"AXOutlineRow", @"AXCell" ]];
    });
    return roles;
}

static uint32_t read_items(const uint8_t *b, size_t n, ZhAxItem *items, uint32_t count) {
    size_t at = 4;
    for (uint32_t i = 0; i < count; i++) {
        if (at + 80 > n) return i;
        const size_t head = at;
        ZhAxItem *it = &items[i];
        at += 80;
        for (int k = 0; k < 4; k++) {
            if (at + 4 > n) return i;
            it->lens[k] = u32_at(b, at);
            it->words[k] = at += 4;
            if (it->lens[k] > n - at) return i;
            at += it->lens[k];
        }
        if (at + 4 > n) return i;
        at += 4 + 4u * (size_t)u32_at(b, at);
        it->index = u32_at(b, head); it->generation = u32_at(b, head + 4); it->element = u32_at(b, head + 8);
        it->parent = u32_at(b, head + 12); it->value_kind = u32_at(b, head + 16); it->flags = u32_at(b, head + 20);
        memcpy(&it->number, b + head + 28, 8);
        it->box = CGRectMake(f32_at(b, head + 36), f32_at(b, head + 40), f32_at(b, head + 44), f32_at(b, head + 48));
        NSString *role = words_of(b, it, 0);
        it->field = [role isEqualToString:@"AXTextField"] || [role isEqualToString:@"AXTextArea"];
        it->group = ![leaf_roles() containsObject:role];
        it->text = [role isEqualToString:@"AXStaticText"];
        it->acts = !it->group && !it->text;
    }
    return count;
}

- (NSArray *)elementsIn:(UIView *)view {
    if (_elements || !_packed) return _elements ?: @[];
    const uint8_t *b = _packed.bytes;
    size_t n = _packed.length;
    uint32_t count = n >= 4 ? u32_at(b, 0) : 0;
    if ((size_t)count > n / 80) count = (uint32_t)(n / 80);
    ZhAxItem *items = calloc(MAX(count, 1u), sizeof *items);
    count = read_items(b, n, items, count);
    NSMutableDictionary<NSNumber *, NSNumber *> *at = [NSMutableDictionary new];
    for (uint32_t i = 0; i < count; i++) at[@(items[i].element)] = @(i);
    // Children come after their parents: from the end up, each tells the one around it that there is something to do inside.
    for (uint32_t i = count; i-- > 0;) {
        NSNumber *up = items[i].acts ? at[@(items[i].parent)] : nil;
        if (up && up.unsignedIntValue < i) items[up.unsignedIntValue].acts = YES;
    }
    NSMutableArray *out = [NSMutableArray new];
    NSMutableDictionary *kept = [NSMutableDictionary new];
    // Things that are read as one: a button with its words, a badge with a label. What is in them is not read again.
    NSMutableSet<NSNumber *> *whole = [NSMutableSet new];
    CGRect bounds = view.bounds;
    for (uint32_t i = 0; i < count; i++) {
        const ZhAxItem *it = &items[i];
        if ([whole containsObject:@(it->parent)]) { [whole addObject:@(it->element)]; continue; }
        if (it->group && (it->acts || !it->lens[2])) continue;
        [whole addObject:@(it->element)];
        if (!CGRectIntersectsRect(it->box, bounds) || (!it->lens[2] && !it->lens[3] && !it->field)) continue;
        ZhAxNode *e = _nodes[@(it->element)] ?: [[ZhAxNode alloc] initWithAccessibilityContainer:view];
        kept[@(it->element)] = e;
        e.index = it->index;
        e.generation = it->generation;
        e.box = it->box;
        e.presses = it->acts;
        e.accessibilityLabel = words_of(b, it, 2);
        e.accessibilityValue = it->value_kind == 1u && !it->text ? words_of(b, it, 3) : it->value_kind == 2u ? [NSString stringWithFormat:@"%g", it->number] : nil;
        e.accessibilityTraits = traits_of(words_of(b, it, 0), it->flags, it->number, it->value_kind == 2u);
        [out addObject:e];
    }
    free(items);
    _nodes = kept;
    return _elements = out;
}

@end
