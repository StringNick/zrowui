#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
// ---- test-only synthesized input (W2). The NSEvents are real ones created with the public factory methods and sent to the
// window on the main thread: no CGEvent, no accessibility or input-monitoring permission. Mouse exit is not routed by
// sendEvent: (the window server's tracking areas do that), so it is handed to the view's handler directly.
static NSEventModifierFlags flags_of(uint32_t m) {
    NSEventModifierFlags f = 0;
    if (m & 1) f |= NSEventModifierFlagShift;
    if (m & 2) f |= NSEventModifierFlagControl;
    if (m & 4) f |= NSEventModifierFlagOption;
    if (m & 8) f |= NSEventModifierFlagCommand;
    if (m & 16) f |= NSEventModifierFlagCapsLock;  // synthesized flagsChanged for the lock key (tests): bit set = lock engaged
    return f;
}

static bool run_on_main(void (^work)(void));
// Inspect v11 (zw_inspect_key_app): while set, the synthesized key events synth_main builds go through -[NSApplication sendEvent:] (AppKit picks
// the receiver) instead of the targeted dispatch to the record's view. Main thread.
static bool g_synth_via_app;
// Restores the synthetic depth of the record named by `wid`, and only while that id still names it: a callback may have closed the
// window, which releases the record (a copied window/view stays alive, the table entry does not).
static void synth_depth_done(ZrWin *w, zw_id wid) {
    ZrWin *cur = lookup(wid);
    if (cur == w) w->synth_depth--;
}
// Delivers one event and says whether an NSEvent was handed to the window/view: every early exit (a sheet, no window, hidden, an
// unknown kind, a refused application entry) is a refusal, never a silent success.
static bool synth_main(ZrWin *w, zw_synth ev) {
    if (zs_alerts_window_blocked((__bridge void *)w->window)) return false;
#ifdef ZR_TEST_HOOKS
    const uint32_t seq = ++synth_seq_counter;
    if (ev.kind == ZW_SYNTH_KEY_DOWN || ev.kind == ZW_SYNTH_KEY_UP || ev.kind == ZW_SYNTH_FLAGS) {
        char chars[sizeof ev.chars + 1];
        memcpy(chars, ev.chars, sizeof ev.chars);
        chars[sizeof ev.chars] = 0;
        const char *kind = ev.kind == ZW_SYNTH_KEY_DOWN ? "keyDown" : ev.kind == ZW_SYNTH_KEY_UP ? "keyUp" : "flagsChanged";
        kt("synth seq=%u kind=%s keycode=%u mods=%u repeat=%u chars=\"%s\"", seq, kind, ev.keycode, ev.modifiers, ev.repeat, chars);
        const uint32_t saved = synth_seq_current;
        synth_seq_current = seq;
        kt_state("synth", nil, w, nil);
        synth_seq_current = saved;
    }
#endif
    if (!w->window || !w->view || w->hidden) {
#ifdef ZR_TEST_HOOKS
        kt("synth seq=%u return no_window/hidden", seq);
#endif
        return false;
    }
    NSTimeInterval now = [NSProcessInfo processInfo].systemUptime;
    NSInteger wn = w->window.windowNumber;
    NSEventModifierFlags flags = flags_of(ev.modifiers);
    NSPoint at = [w->view convertPoint:NSMakePoint(ev.x, w->view.bounds.size.height - ev.y) toView:nil];
    uint32_t b = ev.button;
    uint32_t bit = b < 32 ? (1u << b) : 0;
    NSEvent *e = nil;
    bool no_key = false;
    switch (ev.kind) {
    case ZW_SYNTH_DOWN: {
        NSEventType t = b == 0 ? NSEventTypeLeftMouseDown : b == 1 ? NSEventTypeRightMouseDown : NSEventTypeOtherMouseDown;
        e = [NSEvent mouseEventWithType:t location:at modifierFlags:flags timestamp:now windowNumber:wn context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER clickCount:ev.repeat ? (NSInteger)ev.repeat : 1 pressure:1];
        break;
    }
    case ZW_SYNTH_UP: {
        NSEventType t = b == 0 ? NSEventTypeLeftMouseUp : b == 1 ? NSEventTypeRightMouseUp : NSEventTypeOtherMouseUp;
        e = [NSEvent mouseEventWithType:t location:at modifierFlags:flags timestamp:now windowNumber:wn context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER clickCount:ev.repeat ? (NSInteger)ev.repeat : 1 pressure:0];
        break;
    }
    case ZW_SYNTH_MOVE: {
        NSEventType t = NSEventTypeMouseMoved;
        if (w->synth_held & 1) t = NSEventTypeLeftMouseDragged;
        else if (w->synth_held & 2) t = NSEventTypeRightMouseDragged;
        else if (w->synth_held) t = NSEventTypeOtherMouseDragged;
        e = [NSEvent mouseEventWithType:t location:at modifierFlags:flags timestamp:now windowNumber:wn context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER clickCount:0 pressure:w->synth_held ? 1 : 0];
        break;
    }
    case ZW_SYNTH_EXIT: {
        e = [NSEvent enterExitEventWithType:NSEventTypeMouseExited location:at modifierFlags:flags timestamp:now windowNumber:wn context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER trackingNumber:0 userData:NULL];
        if (!e) return false;  // never mouseExited:nil, and never report a delivery that did not happen
        const zw_id wid = w->id;
        NSEvent *saved_mouse = w->scripted_mouse;
        w->scripted_mouse = e;
        @try { [w->view mouseExited:e]; }
        @finally { if (lookup(wid) == w) w->scripted_mouse = saved_mouse; }
        return true;
    }
    case ZW_SYNTH_KEY_DOWN:
    case ZW_SYNTH_KEY_UP: {
        if (ev.keycode > 0xFFFF) return false;  // never truncated into another key
        no_key = ev.keycode == ZW_SYNTH_NO_KEY;
        if (no_key) ev.keycode = 0;  // characters at no known position travel on virtual key 0, as they always have; the record is marked
        ev.chars[sizeof ev.chars - 1] = 0;
        NSString *chars = [NSString stringWithUTF8String:ev.chars] ?: @"";
        // charactersIgnoringModifiers retains Shift's character effect for synthetic AppKit test events.
        NSString *plain = chars;
        e = [NSEvent keyEventWithType:ev.kind == ZW_SYNTH_KEY_DOWN ? NSEventTypeKeyDown : NSEventTypeKeyUp location:NSZeroPoint modifierFlags:flags timestamp:now windowNumber:wn context:nil characters:chars charactersIgnoringModifiers:plain isARepeat:ev.repeat != 0 keyCode:(unsigned short)ev.keycode];
        break;
    }
    case ZW_SYNTH_FLAGS:
        if (ev.keycode >= ZW_SYNTH_NO_KEY) return false;  // a modifier change needs its key
        e = [NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:flags timestamp:now windowNumber:wn context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:(unsigned short)ev.keycode];
        break;
    default:
        return false;
    }
    if (!e) return false;
    // The press/release mask moves only for an event that exists, and before that event is delivered: a refused DOWN leaves no held
    // bit behind (the legacy click path would otherwise return without its UP) and a refused UP releases nobody else's button. A
    // MOVE above already chose its event type from the old mask.
    if (ev.kind == ZW_SYNTH_DOWN) w->synth_held |= bit;
    else if (ev.kind == ZW_SYNTH_UP) w->synth_held &= ~bit;
    // Strong copies for the delivery: the event runs this process's root input/key-equivalent callbacks and one of them may close the
    // window, so the record is not dereferenced again below without lookup(id) (synth_depth_done, the keyDown fallback); the copied
    // window and view stay alive through their message send.
    const zw_id wid = w->id;
    NSWindow *window = w->window;
    ZrView *view = w->view;
    {
        // Synthesized keys go to the TARGET content view, not through NSApplication's key-window selection: first the shared key
        // equivalent stage once (IME -> narrow field Edit -> menu), then, only if it did not consume, the target's ordinary keyDown.
        // Programmatic menu dispatch has no current event, so a scoped KEY source + originating window accompanies the menu call.
        // Key-up and flags go straight to the same view, preserving the field/menu consumed marks. Physical events still enter through
        // NSApplication, where AppKit picks the key window as before. The narrow app-entry test mode uses the production NSApplication
        // entry for synthesized keys too.
        #ifdef ZR_TEST_HOOKS
        const uint32_t saved_seq = synth_seq_current;
        synth_seq_current = seq;
        #endif
        w->synth_depth++;
        NSEvent *saved_mouse = w->scripted_mouse;
        NSEvent *saved_no_key = w->scripted_no_key;
        if (ev.kind <= ZW_SYNTH_MOVE) w->scripted_mouse = e;
        w->scripted_no_key = no_key ? e : nil;
        @try {
        if (g_synth_via_app && (e.type == NSEventTypeKeyDown || e.type == NSEventTypeKeyUp)) {
            [NSApp sendEvent:e];  // the physical route: AppKit's key window, key equivalents, the menu
        } else if (e.type == NSEventTypeKeyDown) {
#ifdef ZR_TEST_HOOKS
            if (app_entry_mode()) {
                // Programmatic NSApplication entry with a verified key window: establish the key window and its
                // first responder ONCE per probe window before the first keyboard dispatch, then verify directly.
                // Never uses key_override simulation. Physical input acquisition and currentEvent provenance are NOT tested.
                static uint64_t app_entry_established_for = 0;
                if (app_entry_established_for != wid) {
                    [window makeKeyAndOrderFront:nil];
                    [window makeKeyWindow];
                    [window makeFirstResponder:view];
                    const BOOL isKeyWin = window.isKeyWindow ? YES : NO;
                    const BOOL firstIsView = window.firstResponder == (NSResponder *)view ? YES : NO;
                    const BOOL nsKeyIsOurs = NSApp.keyWindow == window ? YES : NO;
                    kt("app_entry establish reqid=%llu keyWin=%p/%lld firstRespIsView=%d isKey=%d nsKeyOurs=%d active=%d",
                       (unsigned long long)wid, (__bridge void *)NSApp.keyWindow,
                       NSApp.keyWindow ? (long long)NSApp.keyWindow.windowNumber : 0,
                       firstIsView ? 1 : 0, isKeyWin ? 1 : 0, nsKeyIsOurs ? 1 : 0, NSApp.isActive ? 1 : 0);
                    // If the window server refuses key status (headless, inactive app), do not falsely claim readiness:
                    // leave the event undelivered so the driver fails its prerequisite instead of green evidence.
                    if (isKeyWin && firstIsView && nsKeyIsOurs) app_entry_established_for = wid;
                    else {
                        synth_depth_done(w, wid);
                        synth_seq_current = saved_seq;
                        return false;
                    }
                }
                [NSApp sendEvent:e];
            } else
#endif
            {
                // Cross-window key readiness is established once via the zw_show notification handshake above;
                // targeted dispatch itself stays unchanged (scoped origin names its own target, no per-event reset).
                const int scoped = zs_menu_scope_push(ZS_SRC_KEY, wid);
                BOOL handled = NO;
                @try {
                    handled = [view performKeyEquivalent:e];
                } @finally {
                    if (scoped) zs_menu_scope_pop();
                }
                // A key equivalent may close the window: the ordinary fallback only reaches a view whose window is still this record.
                if (!handled) {
                    ZrWin *cur = lookup(wid);
                    if (cur == w) [view keyDown:e];
                }
            }
        } else if (e.type == NSEventTypeKeyUp) {
            [view keyUp:e];
        } else if (e.type == NSEventTypeFlagsChanged) {
            [view flagsChanged:e];
        } else if (!window.visible && e.type == NSEventTypeLeftMouseDown) {
            [view mouseDown:e];  // AppKit gives no press to a window that never came to the screen (zw_test_hear)
        } else if (!window.visible && e.type == NSEventTypeLeftMouseUp) {
            [view mouseUp:e];
        } else {
            [window sendEvent:e];
        }
        } @finally {
            if (lookup(wid) == w) {
                w->scripted_mouse = saved_mouse;
                w->scripted_no_key = saved_no_key;
            }
        }
        synth_depth_done(w, wid);
        #ifdef ZR_TEST_HOOKS
        synth_seq_current = saved_seq;
        #endif
    }
    return true;
}

