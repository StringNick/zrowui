// ---- AI0c native automation indicator
// A red strip at the top of the content, drawn and owned by the native side (TypeScript can neither create nor hide it). It never takes a click:
// hitTest returns nil so the view underneath keeps receiving the pointer.
@interface ZrAutomationBadge : NSView
@end
@implementation ZrAutomationBadge
- (NSView *)hitTest:(NSPoint)point {
    (void)point;
    return nil;
}
@end

// ---- frame timing log
// The log itself lives in platform/posix/framelog.zig (ZROWUI_FRAME_LOG; every window, written while the app runs). The window only says which display
// link tick it is handling.
void zw_tick_times(zw_id id, double *timestamp, double *target, double *duration) {
    ZrWin *w = lookup(id);
    *timestamp = w ? w->tick_ts : 0;
    *target = w ? w->tick_target : 0;
    *duration = w ? w->tick_dur : 0;
}

static CAMetalLayer *metal_layer(ZrWin *w);
static void sync_size(ZrWin *w, bool live);
static void request_close_main(ZrWin *w);
static void flyout_dismiss(ZrWin *w);
static bool window_is_key(ZrWin *w);

// ZrView declaration moved to window_internal.h (shared with window_dragout.m category).

// An interactive rich-text fragment as an accessibility child. Native fragments carry their owner/child generations, revision and stable ID;
// legacy links retain their table generation and ordinal. A replaced revision produces a new object, so an old reference cannot activate a reused ID.
@interface ZrLinkElement : NSAccessibilityElement {
    __weak ZrView *_view;
    uint32_t _node, _generation, _table, _link, _child, _childGeneration, _stableId;
    BOOL _enabledState;
    BOOL _hasNativeActivation;
    NSPoint _nativeActivation;
}
- (instancetype)initWithView:(ZrView *)view node:(uint32_t)node generation:(uint32_t)generation table:(uint32_t)table link:(uint32_t)link child:(uint32_t)child childGeneration:(uint32_t)childGeneration stableId:(uint32_t)stableId;
- (uint32_t)node;
- (uint32_t)nodeGeneration;
- (void)setEnabledState:(BOOL)enabled;
- (void)setNativeActivation:(NSPoint)point available:(BOOL)available;
@end

@implementation ZrLinkElement
- (instancetype)initWithView:(ZrView *)view node:(uint32_t)node generation:(uint32_t)generation table:(uint32_t)table link:(uint32_t)link child:(uint32_t)child childGeneration:(uint32_t)childGeneration stableId:(uint32_t)stableId {
    self = [super init];
    if (self) {
        _view = view;
        _node = node;
        _generation = generation;
        _table = table;
        _link = link;
        _child = child;
        _childGeneration = childGeneration;
        _stableId = stableId;
        _enabledState = YES;
    }
    return self;
}
- (BOOL)accessibilityPerformPress {
    ZrView *v = _view;
    if (!v || !_enabledState) return NO;
    if (_stableId) return [v pressText:_node generation:_generation child:_child childGeneration:_childGeneration revision:_table stableId:_stableId];
    return [v pressLink:_node generation:_generation tableGeneration:_table link:_link];
}
- (uint32_t)node { return _node; }
- (uint32_t)nodeGeneration { return _generation; }
- (void)setEnabledState:(BOOL)enabled { _enabledState = enabled; }
- (BOOL)isAccessibilityEnabled { return _view && _enabledState; }
- (void)setNativeActivation:(NSPoint)point available:(BOOL)available { _nativeActivation = point; _hasNativeActivation = available; }
- (NSPoint)accessibilityActivationPoint { return _hasNativeActivation ? _nativeActivation : [super accessibilityActivationPoint]; }
@end


static inline uint32_t modifiers_of(NSEventModifierFlags f) { return zw_modifiers_of(f); }
static inline uint64_t timestamp_ns(NSEvent *e) { return zw_timestamp_ns(e); }

// AppKit nonprecise scrollingDelta is in lines, not raw notches. This is a UI
// policy in logical points; precise points and the user's inversion are already applied.
static const double wheel_line_points = 40;
static int wheel_normalize(double x, double y, double dx, double dy, int precise, zw_wheel *out) {
    const double unit = precise ? 1 : wheel_line_points;
    dx *= -unit;
    dy *= -unit;
    if (!isfinite(x) || !isfinite(y) || !isfinite(dx) || !isfinite(dy) ||
        fabs(x) > FLT_MAX || fabs(y) > FLT_MAX || fabs(dx) > FLT_MAX || fabs(dy) > FLT_MAX) return 0;
    memset(out, 0, sizeof *out);
    out->x = (float)x; out->y = (float)y;
    out->dx = (float)dx; out->dy = (float)dy;
    out->flags = precise ? ZW_WHEEL_PRECISE : 0;
    return 1;
}
#ifdef ZR_TEST_HOOKS
int zw_test_wheel_normalize(double x, double y, double dx, double dy, int precise, zw_wheel *out) {
    return wheel_normalize(x, y, dx, dy, precise, out);
}
#endif
static inline uint32_t wheel_phase(NSEventPhase phase) { return zw_wheel_phase(phase); }

static void copy_chars(char out[16], NSString *s) {
    out[0] = 0;
    if (s && ![s getCString:out maxLength:16 encoding:NSUTF8StringEncoding]) out[0] = 0;
}

@implementation ZrView
#if defined(__MAC_27_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_27_0
// The view fills the window, so a corner concentric with its container is the window's own (zw_corner_radius).
- (NSViewCornerConfiguration *)cornerConfiguration API_AVAILABLE(macos(27.0)) {
    return [NSViewCornerConfiguration configurationWithRadius:NSViewCornerRadius.containerConcentricRadius];
}
- (void)viewDidChangeEffectiveCornerRadii API_AVAILABLE(macos(27.0)) {
    [super viewDidChangeEffectiveCornerRadii];
    notify_state(_win);
}
#endif
- (BOOL)zrCanCompose {
    ZrWin *w = _win;
    if (!w || !w->ready || w->webview_count || w->window.inLiveResize) return NO;
    // Stay on ZrComposition even if another window transiently occludes us: falling back to
    // CAMetalLayer nextDrawable allocates a second 2-3x full-window IOSurface pool (~26-40 MB)
    // that CAMetalLayer retains for the window's lifetime. zrReportOnRefresh already checks
    // occlusionState directly so presentation reporting never stalls while occluded.
    return !w->hidden || !w->shown_once;
}
- (BOOL)zrWindowHidden {
    return !_win || _win->hidden;
}
- (double)zrFramePeriod { return _win ? _win->tick_period : 0; }
- (void)zrSetSeqReport:(ZrDisplaySeqReport)report {
    if (!report) {
        if (_displaySeqReport) {
            ZrDisplaySeqReport oldSeq = _displaySeqReport;
            _displaySeqReport = nil;
            for (uint32_t k = 0; k < _displayReportCount; ++k) {
                uint32_t idx = (_displayReportHead + k) % ZR_DISPLAY_REPORT_CAP;
                if (!_displayReports[idx]) oldSeq(_displayReportSeqs[idx], 0);
            }
        }
        return;
    }
    _displaySeqReport = report;
}
- (void)zrReportSeqOnRefresh:(uint32_t)seq {
    ZrWin *w = _win;
    if (!_displaySeqReport) return;
    if (w && (w->hidden || (w->window.occlusionState & NSWindowOcclusionStateVisible) == 0)) {
        _displaySeqReport(seq, 0);
        return;
    }
    if (_displayReportCount == ZR_DISPLAY_REPORT_CAP) {
        uint32_t head = _displayReportHead;
        ZrDisplayReport dropped = _displayReports[head];
        uint32_t droppedSeq = _displayReportSeqs[head];
        _displayReports[head] = nil;
        _displayReportHead = (head + 1) % ZR_DISPLAY_REPORT_CAP;
        _displayReportCount--;
        if (dropped) dropped(0);
        else if (_displaySeqReport) _displaySeqReport(droppedSeq, 0);
    }
    uint32_t tail = (_displayReportHead + _displayReportCount) % ZR_DISPLAY_REPORT_CAP;
    _displayReports[tail] = nil;
    _displayReportSeqs[tail] = seq;
    _displayPublishedAt[tail] = CACurrentMediaTime();
    _displayReportCount++;
    if (w) {
        CADisplayLink *link = ensure_display_link(w);
        if (link) link.paused = NO;
    }
}
- (void)zrReportOnRefresh:(ZrDisplayReport)report {
    ZrWin *w = _win;
    if (!report) {
        ZrDisplaySeqReport oldSeq = _displaySeqReport;
        _displaySeqReport = nil;
        for (uint32_t k = 0; k < _displayReportCount; ++k) {
            uint32_t idx = (_displayReportHead + k) % ZR_DISPLAY_REPORT_CAP;
            ZrDisplayReport old = _displayReports[idx];
            uint32_t seq = _displayReportSeqs[idx];
            _displayReports[idx] = nil;
            if (old) old(0);
            else if (oldSeq) oldSeq(seq, 0);
        }
        _displayReportHead = 0;
        _displayReportCount = 0;
        if (w && w->link) w->link.paused = w->paused;
        return;
    }
    if (w && (w->hidden || (w->window.occlusionState & NSWindowOcclusionStateVisible) == 0)) {
        report(0);
        return;
    }
    if (_displayReportCount == ZR_DISPLAY_REPORT_CAP) {
        uint32_t head = _displayReportHead;
        ZrDisplayReport dropped = _displayReports[head];
        uint32_t droppedSeq = _displayReportSeqs[head];
        _displayReports[head] = nil;
        _displayReportHead = (head + 1) % ZR_DISPLAY_REPORT_CAP;
        _displayReportCount--;
        if (dropped) dropped(0);
        else if (_displaySeqReport) _displaySeqReport(droppedSeq, 0);
    }
    uint32_t tail = (_displayReportHead + _displayReportCount) % ZR_DISPLAY_REPORT_CAP;
    _displayReports[tail] = report;
    _displayPublishedAt[tail] = CACurrentMediaTime();
    _displayReportCount++;
    if (w) {
        CADisplayLink *link = ensure_display_link(w);
        if (link) link.paused = NO;
    }
}
// OS drag destination methods implemented in window_dragout.m (@implementation ZrView (DragOut)).
- (BOOL)wantsPeriodicDraggingUpdates { return NO; }
// ZW1: the view is never a window-drag handle by itself. NSView answers YES here for a non-opaque view, and in the title bar area of a full-size
// content window AppKit then moves the window on a press that lands on the view, whatever sits under the pointer (a tab, a button): the
// application's own decision (`window_drag`, performWindowDragWithEvent: in deliverMouse) is the only way the window moves.
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    (void)event;
    return YES;  // a click that activates the window is also a press
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_track) [self removeTrackingArea:_track];
    _track = [[NSTrackingArea alloc] initWithRect:self.bounds
                                          options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                                  NSTrackingActiveAlways | NSTrackingInVisibleRect
                                            owner:self
                                         userInfo:nil];
    [self addTrackingArea:_track];
}

