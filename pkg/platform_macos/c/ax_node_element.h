// R8d node elements (see window.m): the accessibility element of one semantic node, and what it asks of the view that owns it. Split from window.m so the
// view file stays within its size ceiling; main thread only, ARC.
#pragma once
#import <AppKit/AppKit.h>
#include "window.h"

@class ZrNodeElement;

/// What a node element asks of its view (ZrView conforms): actions, the screen rect of a view rect, the element of an element id.
@protocol ZrAxHost <NSObject>
- (BOOL)axAct:(uint32_t)node generation:(uint32_t)generation action:(uint32_t)action;
- (NSRect)screenRectOfViewRect:(zw_rect)r;
- (ZrNodeElement *)nodeElementWithId:(uint32_t)element;
@optional
- (id)webviewChildForNode:(uint32_t)node generation:(uint32_t)generation;
@end

// One semantic node of the window as an accessibility element (R8d; core/ax_elements.zig decides what each property is). The element is kept by the view while
// its node stays in the tree (keyed by the element id native hands out), so a client keeps its reference; role, title, value, state, frame and children follow
// native at each query of the view's children. AXPress performs the node's `press`; setting AXFocused asks native to focus the node. A node that left the tree
// (or the closed window) invalidates its element: no parent, no children, no actions.
@interface ZrNodeElement : NSAccessibilityElement {
    __weak NSView<ZrAxHost> *_view;
    uint32_t _node, _generation;
    zw_rect _rect;           // view points, origin top left; the screen frame is derived at each query (the window may have moved)
    BOOL _focused, _enabledState, _hasExpanded;
    NSMutableArray *_nodeChildren;
    NSMutableArray *_linkChildren;
    NSRange _selRange;       // selectable text (input v22): the selected range of the element's text (UTF-16), location NSNotFound for none
    NSString *_text;         // the element's text (its AXValue string), what the selected range indexes
    BOOL _selChanged;        // the selected range moved since the last `takeSelectionChanged`
    NSArray<NSNumber *> *_linked; // observe v35: element ids of the aria-controls targets (AXLinkedUIElements), resolved at each query
    NSInteger _row, _col;    // a cell's 0-based row and column, -1 for none
    NSInteger _index;        // AXIndex of a set member or a table row, -1 for none
}
- (NSInteger)axIndex;
- (instancetype)initWithView:(NSView<ZrAxHost> *)view node:(uint32_t)node generation:(uint32_t)generation;
- (void)applyNode:(const zw_ax_node *)n;
- (BOOL)isNode:(uint32_t)node generation:(uint32_t)generation;
- (void)addNodeChild:(ZrNodeElement *)child;
- (void)addLinkChild:(NSAccessibilityElement *)link;
- (void)resetNodeChildren;
- (void)resetLinkChildren;
- (void)invalidate;
- (BOOL)takeSelectionChanged;
@property(readonly) NSArray *nodeChildren;
@end