int zw_request_synth(zw_id id, const zw_synth *ev) {
    if (!ev) return ZW_FAILED;
    if (!zw_slot_live(id)) return ZW_STALE;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(id)])) return ZW_UNAVAILABLE;
    if (ev->kind < ZW_SYNTH_DOWN || ev->kind > ZW_SYNTH_FLAGS) return ZW_FAILED;
    const zw_synth copy = *ev;
    __block int rc = ZW_STALE;
    // Decide on main before touching gesture/focus state, including for calls from the test Worker.
    if (!run_on_main(^{
        ZrWin *w = lookup(id);
        if (!w) return;
        if (w->inspect_batch && copy.kind <= ZW_SYNTH_EXIT) { rc = ZW_UNAVAILABLE; return; }
        if (zs_alerts_window_blocked((__bridge void *)w->window)) { rc = ZW_UNAVAILABLE; return; }
        (void)synth_main(w, copy);
        rc = ZW_OK;
    })) return ZW_TIMEOUT;
    return rc;
}

int zw_synth_now(zw_id id, const zw_synth *ev) {
    if (!ev) return ZW_FAILED;
    if (!pthread_main_np()) return ZW_FAILED;
    if (!zw_slot_live(id)) return ZW_STALE;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(id)])) return ZW_UNAVAILABLE;
    if (ev->kind < ZW_SYNTH_DOWN || ev->kind > ZW_SYNTH_FLAGS) return ZW_FAILED;
    ZrWin *w = lookup(id);
    if (!w) return ZW_STALE;
    if (w->inspect_batch && ev->kind <= ZW_SYNTH_EXIT) return ZW_UNAVAILABLE;
    if (zs_alerts_window_blocked((__bridge void *)w->window)) return ZW_UNAVAILABLE;
    return synth_main(w, *ev) ? ZW_OK : ZW_UNAVAILABLE;
}