// AppKit's deviceID is shared by tablet-point and proximity events. Only
// proximity carries pointingDeviceType. Share the bounded cache across views:
// a tool can enter over one window and subsequently press in another.
typedef struct {
    NSUInteger device;
    NSPointingDeviceType type;
    BOOL active;
} ZrTabletDevice;
static ZrTabletDevice tabletDevices[16];
static size_t nextTabletDevice;

static void tablet_proximity(NSEvent *e) {
    const NSUInteger device = e.deviceID;
    ZrTabletDevice *slot = NULL;
    for (size_t i = 0; i < sizeof tabletDevices / sizeof *tabletDevices; i++) {
        ZrTabletDevice *entry = &tabletDevices[i];
        if (entry->active && entry->device == device) { slot = entry; break; }
        if (!entry->active && !slot) slot = entry;
    }
    if (e.isEnteringProximity) {
        if (!slot) slot = &tabletDevices[nextTabletDevice++ % (sizeof tabletDevices / sizeof *tabletDevices)];
        *slot = (ZrTabletDevice){ device, e.pointingDeviceType, YES };
    } else if (slot && slot->active) {
        slot->active = NO;
    }
}

- (void)tabletProximity:(NSEvent *)e { tablet_proximity(e); }

static uint32_t tablet_pointer_type(NSPointingDeviceType tool) {
    return tool == NSPointingDeviceTypeCursor ? ZW_POINTER_MOUSE : ZW_POINTER_PEN;
}

static uint32_t mouse_device(NSEvent *e) {
    switch (e.type) {
        case NSEventTypeMouseMoved:
        case NSEventTypeLeftMouseDown: case NSEventTypeLeftMouseUp: case NSEventTypeLeftMouseDragged:
        case NSEventTypeRightMouseDown: case NSEventTypeRightMouseUp: case NSEventTypeRightMouseDragged:
        case NSEventTypeOtherMouseDown: case NSEventTypeOtherMouseUp: case NSEventTypeOtherMouseDragged:
            if (e.subtype == NSEventSubtypeTabletProximity) {
                tablet_proximity(e);
                return tablet_pointer_type(e.pointingDeviceType);
            }
            if (e.subtype == NSEventSubtypeTabletPoint) {
                const NSUInteger device = e.deviceID;
                for (size_t i = 0; i < sizeof tabletDevices / sizeof *tabletDevices; i++) {
                    const ZrTabletDevice *entry = &tabletDevices[i];
                    if (entry->active && entry->device == device) {
                        return tablet_pointer_type(entry->type);
                    }
                }
                // Proximity can begin outside this app. Do not mistake a
                // tablet point for a physical mouse if AppKit missed the enter.
                return ZW_POINTER_PEN;
            }
            break;
        default: break; // tracking events do not expose tablet data
    }
    return ZW_POINTER_MOUSE;
}

// Core pairs logical buttons. Keep the physical source through its up, even
// after the other source has replaced it and released the logical button.
static bool map_mouse_button(ZrSecondaryButtons *s, uint32_t *button, bool down, bool control) {
    const bool right = *button == 1;
    ZrSecondaryPress *press = right ? &s->right : &s->control_left;
    ZrSecondaryPress *other = right ? &s->control_left : &s->right;
    if (!right && (down ? !control : *press == ZR_SECONDARY_IDLE)) {
        *press = ZR_SECONDARY_IDLE;
        return true;
    }
    if (down) {
        *press = ZR_SECONDARY_OWNER;
        if (*other == ZR_SECONDARY_OWNER) *other = ZR_SECONDARY_DISPLACED;
    } else {
        const ZrSecondaryPress released = *press;
        *press = ZR_SECONDARY_IDLE;
        if (released != ZR_SECONDARY_OWNER) return false;
    }
    *button = 1;
    return true;
}

