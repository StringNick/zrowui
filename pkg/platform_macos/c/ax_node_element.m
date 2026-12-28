// R8d node elements: see ax_node_element.h and window.m. Objective-C with ARC, main thread only.
#include "ax_node_element.h"

@implementation ZrNodeElement
- (instancetype)initWithView:(NSView<ZrAxHost> *)view node:(uint32_t)node generation:(uint32_t)generation {
    self = [super init];
    if (self) {
        _view = view;
        _node = node;
        _generation = generation;
        _nodeChildren = [NSMutableArray array];
        _linkChildren = [NSMutableArray array];
        _selRange = NSMakeRange(NSNotFound, 0);
        _row = -1;
        _col = -1;
        _index = -1;
    }
    return self;
}
static inline BOOL same_str(NSString *a, NSString *b) {
    return a == b || (a && b && [a isEqualToString:b]);
}

- (void)applyNode:(const zw_ax_node *)n {
    NSString *label = n->label_bytes ? [[NSString alloc] initWithBytes:n->label length:n->label_bytes encoding:NSUTF8StringEncoding] : @"";
    if (!label) label = @"";
    const BOOL isText = strcmp(n->role, "AXStaticText") == 0;
    NSString *role = [NSString stringWithUTF8String:n->role];
    if (!same_str(self.accessibilityRole, role)) self.accessibilityRole = role;
    NSString *subrole = n->subrole[0] ? [NSString stringWithUTF8String:n->subrole] : nil;
    if (!same_str(self.accessibilitySubrole, subrole)) self.accessibilitySubrole = subrole;
    if (!same_str(self.accessibilityLabel, label)) self.accessibilityLabel = label;
    NSString *title = isText ? nil : label;
    if (!same_str(self.accessibilityTitle, title)) self.accessibilityTitle = title;
    id nextVal = nil;
    if (n->value_kind == 1) {
        NSString *value = n->value_bytes ? [[NSString alloc] initWithBytes:n->value length:n->value_bytes encoding:NSUTF8StringEncoding] : @"";
        nextVal = value ? value : @"";
    } else if (n->value_kind == 2) {
        nextVal = @(n->number);
    }
    id curVal = self.accessibilityValue;
    if (curVal != nextVal && !(curVal && nextVal && [curVal isEqual:nextVal])) {
        self.accessibilityValue = nextVal;
    }
    const BOOL selected = (n->flags & ZW_AX_SELECTED) != 0;
    if (self.isAccessibilitySelected != selected) self.accessibilitySelected = selected;
    if (n->expanded) {
        const BOOL exp = n->expanded == 2;
        if (!_hasExpanded || self.isAccessibilityExpanded != exp) {
            _hasExpanded = YES;
            self.accessibilityExpanded = exp;
        }
    }
    _enabledState = (n->flags & ZW_AX_ENABLED) != 0;
    _focused = (n->flags & ZW_AX_FOCUSED) != 0;
    _rect = n->frame;
    NSRange sel = n->sel_loc == ZW_NO_RANGE ? NSMakeRange(NSNotFound, 0) : NSMakeRange(n->sel_loc, n->sel_len);
    if (!NSEqualRanges(sel, _selRange)) _selChanged = YES;
    _selRange = sel;
    _text = (n->value_kind == 1 && [nextVal isKindOfClass:[NSString class]]) ? (NSString *)nextVal : nil;
    _index = n->index;
    if (self.accessibilityRowCount != (NSInteger)n->row_count) self.accessibilityRowCount = n->row_count;
    if (self.accessibilityColumnCount != (NSInteger)n->col_count) self.accessibilityColumnCount = n->col_count;
    _row = n->row;
    _col = n->col;
    if (n->linked_count == 0) {
        _linked = nil;
    } else {
        NSMutableArray<NSNumber *> *linked = [NSMutableArray arrayWithCapacity:n->linked_count];
        for (uint32_t i = 0; i < n->linked_count; i++) [linked addObject:@(n->linked[i])];
        _linked = linked;
    }
}
- (BOOL)takeSelectionChanged {
    const BOOL changed = _selChanged;
    _selChanged = NO;
    return changed;
}
// Selectable text: the static text element says what is selected in it (VoiceOver reads AXSelectedText and AXSelectedTextRange of the focused element).
- (NSRange)accessibilitySelectedTextRange {
    return _view && _text && _selRange.location != NSNotFound && NSMaxRange(_selRange) <= _text.length ? _selRange : NSMakeRange(NSNotFound, 0);
}
- (NSString *)accessibilitySelectedText {
    NSRange r = [self accessibilitySelectedTextRange];
    return r.location == NSNotFound ? @"" : [_text substringWithRange:r];
}
- (NSInteger)accessibilityNumberOfCharacters { return _view && _text ? (NSInteger)_text.length : 0; }
- (NSRange)accessibilityVisibleCharacterRange { return _view && _text ? NSMakeRange(0, _text.length) : NSMakeRange(0, 0); }
- (BOOL)isNode:(uint32_t)node generation:(uint32_t)generation { return _view && _node == node && _generation == generation; }
- (void)addNodeChild:(ZrNodeElement *)child { [_nodeChildren addObject:child]; }
// observe v35: aria-controls (AXLinkedUIElements), the rows of a table through its row groups (AXRows), the selected options or tabs of a list
// (AXSelectedChildren), a cell's row and column (AXRowIndexRange / AXColumnIndexRange). Each follows native at the query, like the children.
- (NSArray *)accessibilityLinkedUIElements {
    NSView<ZrAxHost> *v = _view;
    if (!v || _linked.count == 0) return @[];
    NSMutableArray *out = [NSMutableArray array];
    for (NSNumber *n in _linked) {
        ZrNodeElement *e = [v nodeElementWithId:n.unsignedIntValue];
        if (e) [out addObject:e];
    }
    return out;
}
static void collect_rows(NSArray *kids, NSMutableArray *out) {
    for (NSAccessibilityElement *k in kids) {
        if ([k.accessibilityRole isEqualToString:NSAccessibilityRowRole]) [out addObject:k];
        else if ([k.accessibilityRole isEqualToString:NSAccessibilityGroupRole] && k.accessibilitySubrole == nil) collect_rows([k accessibilityChildren], out);
    }
}
- (NSArray *)accessibilityRows {
    if (!_view || ![self.accessibilityRole isEqualToString:NSAccessibilityTableRole]) return nil;
    NSMutableArray *rows = [NSMutableArray array];
    collect_rows(_nodeChildren, rows);
    return rows;
}
- (NSArray *)accessibilitySelectedChildren {
    if (!_view) return nil;
    NSString *role = self.accessibilityRole;
    if (![role isEqualToString:NSAccessibilityListRole] && ![role isEqualToString:NSAccessibilityTabGroupRole] && ![role isEqualToString:NSAccessibilityTableRole]) return nil;
    NSMutableArray *out = [NSMutableArray array];
    for (ZrNodeElement *k in _nodeChildren) if (k.isAccessibilitySelected) [out addObject:k];
    return out;
}
- (NSInteger)axIndex { return _view ? _index : -1; }
- (NSInteger)accessibilityIndex { return _view && _index >= 0 ? _index : 0; }
- (NSRange)accessibilityRowIndexRange { return _view && _row >= 0 ? NSMakeRange((NSUInteger)_row, 1) : NSMakeRange(NSNotFound, 0); }
- (NSRange)accessibilityColumnIndexRange { return _view && _col >= 0 ? NSMakeRange((NSUInteger)_col, 1) : NSMakeRange(NSNotFound, 0); }
- (void)addLinkChild:(NSAccessibilityElement *)link { [_linkChildren addObject:link]; }
- (void)resetNodeChildren {
    [_nodeChildren removeAllObjects];
}
- (void)resetLinkChildren {
    [_linkChildren removeAllObjects];
}
- (NSArray *)nodeChildren { return _nodeChildren; }
- (void)invalidate {
    _view = nil;
    [_nodeChildren removeAllObjects];
    [_linkChildren removeAllObjects];
    self.accessibilityParent = nil;
    _focused = NO;
    _enabledState = NO;
    _hasExpanded = NO;
    _rect = (zw_rect){0, 0, 0, 0};
    _selRange = NSMakeRange(NSNotFound, 0);
    _text = nil;
    _selChanged = NO;
    _linked = nil;
    _row = -1;
    _col = -1;
    _index = -1;
}
- (NSRect)accessibilityFrame {
    NSView<ZrAxHost> *v = _view;
    return v && v.window ? [v screenRectOfViewRect:_rect] : NSZeroRect;
}
- (NSPoint)accessibilityActivationPoint {
    NSRect f = [self accessibilityFrame];
    return NSMakePoint(NSMidX(f), NSMidY(f));
}
- (NSArray *)accessibilityChildren {
    NSView<ZrAxHost> *v = _view;
    id wvChild = (v && [v respondsToSelector:@selector(webviewChildForNode:generation:)])
        ? [v webviewChildForNode:_node generation:_generation]
        : nil;
    if (!wvChild && _nodeChildren.count == 0 && _linkChildren.count == 0) return @[];
    NSMutableArray *all = [NSMutableArray arrayWithArray:_nodeChildren];
    [all addObjectsFromArray:_linkChildren];
    if (wvChild) [all addObject:wvChild];
    return all;
}
- (BOOL)isAccessibilityEnabled { return _view && _enabledState; }
- (BOOL)isAccessibilityFocused { return _view && _focused; }
- (void)setAccessibilityFocused:(BOOL)focused {
    NSView<ZrAxHost> *v = _view;
    if (focused && v) [v axAct:_node generation:_generation action:ZW_AX_ACTION_FOCUS];
}
- (BOOL)accessibilityPerformPress {
    NSView<ZrAxHost> *v = _view;
    return v && _enabledState ? [v axAct:_node generation:_generation action:ZW_AX_ACTION_PRESS] : NO;
}
@end