int zw_inspect_key_app(const zw_synth *ev, zw_id *window) {
    if (!ev || !window) return ZW_FAILED;
    *window = 0;
    if (!pthread_main_np()) return ZW_FAILED;
    if (ev->kind != ZW_SYNTH_KEY_DOWN && ev->kind != ZW_SYNTH_KEY_UP) return ZW_FAILED;
    ZrWin *w = record_of_window(NSApp.keyWindow);
    if (!w) return ZW_STALE;
    *window = w->id;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(w->id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(w->id)])) return ZW_UNAVAILABLE;
    if (zs_alerts_window_blocked((__bridge void *)w->window)) return ZW_UNAVAILABLE;
    const bool saved = g_synth_via_app;
    g_synth_via_app = true;
    const bool ok = synth_main(w, *ev);
    g_synth_via_app = saved;
    return ok ? ZW_OK : ZW_UNAVAILABLE;
}

// ---- AI0c private batch automation (S0e): a whole drag or scroll gesture from one call (window.h zw_inspect_*). The drag is built
// from the same synthesized NSEvents as zw_request_synth and reaches the view through -[NSWindow sendEvent:]; a scroll is an actual
// CGEvent wrapped by +[NSEvent eventWithCGEvent:] and handed to this window's content view, whose scrollWheel: normalizes it and
// calls host.on_wheel. Neither helper calls the host's input or wheel callback itself, holds a mutex or serves the main queue: the
// caller is on the main thread and gets one turn.
enum { ZW_INSPECT_DRAG_MIN = 2, ZW_INSPECT_DRAG_MAX = 64, ZW_INSPECT_SCROLL_MAX = 64 };