- (void)deliverMouse:(NSEvent *)e kind:(uint32_t)kind button:(uint32_t)button {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.on_input) return;
    if (w->test_input && e.eventNumber != ZW_SYNTH_EVENT_NUMBER) return;
    const uint32_t device = mouse_device(e);
    if (e.type == NSEventTypeLeftMouseDown || e.type == NSEventTypeLeftMouseUp ||
        e.type == NSEventTypeRightMouseDown || e.type == NSEventTypeRightMouseUp) {
        if (!map_mouse_button(&_secondaryButtons[device], &button, kind == ZW_IN_DOWN,
                              (e.modifierFlags & NSEventModifierFlagControl) != 0)) return;
    }
    if (kind == ZW_IN_MOVE) {
        // AppKit can hand one mouse-moved event to the view twice (once for the hit-tested view, once for the tracking area's owner).
        // The same timestamp at the same place is the same event: deliver it once.
        if (e.timestamp == _lastMoveTs && NSEqualPoints(e.locationInWindow, _lastMoveAt)) return;
        _lastMoveTs = e.timestamp;
        _lastMoveAt = e.locationInWindow;
    }
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    zw_input in;
    memset(&in, 0, sizeof in);
    in.kind = kind;
    if (kind == ZW_IN_MOVE) {
        switch (e.type) {
        case NSEventTypeMouseMoved: in.move_kind = ZW_MOVE_ORDINARY; break;
        // A tracking-area enter can arrive with a button down (a drag coming back into the window): it proves nothing about the buttons.
        case NSEventTypeMouseEntered: in.move_kind = [NSEvent pressedMouseButtons] == 0 ? ZW_MOVE_ORDINARY : 0; break;
        case NSEventTypeLeftMouseDragged: in.move_kind = ZW_MOVE_PRIMARY_DRAG; break;
        case NSEventTypeRightMouseDragged: case NSEventTypeOtherMouseDragged: in.move_kind = ZW_MOVE_OTHER_DRAG; break;
        default: break;
        }
    }
    in.button = button;
    in.pointer_type = device;
    in.x = (float)p.x;
    in.y = (float)(self.bounds.size.height - p.y);
    in.modifiers = modifiers_of(e.modifierFlags);
    if (kind == ZW_IN_DOWN || kind == ZW_IN_UP) in.click_count = (uint32_t)MAX(e.clickCount, 0);  // clickCount raises for other kinds
    in.timestamp_ns = timestamp_ns(e);
    if (e == w->scripted_mouse) in.provenance = ZW_INPUT_SCRIPTED;
    // ZW1: a left press in a window-drag region moves the window with AppKit's own drag (it runs the window server's move, snapping included);
    // a double click there performs the system action. Neither is the application's press, and the release that ends the gesture is not
    // either. The next press starts afresh, so a gesture whose release AppKit kept cannot swallow a later one.
    if (kind == ZW_IN_DOWN) {
        w->drag_gesture = NO;
        w->last_press = button == 0 && e.type == NSEventTypeLeftMouseDown ? e : nil;
        if (button == 0 && w->host.window_drag && w->host.window_drag(w->host.user, in.x, in.y)) {
            w->drag_gesture = YES;
            if (e.clickCount == 2) double_click_action(w->window);
            else [w->window performWindowDragWithEvent:e];
            return;
        }
    } else if (kind == ZW_IN_UP && w->drag_gesture) {
        w->drag_gesture = NO;
        return;
    }
    if (kind == ZW_IN_UP && button == 1 && e.type != NSEventTypeOtherMouseUp && w->host.on_secondary_up) {
        if (w->host.on_secondary_up(w->host.user, &in) == 1) [self showSelectionMenu:e];
        return;
    }
    w->host.on_input(w->host.user, &in);
}
// Control-left can take secondary independently on each pointer device.
- (void)mouseDown:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_DOWN button:0]; }
- (void)mouseUp:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_UP button:0]; }
- (void)rightMouseDown:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_DOWN button:1]; }
- (void)rightMouseUp:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_UP button:1]; }
- (void)showSelectionMenu:(NSEvent *)e {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.selection_menu || (w->test_input && w->synth_depth == 0)) return;
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    const float x = (float)p.x, y = (float)(self.bounds.size.height - p.y);
    uint32_t owner[2] = {0, 0};
    if (!w->host.selection_menu(w->host.user, x, y, 0, owner)) return;
    // Through the popup registry (inspect v13): the menu opens on a later turn of the run loop, never inside this mouse-up, so a synthesized right
    // click answers and the menu is listed by the inspector's `modals` and answered by `modalAnswer` like any context menu. Its Copy revalidates at
    // the same point; a window closed meanwhile cancels the popup (zs_popups_window_closing) and the record is looked up again anyway.
    const zw_id wid = w->id;
    const int rc = zs_menu_popup_native(self, x, y, @[ @"Copy" ], owner[0], owner[1], ^(int32_t status, uint32_t item) {
        ZrWin *cur = lookup(wid);
        if (status == ZS_OK && item == 1 && cur && cur->ready && cur->host.selection_menu) cur->host.selection_menu(cur->host.user, x, y, 1, NULL);
    });
    if (rc != ZS_UNAVAILABLE) return;
    // No platform services (a window without the app's services): AppKit's own tracking, inside this event, as before.
    zw_pointer_cancel(wid);
    if (!lookup(wid)) return;
    _selectionMenuAt = NSMakePoint(x, y);
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:@"Copy" action:@selector(copySelectionFromMenu:) keyEquivalent:@""];
    item.target = self;
    [menu addItem:item];
    [menu popUpMenuPositioningItem:nil atLocation:p inView:self];
}
- (void)copySelectionFromMenu:(id)sender {
    (void)sender;
    ZrWin *w = _win;
    if (w && w->ready && w->host.selection_menu) w->host.selection_menu(w->host.user, (float)_selectionMenuAt.x, (float)_selectionMenuAt.y, 1, NULL);
}
- (void)otherMouseDown:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_DOWN button:(uint32_t)e.buttonNumber]; }
- (void)otherMouseUp:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_UP button:(uint32_t)e.buttonNumber]; }
// Moves/drags pass button 0: core derives held mask (incl. Control-click -> bit 1) from presses seen (input.zig `held`).
- (void)mouseMoved:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_MOVE button:0]; }
- (void)mouseDragged:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_MOVE button:0]; }
- (void)rightMouseDragged:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_MOVE button:0]; }
- (void)otherMouseDragged:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_MOVE button:0]; }
- (void)mouseEntered:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_MOVE button:0]; }
- (void)mouseExited:(NSEvent *)e { [self deliverMouse:e kind:ZW_IN_EXIT button:0]; }
- (void)scrollWheel:(NSEvent *)e {
    [self deliverWheel:e deltaX:e.scrollingDeltaX deltaY:e.scrollingDeltaY];
}
- (void)deliverWheel:(NSEvent *)e deltaX:(double)dx deltaY:(double)dy {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.on_wheel) return;
    if (w->test_input && w->synth_depth == 0) return;
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    zw_wheel in;
    if (!wheel_normalize(p.x, self.bounds.size.height - p.y, dx, dy,
                         e.hasPreciseScrollingDeltas, &in)) return;
    const double stamp = e.timestamp * 1e9;
    if (!(stamp >= 0 && stamp < 0x1p64)) return;
    in.modifiers = modifiers_of(e.modifierFlags);
    in.timestamp_ns = (uint64_t)stamp;
    in.phase = wheel_phase(e.phase);
    in.momentum_phase = wheel_phase(e.momentumPhase);
    w->host.on_wheel(w->host.user, &in);
}
- (void)magnifyWithEvent:(NSEvent *)e {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.on_magnify) return;
    if (w->test_input && w->synth_depth == 0) return;
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    const double x = p.x, y = self.bounds.size.height - p.y, m = e.magnification;
    const double stamp = e.timestamp * 1e9;
    if (!isfinite(x) || !isfinite(y) || !isfinite(m) || fabs(x) > FLT_MAX || fabs(y) > FLT_MAX || fabs(m) > FLT_MAX) return;
    if (!(stamp >= 0 && stamp < 0x1p64)) return;
    zw_magnify in;
    memset(&in, 0, sizeof in);
    in.x = (float)x; in.y = (float)y; in.magnification = (float)m;
    in.modifiers = modifiers_of(e.modifierFlags);
    in.timestamp_ns = (uint64_t)stamp;
    in.phase = wheel_phase(e.phase);
    w->host.on_magnify(w->host.user, &in);
}
- (void)fillKey:(NSEvent *)e kind:(uint32_t)kind into:(zw_input *)in {
    memset(in, 0, sizeof *in);
    in->kind = kind;
    in->modifiers = modifiers_of(e.modifierFlags);
    in->keycode = e.keyCode;
    in->timestamp_ns = timestamp_ns(e);
    // A press the inspector or a test window synthesized (the synthesizer's depth): the host's input method step may stand in for the system one.
    if (_win && _win->synth_depth != 0) in->provenance = ZW_INPUT_SCRIPTED;
    // Characters synthesized at no known key position: virtual key 0 routes them, the event names no key.
    if (_win && _win->synth_depth != 0 && e == _win->scripted_no_key) in->flags |= ZW_INF_NO_KEY;
    if (e.type != NSEventTypeFlagsChanged) {  // characters raises for flagsChanged
        in->repeat = e.isARepeat ? 1 : 0;
        copy_chars(in->chars, e.characters);
        copy_chars(in->plain, e.charactersIgnoringModifiers);
    }
}
// ---- the key route ----------------------------------------------------------------------------------------------------------------------------
// The routing order (composition guard, the field's Edit chords, the text owner, the input method, the consumed marks that pair a dropped press
// with its release, the command registry) is the HOST's: window.zig `Window.routeKey`, the function the headless test window calls too. This view
// only translates an NSEvent into a zw_input (key code, modifiers, characters, charactersIgnoringModifiers) and supplies the two steps only AppKit
// can take: the application menu and the input method. The host answers one packed word (ZW_KEY_* in window.h); the view traces it and, for a key
// equivalent, returns it to AppKit.
typedef struct { __unsafe_unretained ZrView *view; __unsafe_unretained NSEvent *event; } ZrKeyStep;
static int zr_key_menu(void *user, const zw_input *in) {
    (void)in;
    ZrKeyStep *s = (ZrKeyStep *)user;
    return NSApp.mainMenu ? [NSApp.mainMenu performKeyEquivalent:s->event] : NO;
}
static int zr_key_ime(void *user, const zw_input *in) {
    (void)in;
    ZrKeyStep *s = (ZrKeyStep *)user;
    return [s->view imeUsedKey:s->event];
}
// The input method's turn for a key the field handed over (typed text, a dead key, a composition in progress). It answers through the
// NSTextInputClient methods below, which set the flags read here. 1: the key was used. 0: it was not. 2 (`ZW_IME_DORMANT`, a synthesized press
// only): the input method did nothing at all - NSTextInputContext serves the active first responder of the KEY window and answers NO without
// calling the client otherwise, and an inspector action window does not take key status. The host then runs its own input method step on the
// press (window.zig `imeStep`: the same host text calls a real keyboard would have caused), as it does for a headless window.
- (int)imeUsedKey:(NSEvent *)e {
    _inserted = _cmd_handled = _cmd_unhandled = NO;
    const BOOL handled = [self.inputContext handleEvent:e];
    kt("keyDown ime handled=%d inserted=%d cmd_handled=%d cmd_unhandled=%d", handled ? 1 : 0, _inserted ? 1 : 0, _cmd_handled ? 1 : 0, _cmd_unhandled ? 1 : 0);
    if (_inserted || _cmd_handled || (handled && !_cmd_unhandled)) return 1;
    if (!handled && !_cmd_unhandled && _win && _win->synth_depth != 0) return 2;
    return 0;
}
// Hands one event to the host's key route (the caller checked `_win` is ready) and returns its packed answer.
- (uint32_t)routeKey:(NSEvent *)e phase:(uint32_t)phase kind:(uint32_t)kind {
    ZrWin *w = _win;
    zw_input in;
    [self fillKey:e kind:kind into:&in];
    ZrKeyStep step = { self, e };
    const zw_key_platform plat = { &step, zr_key_menu, zr_key_ime };
    const uint32_t r = w->host.key_route(w->host.user, phase, &in, &plat, &w->host);
    kt("route phase=%u keycode=%u mods=%u chars=\"%s\" -> consumed=%u outcome=%u handler=%u", phase, in.keycode, in.modifiers, in.chars, ZW_KEY_CONSUMED(r), ZW_KEY_OUTCOME(r), ZW_KEY_HANDLER(r));
    return r;
}
// Inspector key-routing ring (ZR_TEST_HOOKS builds; recording only while the inspector's key_trace ring is enabled): one record per routed
// AppKit key event with its outcome and the handler that consumed it. The synthesized flag comes from the synthesizer's depth.
- (void)traceKey:(NSEvent *)e event:(uint8_t)event outcome:(uint8_t)outcome handler:(uint8_t)handler menu:(BOOL)menu {
#ifdef ZR_TEST_HOOKS
    if (!zw_key_ring_enabled()) return;
    ZrWin *w = _win;
    zw_input in;
    [self fillKey:e kind:ZW_IN_KEY_DOWN into:&in];
    const uint8_t flags = (uint8_t)((w && w->synth_depth != 0 ? ZW_KR_FLAG_SYNTHETIC : 0) | (menu ? ZW_KR_FLAG_MENU_EQUIVALENT : 0));
    zw_key_ring_record(event, outcome, handler, flags, (uint16_t)in.keycode, in.modifiers, in.chars, w ? (uint64_t)w->id : 0);
#else
    (void)e; (void)event; (void)outcome; (void)handler; (void)menu;
#endif
}
- (void)traceRouted:(NSEvent *)e event:(uint8_t)event result:(uint32_t)r {
    [self traceKey:e event:event outcome:(uint8_t)ZW_KEY_OUTCOME(r) handler:(uint8_t)ZW_KEY_HANDLER(r) menu:ZW_KEY_MENU(r) != 0];
}
// A key press. Without a focused text field it is the application's; with one, the host's route decides (see above).
- (void)keyDown:(NSEvent *)e {
    ZrWin *w = _win;
    kt_state("keyDown", self, w, e);
    if (!w || !w->ready) {
        kt("keyDown return not_ready");
        [self traceKey:e event:ZW_KR_EVENT_KEY_DOWN outcome:ZW_KR_OUTCOME_REFUSED handler:ZW_KR_HANDLER_NONE menu:NO];
        return;
    }
    if (w->test_input && w->synth_depth == 0) {
        kt("keyDown return test_input_physical");
        [self traceKey:e event:ZW_KR_EVENT_KEY_DOWN outcome:ZW_KR_OUTCOME_IGNORED handler:ZW_KR_HANDLER_NONE menu:NO];
        return;
    }
    // Flyout: Escape asks the application to close it (not while an input method is composing: Escape then cancels the composition).
    if (w->panel && e.keyCode == 0x35 && modifiers_of(e.modifierFlags) == 0 && ![self hasMarkedText]) {
        flyout_dismiss(w);
        return;
    }
    [self traceRouted:e event:ZW_KR_EVENT_KEY_DOWN result:[self routeKey:e phase:ZW_KEY_PHASE_DOWN kind:ZW_IN_KEY_DOWN]];
}
- (void)keyUp:(NSEvent *)e {
    kt_state("keyUp", self, _win, e);
    ZrWin *w = _win;
    if (!w || !w->ready || (w->test_input && w->synth_depth == 0)) {
        [self traceKey:e event:ZW_KR_EVENT_KEY_UP outcome:(!w || !w->ready) ? ZW_KR_OUTCOME_REFUSED : ZW_KR_OUTCOME_IGNORED handler:ZW_KR_HANDLER_NONE menu:NO];
        return;
    }
    [self traceRouted:e event:ZW_KR_EVENT_KEY_UP result:[self routeKey:e phase:ZW_KEY_PHASE_UP kind:ZW_IN_KEY_UP]];
}
// A whole press that AppKit does not split into performKeyEquivalent: then keyDown: (NSWindow drops Cmd+Tab before either; ZrWindow sendEvent:
// hands it here): the host's PRESS phase runs both steps in order.
- (void)routePress:(NSEvent *)e {
    ZrWin *w = _win;
    if (!w || !w->ready || (w->test_input && w->synth_depth == 0)) return;
    [self traceRouted:e event:ZW_KR_EVENT_KEY_DOWN result:[self routeKey:e phase:ZW_KEY_PHASE_PRESS kind:ZW_IN_KEY_DOWN]];
}
- (void)flagsChanged:(NSEvent *)e {
    kt_state("flagsChanged", self, _win, e);
    // A modifier key goes down when its flag is set after the change and up when it is clear.
    NSEventModifierFlags want = 0;
    switch (e.keyCode) {
    case 0x38: case 0x3c: want = NSEventModifierFlagShift; break;
    case 0x3b: case 0x3e: want = NSEventModifierFlagControl; break;
    case 0x3a: case 0x3d: want = NSEventModifierFlagOption; break;
    case 0x37: case 0x36: want = NSEventModifierFlagCommand; break;
    case 0x39: want = NSEventModifierFlagCapsLock; break;
    case 0x3f: want = NSEventModifierFlagFunction; break;
    default:
        kt("flagsChanged return unknown_keycode");
        [self traceKey:e event:ZW_KR_EVENT_FLAGS_CHANGED outcome:ZW_KR_OUTCOME_IGNORED handler:ZW_KR_HANDLER_NONE menu:NO];
        return;
    }
    ZrWin *w = _win;
    if (!w || !w->ready || (w->test_input && w->synth_depth == 0)) {
        [self traceKey:e event:ZW_KR_EVENT_FLAGS_CHANGED outcome:(!w || !w->ready) ? ZW_KR_OUTCOME_REFUSED : ZW_KR_OUTCOME_IGNORED handler:ZW_KR_HANDLER_NONE menu:NO];
        return;
    }
    kt("flagsChanged want=%llu down=%d", (unsigned long long)want, (e.modifierFlags & want) ? 1 : 0);
    [self traceRouted:e event:ZW_KR_EVENT_FLAGS_CHANGED result:[self routeKey:e phase:ZW_KEY_PHASE_FLAGS kind:(e.modifierFlags & want) ? ZW_IN_KEY_DOWN : ZW_IN_KEY_UP]];
}
- (CALayer *)makeBackingLayer {
    // AppKit keeps the view, its input and the system material. Metal and
    // IOSurface are siblings: transparent pixels must never reveal a stale
    // drawable left by startup, a readback or a live resize.
    CALayer *container = [CALayer layer];
    if (!_drawableLayer) {
        _drawableLayer = [CAMetalLayer layer];
        _drawableLayer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    }
    [_drawableLayer removeFromSuperlayer];
    [container addSublayer:_drawableLayer];
    return container;
}
- (BOOL)wantsUpdateLayer {
    return YES;
}
- (void)updateLayer {
    // The renderer owns the layer's contents; AppKit must not touch them.
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
// The key-equivalent phase: AppKit offers a key down to the content view before keyDown: (the SDK headers do not say which keys; the host's route
// has always run for every key down and each of its stages filters itself). The routing decisions, including the guard against a nested run loop
// (a menu action, a sheet) asking the main menu twice, are the host's (`Window.routeKey`); this view returns its answer to AppKit.
- (BOOL)performKeyEquivalent:(NSEvent *)e {
    ZrWin *w = _win;
    kt_state("performKeyEquivalent", self, w, e);
    if (!w || !w->ready || !w->window) {
        kt("perform return not_ready");
        [self traceKey:e event:ZW_KR_EVENT_PERFORM_KEY_EQUIVALENT outcome:ZW_KR_OUTCOME_REFUSED handler:ZW_KR_HANDLER_NONE menu:NO];
        return NO;
    }
    if (w->test_input && w->synth_depth == 0) {  // test-input windows take only synthesized keys: a physical chord is inert, menu included
        kt("perform return test_input_physical");
        [self traceKey:e event:ZW_KR_EVENT_PERFORM_KEY_EQUIVALENT outcome:ZW_KR_OUTCOME_IGNORED handler:ZW_KR_HANDLER_NONE menu:NO];
        return YES;
    }
    const uint32_t r = [self routeKey:e phase:ZW_KEY_PHASE_EQUIVALENT kind:e.type == NSEventTypeKeyDown ? ZW_IN_KEY_DOWN : ZW_IN_KEY_UP];
    [self traceRouted:e event:ZW_KR_EVENT_PERFORM_KEY_EQUIVALENT result:r];
    kt("perform return handled=%u", ZW_KEY_CONSUMED(r));
    return ZW_KEY_CONSUMED(r) != 0;
}
- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    if (_win) sync_size(_win, _win->live);
}
// TL1: the appearance (light or dark, the accent or the contrast) can move the title bar's buttons: the chrome is reported again.
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    if (_win) notify_state(_win);
}
- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    if (_win) sync_size(_win, _win->live);
}
- (void)viewWillStartLiveResize {
    [super viewWillStartLiveResize];
    if (_win) _win->live = true;
}
- (void)viewDidEndLiveResize {
    [super viewDidEndLiveResize];
    if (!_win) return;
    _win->live = false;
    sync_size(_win, false);  // one more display-link frame at the final size
}

