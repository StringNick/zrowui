// Internal implementation included by window.m after the window records, `lookup`, `notify_state` and `primary_height` are defined.
// FR-9 (window.h): the window commands. The state notifications AppKit sends for them (miniaturize, zoom through a resize, full screen) report
// `window_state`; nothing is assumed here.
int zw_command(zw_id id, uint32_t command, uint32_t arg, const float rect[4]) {
    if (!pthread_main_np()) return ZW_FAILED;
    @autoreleasepool {
        if (command == 6) {
            if (id != 0) return ZW_FAILED;
            [NSApp arrangeInFront:nil];
            return ZW_OK;
        }
        ZrWin *w = lookup(id);
        if (!w || !w->window) return ZW_STALE;
        if (w->hidden) return ZW_UNAVAILABLE;
        NSWindow *win = w->window;
        const BOOL full = (win.styleMask & NSWindowStyleMaskFullScreen) != 0;
        switch (command) {
        case 1:
            if (arg && !win.isMiniaturized) [win miniaturize:nil];
            else if (!arg && win.isMiniaturized) [win deminiaturize:nil];
            break;
        case 2:
            if (full || win.isMiniaturized) return ZW_UNAVAILABLE;
            if ((arg != 0) != (win.isZoomed != NO)) [win zoom:nil];
            break;
        case 3:
            if (w->panel || !(win.collectionBehavior & NSWindowCollectionBehaviorFullScreenPrimary)) {
                if (arg) return ZW_UNAVAILABLE;
                break;
            }
            if (w->entering_initial_fullscreen || w->exiting_fullscreen) return ZW_UNAVAILABLE;
            if ((arg != 0) != full) {
                w->entering_initial_fullscreen = arg != 0;
                w->exiting_fullscreen = arg == 0;
                [win toggleFullScreen:nil];
            }
            break;
        case 4:
            if (full) return ZW_UNAVAILABLE;
            [win center];
            break;
        case ZROWUI_WINDOW_COMMAND_RESTORE_FRAME: {
            if (full || win.isMiniaturized || win.isZoomed || w->entering_initial_fullscreen || w->exiting_fullscreen || !rect) return ZW_UNAVAILABLE;
            w->initial_state = ZW_INITIAL_NORMAL;
            const NSRect content = NSMakeRect(rect[0], primary_height() - rect[1] - rect[3], rect[2], rect[3]);
            [win setFrame:[win frameRectForContentRect:content] display:YES];
            break;
        }
        case 5: {
            if (full || !rect) return ZW_UNAVAILABLE;
            if (!(rect[2] > 0 && rect[3] > 0)) return ZW_FAILED;
            const NSRect frame = NSMakeRect(rect[0], primary_height() - rect[1] - rect[3], rect[2], rect[3]);
            [win setFrame:frame display:YES];
            break;
        }
        default:
            return ZW_FAILED;
        }
        notify_state(w);
        return ZW_OK;
    }
}