// What these two helpers answer once the first event has been handed over and the batch cannot finish: interrupted, effects may
// have happened (a delivered prefix, or the work of a callback that hid or closed the window). It shares ZW_TIMEOUT's number, but in
// this private path it never means "nothing ran": there is no rollback and no retry. Every -1/-2/-4 answer above is decided before
// the first delivery and has no effects.
enum { ZW_INSPECT_INTERRUPTED = -5 };

// window.h phase codes (0 none, 1 began, 2 stationary, 3 changed, 4 ended, 5 cancelled, 6 mayBegin) as NSEventPhase bits (what the
// view reports), and as the CGEvent scroll fields. A fake phase is never substituted: the CGEvent format has no stationary phase and
// its momentum phases are begin/continue/end only, so those codes have no event and the batch is refused.
static uint32_t inspect_phase_bits(uint32_t code) {
    switch (code) {
    case 0: return 0;
    case 1: return ZW_WHEEL_BEGAN;
    case 2: return ZW_WHEEL_STATIONARY;
    case 3: return ZW_WHEEL_CHANGED;
    case 4: return ZW_WHEEL_ENDED;
    case 5: return ZW_WHEEL_CANCELLED;
    case 6: return ZW_WHEEL_MAY_BEGIN;
    default: return UINT32_MAX;
    }
}
static int64_t inspect_cg_phase(uint32_t code) {
    switch (code) {
    case 0: return 0;
    case 1: return kCGScrollPhaseBegan;
    case 3: return kCGScrollPhaseChanged;
    case 4: return kCGScrollPhaseEnded;
    case 5: return kCGScrollPhaseCancelled;
    case 6: return kCGScrollPhaseMayBegin;
    default: return -1;  // stationary: no CGEvent phase
    }
}
static int64_t inspect_cg_momentum(uint32_t code) {
    switch (code) {
    case 0: return kCGMomentumScrollPhaseNone;
    case 1: return kCGMomentumScrollPhaseBegin;
    case 3: return kCGMomentumScrollPhaseContinue;
    case 4: return kCGMomentumScrollPhaseEnd;
    default: return -1;  // stationary/cancelled/may begin: no CGEvent momentum phase
    }
}
static CGEventFlags inspect_cg_flags(uint32_t m) {
    CGEventFlags f = 0;
    if (m & 1) f |= kCGEventFlagMaskShift;
    if (m & 2) f |= kCGEventFlagMaskControl;
    if (m & 4) f |= kCGEventFlagMaskAlternate;
    if (m & 8) f |= kCGEventFlagMaskCommand;
    return f;
}