// ---- the mouse cursor: one rectangle over the whole view with the cursor the host chose (zw_set_cursor), as AppKit applications that draw their
// own content do; AppKit re-applies it whenever it resets the cursor, and the rects are rebuilt (invalidateCursorRectsForView) when the choice changes.
// The cursor kinds of zw_set_cursor: the numbering of ext/attachments.zig (Cursor), append only. Unknown kinds show the arrow.
static NSCursor *zw_nscursor(int kind) {
    switch (kind) {
        case 1: return [NSCursor IBeamCursor];                 // text
        case 2: return [NSCursor pointingHandCursor];          // pointer
        case 3: return [NSCursor crosshairCursor];             // crosshair
        case 4: return [NSCursor operationNotAllowedCursor];   // not_allowed
        case 5: return [NSCursor openHandCursor];              // grab
        case 6: return [NSCursor closedHandCursor];            // grabbing
        case 7: return [NSCursor resizeLeftRightCursor];       // resize_ew
        case 8: return [NSCursor resizeUpDownCursor];          // resize_ns
        case 9: return [NSCursor resizeLeftCursor];            // resize_w
        case 10: return [NSCursor resizeRightCursor];          // resize_e
        case 11: return [NSCursor resizeUpCursor];             // resize_n
        case 12: return [NSCursor resizeDownCursor];           // resize_s
        default: return [NSCursor arrowCursor];                // default
    }
}
#define ZW_CURSOR_LAST 12

