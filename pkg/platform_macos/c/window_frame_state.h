// Internal implementation included by window.m after the window records, `window_is_key`, `primary_height`, `display_id_of` and `titlebar_band`
// are defined: the window's frame and state as window.h states them (zw_frame_state), and the key bit alone for a frame (zw_is_key).
#include "zrowui_consts.h"

int zw_is_key(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        return w && w->window && window_is_key(w) ? 1 : 0;
    }
}

void zw_frame_state(zw_id id, zw_state *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window) return;
        NSRect c = [w->window contentRectForFrameRect:w->window.frame];
        out->x = (float)c.origin.x;
        out->y = (float)(primary_height() - c.origin.y - c.size.height);
        out->w = (float)c.size.width;
        out->h = (float)c.size.height;
        out->scale = (float)w->window.backingScaleFactor;
        if (window_is_key(w)) out->flags |= 1;
        if (w->window.isMainWindow) out->flags |= 2;
        if (w->entering_initial_fullscreen) out->flags |= ZROWUI_WINDOW_EV_FULLSCREEN_ENTERING;
        else if (w->exiting_fullscreen || (w->window.styleMask & NSWindowStyleMaskFullScreen)) out->flags |= ZROWUI_WINDOW_EV_FULLSCREEN;
        else if (w->initial_state == ZW_INITIAL_FULLSCREEN) out->flags |= ZROWUI_WINDOW_EV_FULLSCREEN_DEFERRED;
        if (w->window.isMiniaturized) out->flags |= 8;
        if (w->window.isZoomed && !(w->window.styleMask & NSWindowStyleMaskFullScreen)) out->flags |= 16;
        const NSRect f = w->window.frame;
        out->fx = (float)f.origin.x;
        out->fy = (float)(primary_height() - f.origin.y - f.size.height);
        out->fw = (float)f.size.width;
        out->fh = (float)f.size.height;
        out->display = display_id_of(w->window.screen);
        out->titlebar = (float)titlebar_band(w);
    }
}