static bool inspect_whole(double v) {
    return isfinite(v) && fabs(v) <= 1000000.0 && v == trunc(v);
}

// AppKit exposes integer point deltas even when CG stores fractional fixed-point values.
// Keep the original precise f32 pair alongside the event; still verify its location, precision
// and phases, and require exact AppKit delta readback for legacy line wheels.
static NSEvent *inspect_scroll_event(ZrWin *w, float x, float y, CGPoint at, const zw_inspect_scroll *s, uint32_t modifiers) {
    const bool precise = s->precise != 0;
    const double dx = (double)s->delta_x, dy = (double)s->delta_y;
    const uint32_t phase_bits = inspect_phase_bits(s->phase), momentum_bits = inspect_phase_bits(s->momentum_phase);
    const int64_t cg_phase = inspect_cg_phase(s->phase), cg_momentum = inspect_cg_momentum(s->momentum_phase);
    if (phase_bits == UINT32_MAX || momentum_bits == UINT32_MAX || cg_phase < 0 || cg_momentum < 0) return nil;
    CGEventRef cg = CGEventCreateScrollWheelEvent2(NULL, precise ? kCGScrollEventUnitPixel : kCGScrollEventUnitLine, 2, 0, 0, 0);
    if (!cg) return nil;
    CGEventSetTimestamp(cg, (CGEventTimestamp)([NSProcessInfo processInfo].systemUptime * 1e9));
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventIsContinuous, precise ? 1 : 0);
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventDeltaAxis1, (int64_t)round(dy));
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventDeltaAxis2, (int64_t)round(dx));
    CGEventSetDoubleValueField(cg, kCGScrollWheelEventFixedPtDeltaAxis1, dy);
    CGEventSetDoubleValueField(cg, kCGScrollWheelEventFixedPtDeltaAxis2, dx);
    CGEventSetDoubleValueField(cg, kCGScrollWheelEventPointDeltaAxis1, dy);
    CGEventSetDoubleValueField(cg, kCGScrollWheelEventPointDeltaAxis2, dx);
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventScrollPhase, cg_phase);
    CGEventSetIntegerValueField(cg, kCGScrollWheelEventMomentumPhase, cg_momentum);
    CGEventSetFlags(cg, inspect_cg_flags(modifiers));
    CGEventSetLocation(cg, at);
    NSEvent *e = [NSEvent eventWithCGEvent:cg];
    CFRelease(cg);
    if (!e || (e.hasPreciseScrollingDeltas != NO) != precise) return nil;
    if (!precise && ((double)e.scrollingDeltaX != dx || (double)e.scrollingDeltaY != dy)) return nil;
    if (e.phase != (NSEventPhase)phase_bits || e.momentumPhase != (NSEventPhase)momentum_bits) return nil;
    NSPoint back = [w->view convertPoint:e.locationInWindow fromView:nil];
    if (!isfinite((double)back.x) || !isfinite((double)back.y)) return nil;
    if ((float)back.x != x || (float)(w->view.bounds.size.height - back.y) != y) return nil;
    return e;
}