- (void)resetCursorRects {
    ZrWin *w = _win;
    if (w) w->cursor_resets++;
    [self addCursorRect:self.bounds cursor:zw_nscursor(w ? w->cursor : 0)];
}

// ---- NSTextInputClient (docs/decisions/text-input.md decision 5). The document the input method sees is the focused text field's, with the marked
// text spliced in (core/text_input.zig `doc*`); every answer comes from native state, synchronously. Without a focused field the view is no text
// client: ranges are NSNotFound and text is refused.
- (BOOL)textActive {
    ZrWin *w = _win;
    return w && w->ready && w->host.text_state && (w->host.text_state(w->host.user) & ZW_TS_ACTIVE);
}
static NSData *utf8_of(id string) {
    NSString *s = [string isKindOfClass:[NSAttributedString class]] ? [(NSAttributedString *)string string] : string;
    if (![s isKindOfClass:[NSString class]]) return nil;
    return [s dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];  // a lone surrogate becomes a replacement, never invalid UTF-8
}
static uint32_t loc_of(NSRange r) { return (r.location == NSNotFound || r.location >= ZW_NO_RANGE) ? ZW_NO_RANGE : (uint32_t)r.location; }
static uint32_t len_of(NSRange r) { return r.length >= ZW_NO_RANGE ? ZW_NO_RANGE - 1 : (uint32_t)r.length; }
- (void)insertText:(id)string replacementRange:(NSRange)range {
    ZrWin *w = _win;
    NSData *d = utf8_of(string);
    if (!d || ![self textActive] || !w->host.text_insert) return;
    _inserted = YES;
    w->host.text_insert(w->host.user, d.bytes, (uint32_t)MIN(d.length, (NSUInteger)0xFFFFFF00u), loc_of(range), len_of(range));
}
- (void)setMarkedText:(id)string selectedRange:(NSRange)selected replacementRange:(NSRange)range {
    ZrWin *w = _win;
    NSData *d = utf8_of(string);
    if (!d || ![self textActive] || !w->host.text_mark) return;
    _inserted = YES;
    w->host.text_mark(w->host.user, d.bytes, (uint32_t)MIN(d.length, (NSUInteger)0xFFFFFF00u), loc_of(selected) == ZW_NO_RANGE ? 0 : loc_of(selected), len_of(selected), loc_of(range), len_of(range));
}
- (void)unmarkText {
    ZrWin *w = _win;
    if (![self textActive] || !w->host.text_unmark) return;
    _inserted = YES;
    w->host.text_unmark(w->host.user);
}
- (NSRange)selectedRange {
    ZrWin *w = _win;
    if (![self textActive] || !w->host.text_selected) return NSMakeRange(NSNotFound, 0);
    uint32_t loc = 0, len = 0;
    w->host.text_selected(w->host.user, &loc, &len);
    return NSMakeRange(loc == ZW_NO_RANGE ? NSNotFound : loc, len);
}
- (NSRange)markedRange {
    ZrWin *w = _win;
    uint32_t loc = 0, len = 0;
    if (![self textActive] || !w->host.text_marked || !w->host.text_marked(w->host.user, &loc, &len)) return NSMakeRange(NSNotFound, 0);
    return NSMakeRange(loc, len);
}
- (BOOL)hasMarkedText {
    ZrWin *w = _win;
    return w && w->ready && w->host.text_state && (w->host.text_state(w->host.user) & ZW_TS_COMPOSING) != 0;
}
- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual {
    ZrWin *w = _win;
    if (![self textActive] || !w->host.text_substring || range.location == NSNotFound) return nil;
    const char *u = NULL;
    uint32_t bytes = 0, aloc = 0, alen = 0;
    if (!w->host.text_substring(w->host.user, loc_of(range), len_of(range), &u, &bytes, &aloc, &alen)) return nil;
    if (actual) *actual = NSMakeRange(aloc, alen);
    NSString *s = [[NSString alloc] initWithBytes:u length:bytes encoding:NSUTF8StringEncoding] ?: @"";
    return [[NSAttributedString alloc] initWithString:s];
}
- (NSArray<NSAttributedStringKey> *)validAttributesForMarkedText {
    return @[];  // the field draws the composition itself (an underline); the input method's clause styling is not used
}
// The rectangle of a range on the screen (AppKit coordinates, origin bottom left of the primary display), from the view-point rectangle the host gives.
- (NSRect)screenRectOfViewRect:(zw_rect)r {
    NSRect v = NSMakeRect(r.x, self.bounds.size.height - r.y - r.h, r.w, r.h);
    return [self.window convertRectToScreen:[self convertRect:v toView:nil]];
}
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual {
    ZrWin *w = _win;
    zw_rect r = {0, 0, 0, 0};
    uint32_t aloc = 0, alen = 0;
    if ([self textActive] && w->host.text_rect && range.location != NSNotFound && w->host.text_rect(w->host.user, loc_of(range), len_of(range), &r, &aloc, &alen)) {
        if (actual) *actual = NSMakeRange(aloc, alen);
        return [self screenRectOfViewRect:r];
    }
    if (actual) *actual = NSMakeRange(NSNotFound, 0);  // nothing was found: the actual range says so, it is never left as the caller's garbage
    return [self screenRectOfViewRect:(zw_rect){0, 0, 0, 0}];  // the view's top left: the candidate window still opens by the field's window
}
- (NSUInteger)characterIndexForPoint:(NSPoint)screenPoint {
    ZrWin *w = _win;
    if (![self textActive] || !w->host.text_index || !self.window) return NSNotFound;
    NSRect sr = NSMakeRect(screenPoint.x, screenPoint.y, 0, 0);
    NSPoint p = [self convertPoint:[self.window convertRectFromScreen:sr].origin fromView:nil];
    const uint32_t i = w->host.text_index(w->host.user, (float)p.x, (float)(self.bounds.size.height - p.y));
    return i == ZW_NO_RANGE ? NSNotFound : i;
}
- (void)doCommandBySelector:(SEL)selector {
    ZrWin *w = _win;
    if (![self textActive] || !w->host.text_command) {
        _cmd_unhandled = YES;
        return;
    }
    if (w->host.text_command(w->host.user, NSStringFromSelector(selector).UTF8String)) _cmd_handled = YES;
    else _cmd_unhandled = YES;
}

// Minimal editable AX surface. Identity is the retained host view; no extension
// pointer escapes a callback. Full text/actions/offscreen AX is a later slice.
- (BOOL)surfaceAccessibilityActive {
    ZrWin *w = _win;
    return w && w->ready && w->host.text_state && (w->host.text_state(w->host.user) & ZW_TS_SURFACE);
}
- (BOOL)isAccessibilityElement {
    return [self surfaceAccessibilityActive] ? YES : [super isAccessibilityElement];
}
- (NSString *)accessibilityRole {
    return [self surfaceAccessibilityActive] ? NSAccessibilityTextAreaRole : [super accessibilityRole];
}
- (BOOL)isAccessibilityFocused {
    return [self surfaceAccessibilityActive] ? (self.window.isKeyWindow && self.window.firstResponder == self) : [super isAccessibilityFocused];
}
- (NSRange)accessibilitySelectedTextRange {
    return [self surfaceAccessibilityActive] ? [self selectedRange] : NSMakeRange(NSNotFound, 0);
}
- (NSInteger)accessibilityInsertionPointLineNumber {
    NSRange selected = [self accessibilitySelectedTextRange];
    return selected.location == NSNotFound ? NSNotFound : [self accessibilityLineForIndex:(NSInteger)selected.location];
}
- (NSRect)accessibilityFrameForRange:(NSRange)range {
    return [self surfaceAccessibilityActive] ? [self firstRectForCharacterRange:range actualRange:NULL] : NSZeroRect;
}
- (NSInteger)accessibilityLineForIndex:(NSInteger)index {
    ZrWin *w = _win;
    if (![self surfaceAccessibilityActive] || !w->host.text_line || index < 0 || (NSUInteger)index >= ZW_NO_RANGE) return NSNotFound;
    uint32_t line = w->host.text_line(w->host.user, (uint32_t)index);
    return line == ZW_NO_RANGE ? NSNotFound : (NSInteger)line;
}

