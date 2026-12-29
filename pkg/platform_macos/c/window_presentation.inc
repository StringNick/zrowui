// A focusable flyout panel becomes key WITHOUT activating the application (it is non-activating; an accessory tray app stays inactive and
// the user's frontmost app stays frontmost). An inactive application can defer makeKeyAndOrderFront:, so key status is asserted afterwards
// with makeKeyWindow, and the content view takes the first responder so the keys the key panel receives reach the zrowui routing.
static void panel_make_key(ZrWin *w) {
    NSWindow *win = w->window;
    [win makeKeyAndOrderFront:nil];
    if (!win.isKeyWindow) [win makeKeyWindow];
    if (w->view && win.firstResponder != w->view) [win makeFirstResponder:w->view];
}

static void start_initial_state(ZrWin *w) {
    const uint32_t state = w->initial_state;
    w->initial_state = ZW_INITIAL_NORMAL;
    if (state == ZW_INITIAL_MINIMIZED && !w->window.isMiniaturized) [w->window miniaturize:nil];
    if (state == ZW_INITIAL_FULLSCREEN && !(w->window.styleMask & NSWindowStyleMaskFullScreen)) {
        w->entering_initial_fullscreen = true;
        [w->window toggleFullScreen:nil];  // the AppKit delegate reports the actual transition
    }
}

void zw_show(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window) return;
        w->hidden = false;
        w->shown_once = true;
        if (w->off_screen) return;
        if (w->panel) {
            const BOOL was_visible = w->window.isVisible;
            if (w->fade && !was_visible && !zw_reduced_motion()) w->window.alphaValue = 0;
            if (w->focusable) panel_make_key(w);
            [w->window orderFrontRegardless];
            fade_in(w, was_visible);
            flyout_monitors_install(w);
            notify_state(w);
            return;
        }
        ensure_regular_activation();
#ifdef ZR_TEST_HOOKS
        if (cross_key_a_mode() && cross_key_state == 0) {
            cross_key_wid = id;
            cross_key_state = 1;
            cross_key_requested = NO;
            cross_key_shows_done = NO;
            NSWindow *awin = w->window;
            cross_key_active_obs = [[NSNotificationCenter defaultCenter] addObserverForName:NSApplicationDidBecomeActiveNotification object:nil queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
                (void)note;
                cross_key_try_request();
                cross_key_check_ready();
            }];
            cross_key_key_obs = [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidBecomeKeyNotification object:awin queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *note) {
                (void)note;
                cross_key_check_ready();
            }];
        }
#endif
        const BOOL was_visible = w->window.isVisible;
        if (w->fade && !was_visible && !zw_reduced_motion()) w->window.alphaValue = 0;
        if (w->inactive && !NSApp.isActive) {
            [w->window orderFront:nil];
            [w->window makeKeyWindow];
            fade_in(w, was_visible);
            if (w->initial_state != ZW_INITIAL_FULLSCREEN) start_initial_state(w);
            notify_state(w);
            return;
        }
        [w->window makeKeyAndOrderFront:nil];
        [w->window orderFrontRegardless];
        fade_in(w, was_visible);
        [CATransaction flush];
        if (zl_is_launched()) {
            [NSApp activateIgnoringOtherApps:YES];
        } else {
            zl_defer_activate();
        }
        start_initial_state(w);
        notify_state(w);
#ifdef ZR_TEST_HOOKS
        if (cross_key_a_mode() && cross_key_state == 1 && !cross_key_shows_done && id != cross_key_wid) {
            cross_key_shows_done = YES;
            cross_key_try_request();
        }
#endif
    }
}

int zw_focus(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window) return ZW_STALE;
        if (w->hidden) return ZW_UNAVAILABLE;
        if (w->panel) {
            if (!w->focusable) return ZW_UNAVAILABLE;
            panel_make_key(w);
            notify_state(w);
            return ZW_OK;
        }
        [w->window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        start_initial_state(w);
        notify_state(w);
        return ZW_OK;
    }
}