// The mouse factory carries a view point through a window coordinate. A point the event cannot represent exactly would be delivered
// somewhere else, so every point is created and discarded (nothing is delivered) before the press; a failure to carry one is a
// zero-effect refusal. The factory call is the same one synth_main delivers with (no second injection route).
static bool inspect_drag_geometry(ZrWin *w, const zw_inspect_point *points, uint32_t count) {
    const CGFloat h = w->view.bounds.size.height;
    const NSInteger wn = w->window.windowNumber;
    for (uint32_t i = 0; i < count; i++) {
        NSPoint at = [w->view convertPoint:NSMakePoint(points[i].x, h - points[i].y) toView:nil];
        NSEvent *e = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:at modifierFlags:0 timestamp:0
                                    windowNumber:wn context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER clickCount:1 pressure:1];
        if (!e) return false;
        NSPoint back = [w->view convertPoint:e.locationInWindow fromView:nil];
        // The same finite guard as the scroll readback: a non-finite point is a broken representation even where the comparison
        // against the requested value would not catch it on its own.
        if (!isfinite((double)back.x) || !isfinite((double)back.y)) return false;
        if ((float)back.x != points[i].x || (float)(h - back.y) != points[i].y) return false;
    }
    return true;
}

// Physical input can conflict even if no down reached this view.
static bool inspect_pointer_busy(ZrWin *w) {
    return w->inspect_batch || w->synth_held || (!w->test_input && [NSEvent pressedMouseButtons] != 0);
}