// ---- text links: link/button/static-text children of the view ----
#include "window_text_accessibility.h"
- (NSArray<NSAccessibilityElement *> *)linkElements {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.links || !self.window) return @[];
    NSMutableArray *out = [NSMutableArray array];
    NSMutableDictionary *fresh = [NSMutableDictionary dictionary];
    NSDictionary *old = _linkCache ? _linkCache : @{};
    zr_link_collect c = {(__bridge void *)self, (__bridge void *)out, (__bridge void *)old, (__bridge void *)fresh};
    w->host.links(w->host.user, collect_link, &c);
    _linkCache = fresh; // elements of links that are gone (or of a replaced table) are dropped
    return out;
}
- (BOOL)pressLink:(uint32_t)node generation:(uint32_t)generation tableGeneration:(uint32_t)table link:(uint32_t)link {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.link_press) return NO;
    return w->host.link_press(w->host.user, node, generation, table, link) ? YES : NO;
}
- (BOOL)pressText:(uint32_t)node generation:(uint32_t)generation child:(uint32_t)child childGeneration:(uint32_t)childGeneration revision:(uint32_t)revision stableId:(uint32_t)stableId {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.text_run_press) return NO;
    return w->host.text_run_press(w->host.user, node, generation, child, childGeneration, revision, stableId) ? YES : NO;
}
// ---- node elements (R8d): the semantic nodes of the window as accessibility elements ----
typedef struct { void *view; void *dict; void *byNode; void *top; } zr_ax_collect;
static void collect_ax_node(void *user, const zw_ax_node *n) {
    zr_ax_collect *c = (zr_ax_collect *)user;
    ZrView *view = (__bridge ZrView *)c->view;
    NSMutableDictionary<NSNumber *, ZrNodeElement *> *dict = (__bridge NSMutableDictionary *)c->dict;
    NSMutableDictionary<NSNumber *, ZrNodeElement *> *byNode = (__bridge NSMutableDictionary *)c->byNode;
    NSMutableArray *top = (__bridge NSMutableArray *)c->top;
    NSNumber *key = @(n->element);
    ZrNodeElement *e = dict[key];
    if (!e) {
        e = [[ZrNodeElement alloc] initWithView:view node:n->node_index generation:n->node_generation];
        dict[key] = e;
    }
    byNode[@(((uint64_t)n->node_generation << 32) | (uint64_t)n->node_index)] = e;
    [e applyNode:n];
    ZrNodeElement *parent = n->parent ? dict[@(n->parent)] : nil;
    id targetParent = parent ? (id)parent : (id)view;
    if (e.accessibilityParent != targetParent) e.accessibilityParent = targetParent;
    if (parent) [parent addNodeChild:e];
    else [top addObject:e];
}
static void drop_ax_node(void *user, uint32_t element) {
    zr_ax_collect *c = (zr_ax_collect *)user;
    NSMutableDictionary<NSNumber *, ZrNodeElement *> *dict = (__bridge NSMutableDictionary *)c->dict;
    ZrNodeElement *e = dict[@(element)];
    if (!e) return;
    [e invalidate]; // a client may still hold it: it answers as an element without a window from here on
    [dict removeObjectForKey:@(element)];
}
// Rebuilds `_linkChildren` on owner nodes (O(1) lookup by `(node, generation)`) and caches unowned links in `_looseLinks`.
- (void)bindLinkChildren {
    for (NSNumber *k in _axNodes) [_axNodes[k] resetLinkChildren];
    NSArray *links = [self linkElements];
    if (!links.count) {
        _looseLinks = nil;
        return;
    }
    NSMutableArray *loose = nil;
    for (ZrLinkElement *l in links) {
        ZrNodeElement *owner = [self nodeElementForNode:l.node generation:l.nodeGeneration];
        if (owner) {
            l.accessibilityParent = owner;
            [owner addLinkChild:l];
        } else {
            if (!loose) loose = [NSMutableArray array];
            [loose addObject:l];
        }
    }
    _looseLinks = loose;
}
// Re-reads the node elements from native (all of them: values, frames and children follow native at each query, as the link elements do) and returns the
// top-level ones. Elements of nodes that left the tree are invalidated; the others keep their identity while the node does.
- (NSArray<ZrNodeElement *> *)nodeElements {
    ZrWin *w = _win;
    if (!w || !w->ready || !self.window) return @[];
    if (!_axNodes) _axNodes = [NSMutableDictionary dictionary];
    if (!_axNodesByNode) _axNodesByNode = [NSMutableDictionary dictionary];
    for (NSNumber *k in _axNodes) [_axNodes[k] resetNodeChildren];
    [_axNodesByNode removeAllObjects];
    NSMutableArray *top = [NSMutableArray array];
    if (w->host.ax_nodes) {
        zr_ax_collect c = {(__bridge void *)self, (__bridge void *)_axNodes, (__bridge void *)_axNodesByNode, (__bridge void *)top};
        w->host.ax_nodes(w->host.user, collect_ax_node, drop_ax_node, &c);
    }
    _axTop = top;
    [self bindLinkChildren];
    return top;
}
- (ZrNodeElement *)nodeElementForNode:(uint32_t)node generation:(uint32_t)generation {
    return _axNodesByNode[@(((uint64_t)generation << 32) | (uint64_t)node)];
}
- (ZrNodeElement *)nodeElementWithId:(uint32_t)element { return _axNodes[@(element)]; }
// Selectable text: an element whose selected range moved tells the clients (AXSelectedTextChanged), after the elements were refreshed from native.
- (void)postAxSelectionChanges {
    for (NSNumber *k in _axNodes) {
        ZrNodeElement *e = _axNodes[k];
        if ([e takeSelectionChanged]) NSAccessibilityPostNotification(e, NSAccessibilitySelectedTextChangedNotification);
    }
}
- (BOOL)axAct:(uint32_t)node generation:(uint32_t)generation action:(uint32_t)action {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.ax_action) return NO;
    return w->host.ax_action(w->host.user, node, generation, action) ? YES : NO;
}
// Window close: every node element stops answering for the window (a client holding one gets an element with no parent, no actions and a zero frame).
- (void)axInvalidate {
    for (NSNumber *k in _axNodes) [_axNodes[k] invalidate];
    [_axNodes removeAllObjects];
    [_axNodesByNode removeAllObjects];
    _axTop = nil;
    _looseLinks = nil;
    _axObserved = NO;
    _linkCache = nil;
}
// The deepest node element whose frame holds the screen point; nil when none does (the view answers itself then).
- (id)accessibilityHitTest:(NSPoint)point {
    _axObserved = YES;
    NSArray *top = [self nodeElements];
    id hit = nil;
    NSArray *level = top;
    while (level.count) {
        ZrNodeElement *found = nil;
        for (ZrNodeElement *e in [level reverseObjectEnumerator]) // later siblings paint above earlier ones
            if (NSPointInRect(point, e.accessibilityFrame)) { found = e; break; }
        if (!found) break;
        hit = found;
        level = found.nodeChildren;
    }
    return hit ? hit : [super accessibilityHitTest:point];
}
- (NSArray *)accessibilityChildren {
    _axObserved = YES;
    NSArray *nodes = [self nodeElements];
    NSArray *base = [super accessibilityChildren];
    NSMutableArray *out = base.count ? [base mutableCopy] : [NSMutableArray array];
    [out addObjectsFromArray:nodes];
    if (_looseLinks.count) [out addObjectsFromArray:_looseLinks];
    return out;
}

