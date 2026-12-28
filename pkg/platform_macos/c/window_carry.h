// Internal implementation included by window.m after the window records, `lookup`, `primary_height`, `alpha_animate` and `double_click_action`.
// Windows that a person carries (window.h): the drag of a window by its own views, where the pointer is, and what lies under it.

uint32_t zw_drag_start(zw_id id) {
    if (!pthread_main_np()) return ZW_DRAG_NONE;
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window || w->hidden) return ZW_DRAG_NONE;
        NSEvent *press = w->last_press;
        w->last_press = nil;
        // One press starts one drag, and only while the button is still down: a host reads its events later than AppKit sends them.
        if (!press) return ZW_DRAG_NONE;
        w->drag_gesture = YES;
        if (press.clickCount == 2) {
            double_click_action(w->window);
            return ZW_DRAG_DOUBLE_CLICK;
        }
        if (!([NSEvent pressedMouseButtons] & 1)) {
            // Let go before the host came to it: a click, which moves nothing. Its release may have been the application's already.
            w->drag_gesture = NO;
            return ZW_DRAG_CLICK;
        }
        if (w->window.styleMask & NSWindowStyleMaskFullScreen) return ZW_DRAG_CLICK;
        [w->window performWindowDragWithEvent:press];
        return ZW_DRAG_MOVES;
    }
}

int zw_pointer_now(float *x, float *y, uint32_t *buttons, uint32_t *modifiers) {
    if (!x || !y || !buttons || !modifiers || !pthread_main_np()) return ZW_FAILED;
    const NSPoint at = [NSEvent mouseLocation];
    *x = (float)at.x;
    *y = (float)(primary_height() - at.y);
    *buttons = (uint32_t)[NSEvent pressedMouseButtons];
    *modifiers = modifiers_of([NSEvent modifierFlags]);
    return ZW_OK;
}

zw_id zw_window_under(float x, float y, zw_id below) {
    if (!pthread_main_np()) return 0;
    @autoreleasepool {
        ZrWin *top = below ? lookup(below) : nil;
        const NSInteger over = top && top->window ? top->window.windowNumber : 0;
        const NSInteger hit = [NSWindow windowNumberAtPoint:NSMakePoint(x, primary_height() - y) belowWindowWithWindowNumber:over];
        if (hit <= 0) return 0;
        for (int i = 0; i < ZW_MAX_WINDOWS; i++) {
            ZrWin *w = g_rec[i];
            if (w && w->ready && !w->hidden && !w->panel && w->window.windowNumber == hit) return w->id;
        }
        return 0;
    }
}

int zw_set_alpha(zw_id id, float alpha, uint32_t ms) {
    if (!pthread_main_np()) return ZW_FAILED;
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window) return ZW_STALE;
        const CGFloat to = fmin(fmax((CGFloat)alpha, 0), 1);
        w->fade_gen++;
        if (ms == 0 || zw_reduced_motion()) {
            w->fading = false;
            // Through the animator with no duration: a running fade would go on over a plain set.
            [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
                context.duration = 0;
                w->window.animator.alphaValue = to;
            }];
            w->window.alphaValue = to;
        } else {
            alpha_animate(w, to, (NSTimeInterval)ms / 1000.0, nil);
        }
        return ZW_OK;
    }
}
