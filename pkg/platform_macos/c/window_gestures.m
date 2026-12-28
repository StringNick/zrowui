// AppKit rotation and multi-touch gesture category on ZrView (W2-2).
#include "window_internal.h"
#include <math.h>
#include <float.h>
#include <string.h>

static uint64_t g_next_touch_id = 1;

void zw_gestures_setup_view(ZrView *view) {
    if (!view) return;
    if (@available(macOS 10.12.2, *)) {
        view.allowedTouchTypes = NSTouchTypeMaskDirect | NSTouchTypeMaskIndirect;
    }
    view.wantsRestingTouches = NO;
}

static NSPoint touch_view_pos(ZrView *view, NSTouch *t) {
    if (@available(macOS 10.12.2, *)) {
        if (t.type == NSTouchTypeDirect) {
            NSPoint p = [t locationInView:view];
            return NSMakePoint(p.x, view.bounds.size.height - p.y);
        }
    }
    NSPoint norm = t.normalizedPosition;
    NSSize b = view.bounds.size;
    return NSMakePoint(norm.x * b.width, (1.0 - norm.y) * b.height);
}

static BOOL touch_is_indirect(NSTouch *t) {
    if (@available(macOS 10.12.2, *)) {
        return t.type == NSTouchTypeIndirect;
    }
    return YES;
}

static uint64_t touch_id_for(ZrView *view, NSTouch *t, BOOL alloc_if_missing, BOOL remove_after) {
    id key = t.identity;
    if (!key) return 0;
    if (!view->_touchIds) view->_touchIds = [NSMutableDictionary dictionary];
    NSNumber *existing = view->_touchIds[key];
    uint64_t oid = existing ? existing.unsignedLongLongValue : 0;
    if (oid == 0 && alloc_if_missing) {
        oid = g_next_touch_id++;
        if (g_next_touch_id == 0) g_next_touch_id = 1;
        view->_touchIds[key] = @(oid);
    }
    if (remove_after && existing) {
        [view->_touchIds removeObjectForKey:key];
    }
    return oid;
}

@implementation ZrView (Gestures)

- (void)rotateWithEvent:(NSEvent *)e {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.on_rotate) return;
    if (w->test_input && w->synth_depth == 0) return;
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    const double x = p.x;
    const double y = self.bounds.size.height - p.y;
    // NSEvent.rotation is counterclockwise degrees; core transform & wire use clockwise radians.
    const double rot_rad = -(double)e.rotation * (M_PI / 180.0);
    const double stamp = e.timestamp * 1e9;
    if (!isfinite(x) || !isfinite(y) || !isfinite(rot_rad) || fabs(x) > FLT_MAX || fabs(y) > FLT_MAX || fabs(rot_rad) > FLT_MAX) return;
    if (!(stamp >= 0 && stamp < 0x1p64)) return;
    zw_rotate ev;
    memset(&ev, 0, sizeof ev);
    ev.x = (float)x;
    ev.y = (float)y;
    ev.rotation = (float)rot_rad;
    ev.velocity = 0.0f;
    ev.modifiers = zw_modifiers_of(e.modifierFlags);
    ev.phase = zw_wheel_phase(e.phase);
    ev.timestamp_ns = (uint64_t)stamp;
    w->host.on_rotate(w->host.user, &ev);
}

- (void)deliverTouches:(NSEvent *)e phase:(NSTouchPhase)phase action:(uint32_t)action {
    ZrWin *w = _win;
    if (!w || !w->ready || !w->host.on_touch) return;
    if (w->test_input && w->synth_depth == 0) return;
    NSSet<NSTouch *> *set = [e touchesMatchingPhase:phase inView:nil];
    if (set.count == 0) return;
    const uint32_t mods = zw_modifiers_of(e.modifierFlags);
    const uint64_t ts = zw_timestamp_ns(e);
    const BOOL is_end = (action == ZW_TOUCH_END || action == ZW_TOUCH_CANCEL);
    for (NSTouch *t in set) {
        const uint64_t oid = touch_id_for(self, t, action == ZW_TOUCH_START || action == ZW_TOUCH_MOVE, is_end);
        if (oid == 0) continue;
        NSPoint pt = touch_view_pos(self, t);
        if (!isfinite(pt.x) || !isfinite(pt.y) || fabs(pt.x) > FLT_MAX || fabs(pt.y) > FLT_MAX) continue;
        zw_touch ev;
        memset(&ev, 0, sizeof ev);
        ev.os_id = oid;
        ev.timestamp_ns = ts;
        ev.x = (float)pt.x;
        ev.y = (float)pt.y;
        ev.force = 0.0f;
        ev.radius_x = 0.0f;
        ev.radius_y = 0.0f;
        ev.action = action;
        ev.modifiers = mods;
        ev.indirect = touch_is_indirect(t) ? 1 : 0;
        // Direct AppKit touches do not emit synthetic mouse events on macOS unless core synthesizes them; indirect trackpad touches never do.
        ev.synth_pointer = ev.indirect ? 0 : 1;
        w->host.on_touch(w->host.user, &ev);
    }
}

- (void)touchesBeganWithEvent:(NSEvent *)e {
    [self deliverTouches:e phase:NSTouchPhaseBegan action:ZW_TOUCH_START];
}

- (void)touchesMovedWithEvent:(NSEvent *)e {
    [self deliverTouches:e phase:NSTouchPhaseMoved action:ZW_TOUCH_MOVE];
}

- (void)touchesEndedWithEvent:(NSEvent *)e {
    [self deliverTouches:e phase:NSTouchPhaseEnded action:ZW_TOUCH_END];
}

- (void)touchesCancelledWithEvent:(NSEvent *)e {
    [self deliverTouches:e phase:NSTouchPhaseCancelled action:ZW_TOUCH_CANCEL];
}

@end