int zw_inspect_drag_now(zw_id id, const zw_inspect_point *points, uint32_t count, uint32_t modifiers) {
    if (!points || count < ZW_INSPECT_DRAG_MIN || count > ZW_INSPECT_DRAG_MAX || modifiers > 15) return ZW_FAILED;
    for (uint32_t i = 0; i < count; i++) {
        if (!isfinite(points[i].x) || !isfinite(points[i].y)) return ZW_FAILED;
    }
    if (!pthread_main_np()) return ZW_FAILED;
    if (!zw_slot_live(id)) return ZW_STALE;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(id)])) return ZW_UNAVAILABLE;
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w) return ZW_STALE;
        if (!w->ready || !w->window || !w->view || w->hidden) return ZW_UNAVAILABLE;
        if (zs_alerts_window_blocked((__bridge void *)w->window)) return ZW_UNAVAILABLE;
        if (!w->host.on_input) return ZW_UNAVAILABLE;  // the view would drop every event: refuse instead of claiming delivery
        if (inspect_pointer_busy(w)) return ZW_UNAVAILABLE;
        if (!inspect_drag_geometry(w, points, count)) return ZW_UNAVAILABLE;  // every point must round-trip before the press
        w->inspect_batch = 1;
        int rc = ZW_OK;
        const uint32_t logical_button = (modifiers & 2) != 0 ? 1 : 0; // mouseDown: maps the synthetic left Control-click
        // N points produce N + 1 events, including the press and release.
        for (uint32_t i = 0; i <= count; i++) {
            const zw_inspect_point *p = &points[i < count ? i : count - 1];
            zw_synth ev;
            memset(&ev, 0, sizeof ev);
            ev.kind = i == 0 ? ZW_SYNTH_DOWN : (i == count ? ZW_SYNTH_UP : ZW_SYNTH_MOVE);
            ev.button = 0;  // primary only: AppKit turns a Control press into its secondary click, as for a physical one
            ev.modifiers = modifiers;
            ev.x = p->x;
            ev.y = p->y;
            ev.repeat = 1;
            // Even a failed dispatch may have effects.
            if (!synth_main(w, ev)) { rc = ZW_INSPECT_INTERRUPTED; break; }
            // A callback may have closed, hidden or released the window: the id is resolved again before the record is read.
            ZrWin *cur = lookup(id);
            if (!cur) { rc = ZW_INSPECT_INTERRUPTED; w = nil; break; }  // the record went with the window
            w = cur;
            if (!w->ready || !w->window || !w->view || w->hidden || (ev.kind != ZW_SYNTH_UP && !(w->synth_held & 1))) { rc = ZW_INSPECT_INTERRUPTED; break; }
        }
        if (rc != ZW_OK && w && (w->synth_held & 1)) {
            // synth_main sets the exclusively admitted bit before delivery.
            w->synth_held &= ~(uint32_t)1;
            if (w->view) w->view->_secondaryButtons[ZW_POINTER_MOUSE].control_left = ZR_SECONDARY_IDLE;
            pointer_cancel_main(w, ZW_IN_POINTER_BUTTON_CANCEL, logical_button);
        }
        if (w && lookup(id) == w) w->inspect_batch = 0;
        return rc;
    }
}

int zw_inspect_hover_now(zw_id id, const zw_inspect_point *points, uint32_t count, uint32_t modifiers) {
    if (!points || count < ZW_INSPECT_DRAG_MIN || count > ZW_INSPECT_DRAG_MAX || modifiers > 15) return ZW_FAILED;
    for (uint32_t i = 0; i < count; i++) {
        if (!isfinite(points[i].x) || !isfinite(points[i].y)) return ZW_FAILED;
    }
    if (!pthread_main_np()) return ZW_FAILED;
    if (!zw_slot_live(id)) return ZW_STALE;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(id)])) return ZW_UNAVAILABLE;
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w) return ZW_STALE;
        if (!w->ready || !w->window || !w->view || w->hidden) return ZW_UNAVAILABLE;
        if (zs_alerts_window_blocked((__bridge void *)w->window)) return ZW_UNAVAILABLE;
        if (!w->host.on_input) return ZW_UNAVAILABLE;
        if (inspect_pointer_busy(w)) return ZW_UNAVAILABLE;
        if (!inspect_drag_geometry(w, points, count)) return ZW_UNAVAILABLE;  // every point must round-trip before the first move
        w->inspect_batch = 1;
        int rc = ZW_OK;
        for (uint32_t i = 0; i < count; i++) {
            zw_synth ev;
            memset(&ev, 0, sizeof ev);
            ev.kind = ZW_SYNTH_MOVE;
            ev.modifiers = modifiers;
            ev.x = points[i].x;
            ev.y = points[i].y;
            ev.repeat = 1;
            if (!synth_main(w, ev)) { rc = ZW_INSPECT_INTERRUPTED; break; }
            ZrWin *cur = lookup(id);
            if (!cur) { rc = ZW_INSPECT_INTERRUPTED; w = nil; break; }
            w = cur;
            if (!w->ready || !w->window || !w->view || w->hidden) { rc = ZW_INSPECT_INTERRUPTED; break; }
        }
        ZrWin *cur = lookup(id);
        if (cur && cur == w) w->inspect_batch = 0;
        return rc;
    }
}

