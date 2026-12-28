// WebView v1 (docs/decisions/webview.md, W2-5): AppKit ZrView category & window layer hooks.
// Keeps `window.m` well within its line ceiling. Main thread only; ARC enabled.
#import <Cocoa/Cocoa.h>
#include "window_internal.h"
#include "webview.h"

@implementation ZrView (WebView)

- (NSView *)hitTest:(NSPoint)point {
    ZrWin *w = _win;
    if (w && w->ready && !w->hidden && w->webview_count > 0 && w->host.webview_hit) {
        NSPoint localPt = [self convertPoint:point fromView:self.superview];
        if (NSPointInRect(localPt, self.bounds)) {
            float vx = (float)localPt.x;
            float vy = self.isFlipped ? (float)localPt.y : (float)(self.bounds.size.height - localPt.y);
            if (w->host.webview_hit(w->host.user, vx, vy)) {
                return nil; // Pass hit through ZrView down to the WKWebView positioned NSWindowBelow it.
            }
        }
    }
    return [super hitTest:point];
}

- (id)webviewChildForNode:(uint32_t)node generation:(uint32_t)generation {
    ZrWin *w = _win;
    if (!w || !w->ready || w->hidden || !w->host.webview_ax_child) return nil;
    void *h = w->host.webview_ax_child(w->host.user, node, generation);
    if (!h) return nil;
    return (__bridge id)zrw_webview_ax_object(h);
}

@end