// The accelerator of the menu item that invoked an Edit selector (nil for a direct performAction call: no key).
static void edit_key_of(id item, zw_edit_key *out) {
    memset(out, 0, sizeof *out);
    if (![item isKindOfClass:[NSMenuItem class]]) return;
    NSMenuItem *mi = (NSMenuItem *)item;
    NSString *k = mi.keyEquivalent;
    if (k.length == 0 || k.length > 2) return;
    NSData *d = [k dataUsingEncoding:NSUTF8StringEncoding];
    if (!d || d.length == 0 || d.length >= sizeof out->key) return;
    memcpy(out->key, d.bytes, d.length);
    out->key[d.length] = 0;
    out->mods = modifiers_of(mi.keyEquivalentModifierMask);
}
// The standard Edit commands as first-responder actions (the Edit menu of P0e, a context menu, Cmd+C when a menu owns the key equivalent). A focused
// native field performs them itself, with no Worker round trip, and owns them even when it refuses one. Without a field the application's command
// registry may own the role: its registered command id is the fallback, and validation answers for that command so the item enables as it should.
- (BOOL)editCommand:(uint32_t)cmd item:(id)item validate:(BOOL)validate {
    ZrWin *w = _win;
    if (!w) return NO;
    if ([self textActive]) {
        if (w->host.text_state && (w->host.text_state(w->host.user) & ZW_TS_COMPOSING)) return NO;  // the composition owns the edit
        if (!w->host.text_edit) return NO;
        return w->host.text_edit(w->host.user, cmd, validate ? 1 : 0) ? YES : NO;
    }
    if (!w->host.edit_fallback) return NO;
    zw_edit_key key;
    edit_key_of(item, &key);
    // Targeted synthesis has no current event: the scoped KEY source + origin carries it (popup CONTEXT wins).
    const uint32_t source = zs_menu_effective_source();
    return w->host.edit_fallback(w->host.user, cmd, &key, source, validate ? 1 : 0) ? YES : NO;
}
- (void)copy:(id)sender { [self editCommand:ZW_EDIT_COPY item:sender validate:NO]; }
- (void)cut:(id)sender { [self editCommand:ZW_EDIT_CUT item:sender validate:NO]; }
- (void)paste:(id)sender { [self editCommand:ZW_EDIT_PASTE item:sender validate:NO]; }
- (void)selectAll:(id)sender { [self editCommand:ZW_EDIT_SELECT_ALL item:sender validate:NO]; }
- (void)undo:(id)sender { [self editCommand:ZW_EDIT_UNDO item:sender validate:NO]; }
- (void)redo:(id)sender { [self editCommand:ZW_EDIT_REDO item:sender validate:NO]; }
- (BOOL)validateUserInterfaceItem:(id<NSValidatedUserInterfaceItem>)item {
    SEL a = item.action;
    if (a == @selector(copy:)) return [self editCommand:ZW_EDIT_COPY item:(id)item validate:YES];
    if (a == @selector(cut:)) return [self editCommand:ZW_EDIT_CUT item:(id)item validate:YES];
    if (a == @selector(paste:)) return [self editCommand:ZW_EDIT_PASTE item:(id)item validate:YES];
    if (a == @selector(selectAll:)) return [self editCommand:ZW_EDIT_SELECT_ALL item:(id)item validate:YES];
    if (a == @selector(undo:)) return [self editCommand:ZW_EDIT_UNDO item:(id)item validate:YES];
    if (a == @selector(redo:)) return [self editCommand:ZW_EDIT_REDO item:(id)item validate:YES];
    return YES;
}

#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
// Tests/automation: drives the client methods as the input method does (zw_text_synth).
- (BOOL)synthText:(uint32_t)kind utf8:(NSData *)data a:(uint32_t)a b:(uint32_t)b c:(uint32_t)c d:(uint32_t)d {
    NSString *s = data ? ([[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"") : @"";
    switch (kind) {
    case ZW_TXS_SET_MARKED:  // a, b: selected range in the marked text; c, d: replacement range (c ZW_NO_RANGE: none)
        [self setMarkedText:s selectedRange:NSMakeRange(a, b) replacementRange:c == ZW_NO_RANGE ? NSMakeRange(NSNotFound, 0) : NSMakeRange(c, d)];
        return YES;
    case ZW_TXS_INSERT:  // a, b: replacement range (a ZW_NO_RANGE: none)
        [self insertText:s replacementRange:a == ZW_NO_RANGE ? NSMakeRange(NSNotFound, 0) : NSMakeRange(a, b)];
        return YES;
    case ZW_TXS_UNMARK:
        [self unmarkText];
        return YES;
    case ZW_TXS_DO_COMMAND:  // the text is a selector name
        [self doCommandBySelector:NSSelectorFromString(s)];
        return YES;
#ifdef ZR_TEST_HOOKS
    case ZW_TXS_SECURE_API:  // a: ZW_SIM_* bits, the symbols the next secure-input lookups pretend not to find (0: all found)
        g_sim_missing = a;
        return YES;
    case ZW_TXS_INPUT_SOURCE:  // the text is a keyboard input source identifier: selects it
        return select_source_id(s);
    case ZW_TXS_KEY_STATE:  // a: 0 AppKit decides, 1 the window reports itself key, 2 not key. The state event follows, like AppKit's own notification.
        if (a > 2 || !_win) return NO;
        _win->key_override = (int)a;
        notify_state(_win);
        return YES;
#endif
    default:
        return NO;
    }
}
#endif

@end

void zw_set_automation(zw_id id, int on) {
    if (!pthread_main_np()) return;
    ZrWin *w = lookup(id);
    if (!w || !w->view) return;
    w->automation = on != 0;
    atomic_store(&g_live_automation[ZW_SLOT_OF(id)], w->automation);
    if (!on) {
        if (w->automation_badge) {
            [w->automation_badge removeFromSuperview];
            w->automation_badge = nil;
        }
        return;
    }
    if (w->automation_badge) return;
    const CGFloat h = 22;
    NSRect bounds = w->view.bounds;
    ZrAutomationBadge *badge = [[ZrAutomationBadge alloc] initWithFrame:NSMakeRect(0, bounds.size.height - h, bounds.size.width, h)];
    badge.wantsLayer = YES;
    badge.layer.backgroundColor = [NSColor colorWithSRGBRed:0.72 green:0.04 blue:0.05 alpha:0.94].CGColor;
    badge.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    NSTextField *label = [NSTextField labelWithString:@"AUTOMATED - local inspector actions enabled"];
    label.frame = NSMakeRect(8, 3, MAX(0, bounds.size.width - 16), h - 6);
    label.autoresizingMask = NSViewWidthSizable;
    label.font = [NSFont boldSystemFontOfSize:11];
    label.textColor = [NSColor whiteColor];
    label.backgroundColor = [NSColor clearColor];
    label.bordered = NO;
    label.editable = NO;
    label.selectable = NO;
    [badge addSubview:label];
    [w->view addSubview:badge positioned:NSWindowAbove relativeTo:nil];
    w->automation_badge = badge;
}

@interface ZrHelper : NSObject <NSWindowDelegate> {
@public
    __weak ZrWin *_win;
}
- (void)tick:(CADisplayLink *)link;
- (void)keepTick:(NSTimer *)timer;
@end

static BOOL late_latch_enabled(void) {
    // -1: auto (!zl_is_pump_mode()), 0: forced off, 1: forced on.
    static int override = -1;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        const char *v = getenv("ZROWUI_MAC_LATE_LATCH");
        if (v && v[0] == '0' && v[1] == '\0') override = 0;
        else if (v && v[0] == '1' && v[1] == '\0') override = 1;
    });
    if (override >= 0) return override != 0;
    return !zl_is_pump_mode();
}

static const CFAbsoluteTime kZrLatchNever = 1e9;

static void cancel_latch(ZrWin *w) {
    if (!w) return;
    bool was = w->latch_pending;
    w->latch_pending = false;
    w->latch_gen++;
    if (was && w->latch_timer) {
        CFRunLoopTimerSetNextFireDate(w->latch_timer, CFAbsoluteTimeGetCurrent() + kZrLatchNever);
    }
}

static void destroy_latch(ZrWin *w) {
    if (!w) return;
    w->latch_pending = false;
    w->latch_gen++;
    if (w->latch_timer) {
        CFRunLoopTimerInvalidate(w->latch_timer);
        CFRelease(w->latch_timer);
        w->latch_timer = NULL;
    }
}

static void run_frame_tick(ZrWin *w, double ts, double target, double dur);

static void latch_timer_fire(CFRunLoopTimerRef timer, void *info) {
    (void)timer;
    ZrWin *live = (__bridge ZrWin *)info;
    if (!live || !live->ready || live->paused || live->hidden || !live->latch_pending) return;
    live->latch_pending = false;
    run_frame_tick(live, live->latch_ts, live->latch_target, live->latch_dur);
}

static void run_frame_tick(ZrWin *w, double ts, double target, double dur) {
    w->tick_period = target > ts ? target - ts : dur;
    zl_trace(ZL_TRACE_TICK_ENTER);
    const double enter = CACurrentMediaTime();
    w->last_tick = enter;
    w->tick_keep = 0;
    w->tick_enter = enter;
    w->tick_ts = ts;
    w->tick_target = target;
    w->tick_dur = dur;
    if (w->ready) w->host.on_frame(w->host.user);
    w->tick_ts = w->tick_target = w->tick_dur = w->tick_enter = 0;
    const double elapsed = CACurrentMediaTime() - enter;
    if (elapsed > 0 && isfinite(elapsed)) {
        double est = w->latch_cpu_est;
        est = est > 0 ? (elapsed > est ? est * 0.5 + elapsed * 0.5 : est * 0.9 + elapsed * 0.1) : elapsed;
        if (est < 0.0002) est = 0.0002;
        else if (est > 0.012) est = 0.012;
        w->latch_cpu_est = est;
    }
    // The shadow of a transparent window is cached from its contents: recompute it while frames change the drawn shape.
    // Vibrancy windows have an opaque NSVisualEffectView filling the window frame, so their shadow shape does not change per scroll frame.
    if (w->transparent && !w->vibrancy && w->window.hasShadow) [w->window invalidateShadow];
    zl_trace(ZL_TRACE_TICK_EXIT);
}