int zw_inspect_scroll_now(zw_id id, float x, float y, const zw_inspect_scroll *events, uint32_t count, uint32_t modifiers) {
    if (!events || count == 0 || count > ZW_INSPECT_SCROLL_MAX || modifiers > 15) return ZW_FAILED;
    if (!isfinite(x) || !isfinite(y)) return ZW_FAILED;
    // Everything is admitted before the first event: a batch that cannot be carried exactly delivers nothing.
    for (uint32_t i = 0; i < count; i++) {
        const zw_inspect_scroll *s = &events[i];
        if (!isfinite(s->delta_x) || !isfinite(s->delta_y) || s->precise > 1) return ZW_FAILED;
        if (inspect_phase_bits(s->phase) == UINT32_MAX || inspect_phase_bits(s->momentum_phase) == UINT32_MAX) return ZW_FAILED;
        if (inspect_cg_phase(s->phase) < 0 || inspect_cg_momentum(s->momentum_phase) < 0) return ZW_UNAVAILABLE;
        const bool ok = s->precise ? (fabs(s->delta_x) <= 32767 && fabs(s->delta_y) <= 32767)
                                   : (inspect_whole(s->delta_x) && inspect_whole(s->delta_y));
        if (!ok) return ZW_UNAVAILABLE;
    }
    if (!pthread_main_np()) return ZW_FAILED;
    if (!zw_slot_live(id)) return ZW_STALE;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(id)])) return ZW_UNAVAILABLE;
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w) return ZW_STALE;
        if (!w->ready || !w->window || !w->view || w->hidden) return ZW_UNAVAILABLE;
        if (zs_alerts_window_blocked((__bridge void *)w->window)) return ZW_UNAVAILABLE;
        if (!w->host.on_wheel) return ZW_UNAVAILABLE;  // the view would drop every event: refuse instead of claiming delivery
        if (w->inspect_batch) return ZW_UNAVAILABLE;
        w->inspect_batch = 1;
        NSMutableArray<NSEvent *> *built = [NSMutableArray arrayWithCapacity:count];
        // A window-less NSEvent reports a screen point. Encode the desired window-base point in that frame because scrollWheel:
        // converts locationInWindow from window base; do not add the target window's desktop origin. Verify the round-trip above.
        const NSPoint base = [w->view convertPoint:NSMakePoint(x, w->view.bounds.size.height - y) toView:nil];
        const CGPoint at = CGPointMake(base.x, (double)primary_height() - base.y);
        int rc = ZW_OK;
        for (uint32_t i = 0; i < count; i++) {
            NSEvent *e = inspect_scroll_event(w, x, y, at, &events[i], modifiers);
            if (!e) { rc = ZW_UNAVAILABLE; break; }  // no event was delivered yet: the whole batch is refused
            [built addObject:e];
        }
        for (uint32_t i = 0; i < count && rc == ZW_OK; i++) {
            // The first scrollWheel: is the point of no return: the view's host callback runs inside it.
            w->synth_depth++;
            if (events[i].precise) {
                [w->view deliverWheel:built[i] deltaX:events[i].delta_x deltaY:events[i].delta_y];
            } else {
                [w->view scrollWheel:built[i]];
            }
            ZrWin *cur = lookup(id);
            if (!cur) { rc = ZW_INSPECT_INTERRUPTED; w = nil; break; }  // a callback closed the window: no record left to restore
            w = cur;
            w->synth_depth--;
            if (!w->ready || !w->window || !w->view || w->hidden ||
                zs_alerts_window_blocked((__bridge void *)w->window)) rc = ZW_INSPECT_INTERRUPTED;
        }
        ZrWin *cur = lookup(id);
        if (cur && cur == w) w->inspect_batch = 0;
        return rc;
    }
}
#endif