@implementation ZrHelper
- (void)tick:(CADisplayLink *)link {
    ZrWin *w = _win;
    if (!w) return;
    // A last composition may be waiting after the host went idle. Deliver
    // feedback without advancing animations or requesting another frame.
    if (w->view && w->view->_displayReportCount > 0) {
        double tick = link.timestamp;
        double now = CACurrentMediaTime();
        if (tick <= now) {
            uint32_t ready = 0;
            while (ready < w->view->_displayReportCount) {
                uint32_t idx = (w->view->_displayReportHead + ready) % ZR_DISPLAY_REPORT_CAP;
                if (tick < w->view->_displayPublishedAt[idx]) break;
                ready++;
            }
            if (ready > 0) {
                const uint64_t stamp = ([w->view zrCanCompose] && (w->window.occlusionState & NSWindowOcclusionStateVisible) != 0)
                    ? (uint64_t)(tick * 1e9) : 0;
                for (uint32_t k = 0; k < ready; ++k) {
                    uint32_t idx = w->view->_displayReportHead;
                    ZrDisplayReport report = w->view->_displayReports[idx];
                    uint32_t seq = w->view->_displayReportSeqs[idx];
                    w->view->_displayReports[idx] = nil;
                    w->view->_displayReportHead = (idx + 1) % ZR_DISPLAY_REPORT_CAP;
                    w->view->_displayReportCount--;
                    uint64_t ts = (k + 1 == ready) ? stamp : 0;
                    if (report) report(ts);
                    else if (w->view->_displaySeqReport) w->view->_displaySeqReport(seq, ts);
                }
            }
        }
        if (w->paused) { link.paused = (w->view->_displayReportCount == 0); return; }
    }
    const double now = CACurrentMediaTime();
    if (w->latch_pending) {
        cancel_latch(w);
        if (link.duration > 0) w->latch_cpu_est = fmax(w->latch_cpu_est, link.duration * 0.5);
    }
    if (w->wake_draw_at > 0) {
        const double gap = now - w->wake_draw_at;
        w->wake_draw_at = 0;
        if (gap >= 0 && link.duration > 0 && gap < link.duration * 0.5) return;
    }
    if (late_latch_enabled() && w->ready && !w->paused && !w->hidden && w->view &&
        [w->view zrCanCompose] && (w->window.occlusionState & NSWindowOcclusionStateVisible) != 0 &&
        link.duration > 0 && link.duration <= 0.0105) {
        const double gpu_s = w->last_gpu_ns > 0
            ? fmin(fmax((double)w->last_gpu_ns * 1e-9, 0.0002), 0.010)
            : 0.0025;
        const double cpu_s = w->latch_cpu_est > 0 ? w->latch_cpu_est : 0.0015;
        const double slack = (link.targetTimestamp - now) - (cpu_s + gpu_s + 0.0020);
        const double cap = link.duration * 0.45;
        const double delay = slack < cap ? slack : cap;
        if (delay >= 0.0005) {
            if (!w->latch_timer) {
                CFRunLoopTimerContext ctx = { 0, (__bridge void *)w, NULL, NULL, NULL };
                CFRunLoopTimerRef timer = CFRunLoopTimerCreate(kCFAllocatorDefault,
                    CFAbsoluteTimeGetCurrent() + kZrLatchNever, kZrLatchNever, 0, 0, latch_timer_fire, &ctx);
                if (timer) {
                    CFRunLoopTimerSetTolerance(timer, 0.0002);
                    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
                    w->latch_timer = timer;
                }
            }
            if (w->latch_timer) {
                w->latch_ts = link.timestamp;
                w->latch_target = link.targetTimestamp;
                w->latch_dur = link.duration;
                w->latch_gen++;
                w->latch_pending = true;
                CFRunLoopTimerSetNextFireDate(w->latch_timer, CFAbsoluteTimeGetCurrent() + delay);
                return;
            }
        }
    }
    run_frame_tick(w, link.timestamp, link.targetTimestamp, link.duration);
}
// zw_set_keep_drawing: a covered window's display link may stop; this delivers the frame callback when the link has been silent for two frames
// while AppKit reports the window not visible. The timestamps are the timer's own (the link's are not available).
- (void)keepTick:(NSTimer *)timer {
    (void)timer;
    ZrWin *w = _win;
    if (!w || !w->ready || w->paused || w->hidden) return;
    double now = CACurrentMediaTime();
    if (now - w->last_tick < 2.0 / 60.0) return;
    if (w->window.occlusionState & NSWindowOcclusionStateVisible) return;
    zl_trace(ZL_TRACE_TICK_ENTER);
    w->last_tick = now;
    w->tick_keep = 1;
    w->tick_enter = now;
    w->tick_ts = now;
    w->tick_target = now + 1.0 / 60.0;
    w->tick_dur = 1.0 / 60.0;
    w->host.on_frame(w->host.user);
    w->tick_ts = w->tick_target = w->tick_dur = w->tick_enter = 0;
    w->tick_keep = 0;
    zl_trace(ZL_TRACE_TICK_EXIT);
}
- (void)windowDidResignKey:(NSNotification *)n {
    (void)n;
    ZrWin *w = _win;
    notify_state(w);
    // The mouse-up of a drag that ends elsewhere may never reach the view: tell the input state to finish the gesture.
    // Test-input mode ignores it: another process taking key status must not cancel a scripted scenario.
    if (w && w->ready && w->host.on_input && !w->test_input) {
        if (w->view) memset(w->view->_secondaryButtons, 0, sizeof w->view->_secondaryButtons);
        zw_input in;
        memset(&in, 0, sizeof in);
        in.kind = ZW_IN_CANCEL;
        in.timestamp_ns = (uint64_t)([NSProcessInfo processInfo].systemUptime * 1e9);
        w->host.on_input(w->host.user, &in);
    }
}
- (BOOL)windowShouldClose:(NSWindow *)sender {
    (void)sender;
    if (_win) request_close_main(_win);
    return NO;  // the loop's two-phase stop decides when the window goes away
}
- (void)windowDidChangeBackingProperties:(NSNotification *)n {
    (void)n;
    if (_win) sync_size(_win, _win->live);
}
- (void)windowDidBecomeKey:(NSNotification *)n { (void)n; notify_state(_win); }
- (void)windowDidBecomeMain:(NSNotification *)n { (void)n; notify_state(_win); }
- (void)windowDidResignMain:(NSNotification *)n { (void)n; notify_state(_win); }
- (void)windowDidMove:(NSNotification *)n { (void)n; notify_state(_win); }
- (void)windowDidResize:(NSNotification *)n {
    (void)n;
    apply_traffic(_win);  // AppKit lays the title bar out again on resize
    notify_state(_win);
}
- (void)windowDidEnterFullScreen:(NSNotification *)n {
    (void)n;
    if (_win) {
        _win->entering_initial_fullscreen = false;
        // Manual entry also satisfies a fullscreen request that was waiting for focus.
        if (_win->initial_state == ZW_INITIAL_FULLSCREEN) _win->initial_state = ZW_INITIAL_NORMAL;
    }
#ifdef ZR_TEST_HOOKS
    if (_win && zw_slot_live(_win->id)) {
        const uint32_t slot = ZW_SLOT_OF(_win->id);
        const uint64_t old = atomic_load_explicit(&g_fullscreen_enter_seq[slot], memory_order_relaxed);
        const uint32_t next = (uint32_t)old + 1u;
        atomic_store_explicit(&g_fullscreen_enter_seq[slot], ((uint64_t)ZW_GEN_OF(_win->id) << 32) | next, memory_order_release);
    }
#endif
    notify_state(_win);
}
- (void)windowDidFailToEnterFullScreen:(NSWindow *)window {
    (void)window;
    if (_win) _win->entering_initial_fullscreen = false;
    notify_state(_win);
}
- (void)windowDidExitFullScreen:(NSNotification *)n {
    (void)n;
    if (_win) _win->exiting_fullscreen = false;
    apply_traffic(_win);
    notify_state(_win);
}
- (void)windowDidFailToExitFullScreen:(NSWindow *)window {
    (void)window;
    if (_win) _win->exiting_fullscreen = false;
    notify_state(_win);
}
- (void)windowDidMiniaturize:(NSNotification *)n { (void)n; notify_state(_win); }
- (void)windowDidDeminiaturize:(NSNotification *)n { (void)n; notify_state(_win); }
- (void)windowDidChangeOcclusionState:(NSNotification *)n {
    (void)n;
    ZrWin *w = _win;
    if (w && w->ready && w->host.on_visibility) {
        w->host.on_visibility(w->host.user);
        zl_wake();
    }
}
- (void)windowDidChangeScreen:(NSNotification *)n {
    (void)n;
    if (_win) sync_size(_win, _win->live);
}
@end
