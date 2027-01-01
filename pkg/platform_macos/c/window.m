// See window.h. Objective-C with ARC; everything except the two zw_request_* entry points runs on the main thread.
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#include <math.h>
#include <float.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "window.h"
#include "loop.h"
#include "services.h"
#include "key_trace.h"
#include "menu_scope.h"
#include "services_internal.h"
#include "ax_node_element.h"
#include "window_internal.h"
#ifdef ZR_TEST_HOOKS
#include "ui_snapshot.h"
#endif

#ifdef ZR_TEST_HOOKS
static void kt(const char *fmt, ...) {
    if (!zw_key_trace_enabled()) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    zw_key_trace_line(line);
}
#else
#define kt(...) ((void)0)
#endif

// ---- the window table
// A window id is {generation:32, slot:32}. Slots are handed out lowest-free-first, so the first window is slot 0 and ids are
// never reused (a slot's generation rises with every window opened in it). Everything that crosses threads or the main queue
// names a window by id and re-resolves it on the main thread: a queued resize, close or synthesized event for a window that
// has since closed (or whose slot was reused) finds a different generation and is dropped, per window.
// Threads: slot acquire/release and every ZrWin field belong to the main thread; g_live is the only table state other threads
// read (zw_slot_live and the zw_request_* checks).
#define ZW_SLOT_OF(id) ((uint32_t)(id))
#define ZW_GEN_OF(id) ((uint32_t)((id) >> 32))
#ifdef ZR_TEST_HOOKS
static _Atomic uint64_t g_fullscreen_enter_seq[ZW_MAX_WINDOWS];
#endif
static _Atomic uint64_t g_live[ZW_MAX_WINDOWS];      // the id of the live window in each slot, 0 when free
static _Atomic bool g_live_test_input[ZW_MAX_WINDOWS]; // the window in the slot allows zw_request_synth
static _Atomic bool g_live_automation[ZW_MAX_WINDOWS]; // AI0c: the window in the slot allows the inspector's synthetic actions
static uint32_t g_slot_gen[ZW_MAX_WINDOWS];          // main thread: the generation of the last window opened in each slot

int zw_slot_acquire(zw_id *out) {
    for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (atomic_load_explicit(&g_live[i], memory_order_acquire) != 0) continue;
        uint32_t gen = ++g_slot_gen[i];
        if (gen == 0) gen = ++g_slot_gen[i];  // a wrapped generation must not read as "free"
        const zw_id id = ((uint64_t)gen << 32) | i;
#ifdef ZR_TEST_HOOKS
        atomic_store_explicit(&g_fullscreen_enter_seq[i], (uint64_t)gen << 32, memory_order_release);
#endif
        atomic_store_explicit(&g_live[i], id, memory_order_release);
        *out = id;
        return ZW_OK;
    }
    return ZW_FULL;
}

void zw_slot_release(zw_id id) {
    const uint32_t i = ZW_SLOT_OF(id);
    if (i >= ZW_MAX_WINDOWS || ZW_GEN_OF(id) == 0) return;
    uint64_t expected = id;
    atomic_compare_exchange_strong(&g_live[i], &expected, 0);  // a stale id releases nothing
    if (expected == id) {
        atomic_store(&g_live_test_input[i], false);
        atomic_store(&g_live_automation[i], false);
    }
}

int zw_slot_live(zw_id id) {
    const uint32_t i = ZW_SLOT_OF(id);
    return id != 0 && i < ZW_MAX_WINDOWS && atomic_load_explicit(&g_live[i], memory_order_acquire) == id;
}
// Any thread (zrowui_platform_test_residue, a test export): the number of live windows of this process, the slots g_live holds an id in.
int zw_test_live_windows(uint32_t *out) { if (!out) return ZW_FAILED; uint32_t n = 0; for (uint32_t i = 0; i < ZW_MAX_WINDOWS; i++) n += atomic_load_explicit(&g_live[i], memory_order_acquire) != 0; *out = n; return ZW_OK; }

#ifdef ZR_TEST_HOOKS
static uint32_t g_sim_missing;  // tests: see ZW_TXS_SECURE_API
static bool select_source_id(NSString *source_id);
#endif

// ---- one window record
// window.zig `kr_*` and `key_phase_*` mirror these; the key route's packed answer is traced unchanged.
_Static_assert(ZW_KR_OUTCOME_DONE == 1 && ZW_KR_OUTCOME_FORWARD == 2, "window.zig kr_outcome_*");
_Static_assert(ZW_KR_HANDLER_NONE == 0 && ZW_KR_HANDLER_APPLICATION == 1 && ZW_KR_HANDLER_FIELD == 2 && ZW_KR_HANDLER_SURFACE == 3 &&
               ZW_KR_HANDLER_INPUT_METHOD == 4 && ZW_KR_HANDLER_MENU == 5 && ZW_KR_HANDLER_EDIT_CHORD == 6 && ZW_KR_HANDLER_COMPOSITION == 7, "window.zig kr_handler_*");
_Static_assert(ZW_KEY_PHASE_EQUIVALENT == 0 && ZW_KEY_PHASE_DOWN == 1 && ZW_KEY_PHASE_UP == 2 && ZW_KEY_PHASE_FLAGS == 3 && ZW_KEY_PHASE_PRESS == 4, "window.zig key_phase_*");
@implementation ZrWin
- (void)dealloc {
    if (latch_timer) {
        CFRunLoopTimerInvalidate(latch_timer);
        CFRelease(latch_timer);
        latch_timer = NULL;
    }
}
@end

static int g_reduced_override;  // TEST ONLY via zw_test_reduced_motion: 0 system setting, 1 reduced, 2 not reduced
static ZrWin *lookup(zw_id id);
static void apply_traffic(ZrWin *w);  // ZW1: the traffic lights at the window's offset (after anything AppKit lays out again)
static void double_click_action(NSWindow *win);  // ZW1: the system action of a double click on a window-drag region
static void notify_state(ZrWin *w);

#ifdef ZR_TEST_HOOKS
static uint32_t synth_seq_counter;
static uint32_t synth_seq_current;  // the synthetic event being delivered (0 for physical events)
static int app_entry_keys = -1;

// TEST ONLY: the narrow application-entry GUI case sends synthesized key events through -[NSApplication sendEvent:] (the real
// production entry) instead of the targeted direct dispatch. Opt-in, process-wide, and only read from the test synthesizer.
static int app_entry_mode(void) {
    if (app_entry_keys < 0) app_entry_keys = getenv("ZROWUI_TEST_APP_ENTRY") != NULL ? 1 : 0;
    return app_entry_keys;
}

// TEST ONLY setup: bind first-shown A before AppKit calls, but request it only after the second distinct show completes.
// Activation/key observers re-resolve A; readiness requires the setup barrier, the one request and actual key/responder state.
// No production ingress changes, key overrides, per-event focus resets or retry/rebinding to B.
static int cross_key_a_mode(void) {
    static int v = -1;
    if (v < 0) v = getenv("ZROWUI_TEST_CROSS_KEY_A") != NULL ? 1 : 0;
    return v;
}
#ifdef ZR_TEST_HOOKS
static int cross_key_state; // 0 unattempted, 1 pending, 2 ready, 3 failed (main thread, TEST-ONLY)
static uint64_t cross_key_wid;
static BOOL cross_key_requested;
static BOOL cross_key_shows_done;
static id cross_key_active_obs;
static id cross_key_key_obs;
static void cross_key_remove_observers(void) {
    if (cross_key_active_obs) { [[NSNotificationCenter defaultCenter] removeObserver:cross_key_active_obs]; cross_key_active_obs = nil; }
    if (cross_key_key_obs) { [[NSNotificationCenter defaultCenter] removeObserver:cross_key_key_obs]; cross_key_key_obs = nil; }
}
static void cross_key_check_ready(void);
static void cross_key_try_request(void) {
    static BOOL setup_traced;
    if (zw_key_trace_enabled() && cross_key_a_mode() && !setup_traced) {
        setup_traced = YES;
        kt("CROSS_SETUP state=%d showsDone=%d requested=%d active=%d wid=%llu", cross_key_state, cross_key_shows_done ? 1 : 0, cross_key_requested ? 1 : 0, NSApp.isActive ? 1 : 0, (unsigned long long)cross_key_wid);
    }
    if (!cross_key_a_mode() || cross_key_state != 1 || !cross_key_shows_done || cross_key_requested || !NSApp.isActive) return;
    ZrWin *w = lookup((zw_id)cross_key_wid);
    if (!w || !w->window || !w->view || !w->ready || w->hidden) { cross_key_state = 3; cross_key_remove_observers(); return; }
    if (w->key_override != 0) { cross_key_state = 3; cross_key_remove_observers(); return; }
    cross_key_requested = YES;
    [w->window makeKeyAndOrderFront:nil];
    [w->window makeKeyWindow];
    const BOOL responderAccepted = [w->window makeFirstResponder:(NSResponder *)w->view];
    kt("CROSS_REQUEST requested=%d active=%d responderAccepted=%d keyIsA=%d aIsKey=%d firstIsView=%d", cross_key_requested ? 1 : 0, NSApp.isActive ? 1 : 0, responderAccepted ? 1 : 0, NSApp.keyWindow == w->window ? 1 : 0, w->window.isKeyWindow ? 1 : 0, w->window.firstResponder == (NSResponder *)w->view ? 1 : 0);
    if (!responderAccepted) { cross_key_state = 3; cross_key_remove_observers(); return; }
    cross_key_check_ready(); // DidBecomeKey may have arrived before the responder was installed.
}
static void cross_key_check_ready(void) {
    if (!cross_key_a_mode() || cross_key_state != 1 || !cross_key_shows_done || !cross_key_requested) return;
    ZrWin *w = lookup((zw_id)cross_key_wid);
    if (!w || !w->window || !w->view || !w->ready || w->hidden) { cross_key_state = 3; cross_key_remove_observers(); return; }
    if (w->key_override != 0) { cross_key_state = 3; cross_key_remove_observers(); return; }
    if (NSApp.keyWindow == w->window && w->window.isKeyWindow && w->window.firstResponder == (NSResponder *)w->view) {
        cross_key_state = 2;
        cross_key_remove_observers();
        kt("cross_key ready wid=%llu", (unsigned long long)cross_key_wid);
        notify_state(w);
    }
}
#endif

static const char *kt_event_type(NSEvent *e) {
    if (!e) return "none";
    switch (e.type) {
    case NSEventTypeKeyDown: return "keyDown";
    case NSEventTypeKeyUp: return "keyUp";
    case NSEventTypeFlagsChanged: return "flagsChanged";
    case NSEventTypeLeftMouseDown: return "leftDown";
    case NSEventTypeLeftMouseUp: return "leftUp";
    case NSEventTypeRightMouseDown: return "rightDown";
    case NSEventTypeRightMouseUp: return "rightUp";
    case NSEventTypeOtherMouseDown: return "otherDown";
    case NSEventTypeOtherMouseUp: return "otherUp";
    case NSEventTypeMouseMoved: return "move";
    case NSEventTypeLeftMouseDragged: return "leftDrag";
    case NSEventTypeRightMouseDragged: return "rightDrag";
    case NSEventTypeOtherMouseDragged: return "otherDrag";
    default: return "other";
    }
}

// One line of the state that decides where a synthesized key can go: the requested window, AppKit's key/main window, active app,
// whether the content view is the first responder, and the test-input/readiness/depth gates. `self` is the receiving view (nil at
// synth entry). Event identity and the synthetic sequence make lines from different stages correlatable.
static void kt_state(const char *where, id receiver, ZrWin *w, NSEvent *e) {
    if (!zw_key_trace_enabled()) return;
    NSWindow *ew = e.window;
    NSWindow *kw = NSApp.keyWindow;
    NSWindow *mw = NSApp.mainWindow;
    const BOOL first_view = (w && w->window) ? w->window.firstResponder == (NSResponder *)w->view : NO;
    kt("%s seq=%u self=%p event=%p ts=%.6f evtype=%s evwin=%lld reqid=%llu reqwin=%lld keywin=%p/%lld mainwin=%p/%lld active=%d firstRespIsView=%d synth_depth=%u ready=%d test_input=%d hidden=%d",
       where, synth_seq_current, (__bridge void *)receiver, (__bridge void *)e, e ? e.timestamp : 0.0, kt_event_type(e), ew ? (long long)ew.windowNumber : 0,
       w ? (unsigned long long)w->id : 0ULL, (w && w->window) ? (long long)w->window.windowNumber : 0, (__bridge void *)kw, kw ? (long long)kw.windowNumber : 0,
       (__bridge void *)mw, mw ? (long long)mw.windowNumber : 0, NSApp.isActive ? 1 : 0, first_view ? 1 : 0, w ? w->synth_depth : 0, (w && w->ready) ? 1 : 0,
       (w && w->test_input) ? 1 : 0, (w && w->hidden) ? 1 : 0);
}
#else
static void kt_state(const char *where, id receiver, ZrWin *w, NSEvent *e) {
    (void)where;
    (void)receiver;
    (void)w;
    (void)e;
}
#endif

static ZrWin *g_rec[ZW_MAX_WINDOWS];  // main thread: the record of the live window in each slot
static id g_wake_obs;                 // NSWorkspaceDidWakeNotification observer (active while >=1 window is live)
static id g_screen_wake_obs;          // NSWorkspaceScreensDidWakeNotification observer

static void sync_size(ZrWin *w, bool live);

// Refreshes every live window's CAMetalLayer and wakes its host after macOS sleep/wake or screen wake.
void zw_handle_system_wake(void) {
    if (!pthread_main_np()) return;
    @autoreleasepool {
        bool any = false;
        for (int i = 0; i < ZW_MAX_WINDOWS; i++) {
            ZrWin *w = g_rec[i];
            if (!w || !w->ready || !w->window || !w->view) continue;
            any = true;
            sync_size(w, false);
            if (w->host.on_visibility) w->host.on_visibility(w->host.user);
        }
        if (any) zl_wake();
    }
}

int zw_wake_observers_active(void) {
    return pthread_main_np() && (g_wake_obs != nil || g_screen_wake_obs != nil) ? 1 : 0;
}

static void zw_wake_observers_ensure(void) {
    if (g_wake_obs || g_screen_wake_obs) return;
    NSNotificationCenter *wc = [[NSWorkspace sharedWorkspace] notificationCenter];
    if (!wc) return;
    g_wake_obs = [wc addObserverForName:NSWorkspaceDidWakeNotification
                                 object:nil
                                  queue:[NSOperationQueue mainQueue]
                             usingBlock:^(NSNotification *n) {
                                 (void)n;
                                 zw_handle_system_wake();
                             }];
    g_screen_wake_obs = [wc addObserverForName:NSWorkspaceScreensDidWakeNotification
                                        object:nil
                                         queue:[NSOperationQueue mainQueue]
                                    usingBlock:^(NSNotification *n) {
                                        (void)n;
                                        zw_handle_system_wake();
                                    }];
}

static void zw_wake_observers_maybe_remove(void) {
    for (int i = 0; i < ZW_MAX_WINDOWS; i++) {
        if (g_rec[i] != nil) return;
    }
    NSNotificationCenter *wc = [[NSWorkspace sharedWorkspace] notificationCenter];
    if (g_wake_obs) {
        [wc removeObserver:g_wake_obs];
        g_wake_obs = nil;
    }
    if (g_screen_wake_obs) {
        [wc removeObserver:g_screen_wake_obs];
        g_screen_wake_obs = nil;
    }
}

// Synthesized mouse events carry this event number; in test-input mode the view ignores every other mouse event, so a physical
// pointer moving over the test window cannot add events to a scripted scenario.
#define ZW_SYNTH_EVENT_NUMBER 0x5a525357

// The record of a live window, nil for an unknown, closed or stale id. Main thread.
static ZrWin *lookup(zw_id id) {
    return zw_slot_live(id) ? g_rec[ZW_SLOT_OF(id)] : nil;
}
ZrWin *zw_lookup_win(zw_id id) { return lookup(id); }

// Hidden: the content view of a live window id, or nil when stale, hidden, not ready or viewless. Main thread.
// Lets the menu forward a scoped Edit role to its originating window without a menu walk or allocation.
NSView *zw_origin_view(uint64_t wid) {
    ZrWin *w = lookup((zw_id)wid);
    if (!w || !w->window || !w->view || !w->ready || w->hidden) return nil;
    return (NSView *)w->view;
}

static CADisplayLink *ensure_display_link(ZrWin *w);

#include "window_view.inc"

static CAMetalLayer *metal_layer(ZrWin *w) {
    return w->view ? w->view->_drawableLayer : nil;
}

static CADisplayLink *ensure_display_link(ZrWin *w) {
    if (!w || !w->view || !w->helper) return nil;
    if (w->link) return w->link;
    if (@available(macOS 14.0, *)) {
        CADisplayLink *link = [w->view displayLinkWithTarget:w->helper selector:@selector(tick:)];
        if (!link) return nil;
        link.paused = YES;
        float hz = w->window && w->window.screen ? (float)w->window.screen.maximumFramesPerSecond : 0.0f;
        if (hz > 0) link.preferredFrameRateRange = CAFrameRateRangeMake(hz, hz, hz);
        [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
        w->link = link;
        return link;
    }
    return nil;
}

static void sync_size(ZrWin *win, bool live) {
    if (!win->view || !win->window) return;
    if (win->vibrancy) win->vibrancy.frame = win->view.frame;
    NSSize b = win->view.bounds.size;
    CGFloat s = win->window.backingScaleFactor;
    if (!(s >= 1)) s = 1;
    double w = round(b.width * s), h = round(b.height * s);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > 16384) w = 16384;
    if (h > 16384) h = 16384;
    CAMetalLayer *l = metal_layer(win);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    l.frame = CGRectMake(0, 0, b.width, b.height);
    l.contentsScale = s;
    if (l.drawableSize.width != w || l.drawableSize.height != h) l.drawableSize = CGSizeMake(w, h);
    [CATransaction commit];
    l.presentsWithTransaction = YES;
    // The link is paused when idle. While drawing, request the current screen's
    // native cadence instead of following unrelated animations at a lower rate.
    float hz = (float)win->window.screen.maximumFramesPerSecond;
    if (win->link && hz > 0 && win->link.preferredFrameRateRange.preferred != hz)
        win->link.preferredFrameRateRange = CAFrameRateRangeMake(hz, hz, hz);
    if (win->ready) win->host.on_resize(win->host.user, (uint32_t)w, (uint32_t)h, (float)s, live ? 1 : 0);
    notify_state(win);  // a size or scale change is a state change
}

// The close button and zw_request_close: tell the host. Whether the window closes is its policy (zw_hide / zw_destroy), not ours.
static void request_close_main(ZrWin *w) {
    if (w->hidden || !w->window || !w->ready) return;
    w->host.on_close(w->host.user);
}

static void notify_state(ZrWin *w) {
    if (w && w->ready && w->host.on_state) w->host.on_state(w->host.user);
}

// Whether the window is the key window. Tests can stand in for a window server that will not make the test process active (ZW_TXS_KEY_STATE).
static bool window_is_key(ZrWin *w) {
    return w->key_override ? w->key_override == 1 : w->window.isKeyWindow;
}

// ---- window properties (core/windows.zig Config -> NSWindow)
static CGFloat primary_height(void) {
    NSArray<NSScreen *> *screens = [NSScreen screens];
    return screens.count ? screens[0].frame.size.height : 0;
}

static NSWindowStyleMask style_mask_of(uint32_t s) {
    NSWindowStyleMask m = 0;  // borderless
    if (s & 1) m |= NSWindowStyleMaskTitled;
    if (s & 2) m |= NSWindowStyleMaskClosable;
    if (s & 4) m |= NSWindowStyleMaskMiniaturizable;
    if (s & 8) m |= NSWindowStyleMaskResizable;
    if (s & 16) m |= NSWindowStyleMaskFullSizeContentView;
    return m;
}

// Flyout (style bit 64): a borderless panel that never activates the application. Created once; the class cannot change afterwards.
static NSWindowStyleMask panel_mask(void) {
    return NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel;
}

static NSColor *color_of(uint32_t rgb) {
    return [NSColor colorWithSRGBRed:(rgb & 255) / 255.0 green:((rgb >> 8) & 255) / 255.0 blue:((rgb >> 16) & 255) / 255.0 alpha:1.0];
}

static void apply_title(ZrWin *w, const zw_params *p) {
    w->window.title = [NSString stringWithUTF8String:p->title ? p->title : ""] ?: @"";
}

static void apply_limits(ZrWin *w, const zw_params *p) {
    w->window.contentMinSize = NSMakeSize(fmax(p->min_w, ZW_MIN_SIDE), fmax(p->min_h, ZW_MIN_SIDE));
    w->window.contentMaxSize = NSMakeSize(p->max_w > 0 ? p->max_w : CGFLOAT_MAX, p->max_h > 0 ? p->max_h : CGFLOAT_MAX);
}

// A window that shows what is behind it (vibrancy, or the transparent style): not opaque, a clear window background and a non-opaque Metal layer,
// so the content's own rounded corners and fills show through and the window shadow follows the drawn shape. Otherwise the background colour
// fills it. The shadow is recomputed from the window's contents (invalidate_shadow) because AppKit caches it.
// Repaint AppKit chrome/content/titlebar views so dynamic backgroundColor updates under transparent titlebars (hiddenInset).
static void invalidate_chrome_views(ZrWin *w) {
    NSWindow *win = w->window;
    if (!win) return;
    NSView *content = win.contentView;
    if (content) { content.needsDisplay = YES; if (content.superview) content.superview.needsDisplay = YES; }
    NSButton *close = [win standardWindowButton:NSWindowCloseButton];
    if (close.superview) { close.superview.needsDisplay = YES; if (close.superview.superview) close.superview.superview.needsDisplay = YES; }
    if (w->view) w->view.needsDisplay = YES;
}

static void apply_translucency(ZrWin *w) {
    const bool clear = w->vibrancy != nil || w->transparent;
    if (w->view) {
        BOOL opaque = !clear && !w->webview_count;
        w->view.layer.opaque = opaque;
        metal_layer(w).opaque = opaque;
    }
    w->window.opaque = !clear;
    w->window.backgroundColor = clear ? NSColor.clearColor : color_of(w->background_rgb);
    if (clear) [w->window invalidateShadow];
    invalidate_chrome_views(w);
}

// ZT-2: the window's colour mode. nil makes the window follow the system again. The vibrancy material, the traffic lights, the title bar and the
// native scrollers resolve their appearance from the window, so they follow the app's colour mode, not the system's.
static void apply_appearance(ZrWin *w, uint32_t mode) {
    NSCAssert(pthread_main_np(), @"ZT-2 appearance belongs to the main thread");
    w->appearance = mode;
    NSAppearance *wanted = mode == 1 ? [NSAppearance appearanceNamed:NSAppearanceNameAqua] : mode == 2 ? [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua] : nil;
    if (w->window.appearance != wanted && ![w->window.appearance isEqual:wanted]) w->window.appearance = wanted;
}

static NSVisualEffectMaterial vibrancy_material_of(uint32_t m) {
    if (m == 1) return NSVisualEffectMaterialHUDWindow;
    if (m == 2) return NSVisualEffectMaterialPopover;
    if (m == 3) return NSVisualEffectMaterialUnderWindowBackground;
    if (m == 4) return NSVisualEffectMaterialMenu;
    return NSVisualEffectMaterialSidebar;
}

static void apply_vibrancy(ZrWin *w, bool enabled, uint32_t material) {
    NSCAssert(pthread_main_np(), @"FX6a vibrancy belongs to the main thread");
    if (!w->view) return;
    if (enabled) {
        if (!w->vibrancy) {
            w->vibrancy = [[NSVisualEffectView alloc] initWithFrame:w->view.frame];
            w->vibrancy.blendingMode = NSVisualEffectBlendingModeBehindWindow;
            w->vibrancy.state = NSVisualEffectStateFollowsWindowActiveState;
            w->vibrancy.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            // Keep the effect behind existing WebView clips even when enabled live.
            [w->window.contentView addSubview:w->vibrancy positioned:NSWindowBelow relativeTo:nil];
        }
        w->vibrancy.material = vibrancy_material_of(material);
    } else if (w->vibrancy) {
        [w->vibrancy removeFromSuperview];
        w->vibrancy = nil;
    }
    apply_translucency(w);
    // AppKit owns Reduce Transparency behavior; never substitute our own fill.
}

// ZW1: place the traffic lights at the offset the window requested: the close button's top-left corner at (x, y) from
// the window's top-left corner, the other buttons after it at the same gap. The title bar container is made as tall as the buttons and the
// offsets above and below them. Not in full screen (AppKit places them there). AppKit lays the title bar out again on resize, title and
// appearance changes, so this runs after each of them.
static void apply_traffic(ZrWin *w) {
    if (!w || !w->has_traffic) return;  // (a delegate call can name a window that is being torn down)
    NSWindow *win = w->window;
    if (!win || (win.styleMask & NSWindowStyleMaskFullScreen)) return;
    NSButton *close = [win standardWindowButton:NSWindowCloseButton];
    NSView *container = close.superview.superview;
    if (!close || !container) return;
    const CGFloat height = close.frame.size.height + 2 * (CGFloat)w->traffic_y;
    NSRect frame = container.frame;
    frame.size.height = height;
    frame.origin.y = win.frame.size.height - height;
    container.frame = frame;
    NSButton *mini = [win standardWindowButton:NSWindowMiniaturizeButton];
    const CGFloat gap = mini ? mini.frame.origin.x - close.frame.origin.x : 20;
    for (NSInteger i = 0; i < 3; i++) {
        NSButton *b = [win standardWindowButton:(NSWindowButton)i];
        [b setFrameOrigin:NSMakePoint((CGFloat)w->traffic_x + (CGFloat)i * gap, (CGFloat)w->traffic_y)];
    }
}

// ZW1: the title bar band in points: with hidden title bar and placed traffic lights, the band they set (the buttons' height plus
// twice the offset); otherwise what AppKit reserves above the layout rectangle.
static CGFloat titlebar_band(ZrWin *w) {
    NSWindow *win = w->window;
    if (!win) return 0;
    NSButton *close = [win standardWindowButton:NSWindowCloseButton];
    if (w->has_traffic && close && (win.styleMask & NSWindowStyleMaskFullSizeContentView)) {
        return round(close.frame.size.height + 2 * (CGFloat)w->traffic_y);
    }
    const NSRect content = win.contentLayoutRect;
    return win.frame.size.height - content.origin.y - content.size.height;
}

// ZW1: the CGDirectDisplayID of a screen (NSScreenNumber), 0 when there is none.
static uint32_t display_id_of(NSScreen *screen) {
    NSNumber *number = screen.deviceDescription[@"NSScreenNumber"];
    return [number isKindOfClass:NSNumber.class] ? (uint32_t)number.unsignedIntValue : 0;
}

// ZW1: AppKit's system action for a double click on a title bar (AppleActionOnDoubleClick): "None" does nothing, "Minimize" minimizes, and
// anything else (the default is "Maximize") zooms, as the zoom button does.
static void double_click_action(NSWindow *win) {
    NSString *action = [NSUserDefaults.standardUserDefaults stringForKey:@"AppleActionOnDoubleClick"];
    if ([action isEqualToString:@"None"]) return;
    if ([action isEqualToString:@"Minimize"]) [win performMiniaturize:nil];
    else [win performZoom:nil];
}

uint32_t zw_displays(zw_display *out, uint32_t cap) {
    if (!pthread_main_np()) return 0;
    @autoreleasepool {
        NSArray<NSScreen *> *screens = [NSScreen screens];
        const CGFloat primary = primary_height();
        const uint32_t count = (uint32_t)screens.count;
        for (uint32_t i = 0; out && i < count && i < cap; i++) {
            NSScreen *s = screens[i];
            const NSRect v = s.visibleFrame;
            out[i].id = display_id_of(s);
            out[i].x = (float)v.origin.x;
            out[i].y = (float)(primary - v.origin.y - v.size.height);
            out[i].w = (float)v.size.width;
            out[i].h = (float)v.size.height;
            out[i].scale = (float)s.backingScaleFactor;
        }
        return count;
    }
}

// A non-panel window floats for `alwaysOnTop` or as a test window (capture, test input, live probe: never covered), else normal.
static void apply_level(ZrWin *w, const zw_params *p) {
    if (!w->panel) w->window.level = ((p->style & ZW_STYLE_ALWAYS_ON_TOP) || p->capture || p->test_input || p->live_probe) ? NSFloatingWindowLevel : NSNormalWindowLevel; }

static void apply_style(ZrWin *w, const zw_params *p) {
    NSWindow *win = w->window;
    w->transparent = (p->style & ZW_STYLE_TRANSPARENT) != 0;
    w->fade = (p->style & ZW_STYLE_FADE) != 0;
    w->inactive = (p->style & ZW_STYLE_INACTIVE) != 0;
    if (w->panel) {
        // The class and the mask are fixed at creation; only the panel's shadow, key ability, transparency and fade follow the property.
        win.hasShadow = (p->style & ZW_STYLE_SHADOW) != 0;
        w->focusable = (p->style & ZW_STYLE_FOCUSABLE) != 0;
        apply_vibrancy(w, (p->style & ZW_STYLE_VIBRANCY) != 0, p->vibrancy_material); // (applies the translucency too)
        return;
    }
    NSRect content = [win contentRectForFrameRect:win.frame];
    win.styleMask = style_mask_of(p->style);
    win.titlebarAppearsTransparent = (p->style & 16) != 0;
    win.titleVisibility = (p->style & 16) ? NSWindowTitleHidden : NSWindowTitleVisible;
    [win setFrame:[win frameRectForContentRect:content] display:NO];  // the content keeps its size and place when the frame decoration changes
    apply_vibrancy(w, (p->style & ZW_STYLE_VIBRANCY) != 0, p->vibrancy_material);
    apply_level(w, p);
}

static void apply_background(ZrWin *w, const zw_params *p) {
    w->background_rgb = p->bg_rgb;
    apply_translucency(w);
}

// A panel stays on one screen: the frame moves (never resizes) into the visible frame of the screen it overlaps most, else the main screen.
static NSRect clamp_to_screen(NSRect frame) {
    NSScreen *best = nil;
    CGFloat best_area = -1;
    for (NSScreen *screen in [NSScreen screens]) {
        const NSRect i = NSIntersectionRect(frame, screen.frame);
        const CGFloat area = i.size.width * i.size.height;
        if (area > best_area) { best_area = area; best = screen; }
    }
    if (!best) return frame;
    const NSRect v = best.visibleFrame;
    if (frame.size.width <= v.size.width) frame.origin.x = fmin(fmax(frame.origin.x, NSMinX(v)), NSMaxX(v) - frame.size.width);
    else frame.origin.x = NSMinX(v);
    if (frame.size.height <= v.size.height) frame.origin.y = fmin(fmax(frame.origin.y, NSMinY(v)), NSMaxY(v) - frame.size.height);
    else frame.origin.y = NSMaxY(v) - frame.size.height;
    return frame;
}

// Places the content area's top left at the given point of the screen space (origin top left of the primary display).
static BOOL is_panel_window(NSWindow *win) {
    return [win isKindOfClass:[NSPanel class]] && (win.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0;
}

static void place_content(NSWindow *win, double x, double y) {
    NSRect c = [win contentRectForFrameRect:win.frame];
    c.origin.x = x;
    c.origin.y = primary_height() - y - c.size.height;
    NSRect frame = [win frameRectForContentRect:c];
    // A panel that lets the pointer through hangs from the pointer: it goes over the edge of the screen with it.
    if (is_panel_window(win) && !win.ignoresMouseEvents) frame = clamp_to_screen(frame);
    [win setFrame:frame display:NO];
}

static void apply_size(ZrWin *w, const zw_params *p) {
    NSWindow *win = w->window;
    if (!is_panel_window(win)) {
        [win setContentSize:NSMakeSize(p->width, p->height)];
        return;
    }
    // A panel hangs from its top edge (a flyout under the menu bar grows downwards) and stays on its screen.
    const CGFloat top = NSMaxY(win.frame);
    [win setContentSize:NSMakeSize(p->width, p->height)];
    NSRect frame = win.frame;
    frame.origin.y = top - frame.size.height;
    [win setFrame:clamp_to_screen(frame) display:NO];
}

@interface ZrWindow : NSWindow
@end
@interface ZrPanel : NSPanel {
@public
    __weak ZrWin *_win;
}
@end
@implementation ZrWindow
- (void)sendEvent:(NSEvent *)e {
    // NSWindow can drop Cmd+Tab before keyDown: or performKeyEquivalent:; plain Tab still uses normal focus routing.
    if (e.type == NSEventTypeKeyDown && e.keyCode == 0x30 && modifiers_of(e.modifierFlags) == 8 &&
        [self.firstResponder isKindOfClass:[ZrView class]]) {
        ZrView *view = (ZrView *)self.firstResponder;
        ZrWin *w = view->_win;
        if (w && w->ready && w->host.key_route && (!w->test_input || w->synth_depth != 0)) {
            [view routePress:e];  // the host's route runs both AppKit steps (key equivalent, then keyDown) in their order
            return;  // delivered once; do not let NSWindow discard or redeliver it
        }
    }
    [super sendEvent:e];
}
// A borderless window (style 0) cannot become key by default; every zrowui window can.
- (BOOL)canBecomeKeyWindow {
    return YES;
}
- (BOOL)canBecomeMainWindow {
    return YES;
}
@end

// Flyout dismissal (an outside click or Escape): the same close request the close button makes, so the application decides.
static void flyout_dismiss(ZrWin *w) {
    if (w && w->panel) request_close_main(w);
}
@implementation ZrPanel
- (BOOL)canBecomeKeyWindow {
    ZrWin *w = _win;
    return w && w->focusable;
}
- (BOOL)canBecomeMainWindow {
    return NO;
}
@end

static void flyout_monitors_remove(ZrWin *w) {
    if (w->outside_local) { [NSEvent removeMonitor:w->outside_local]; w->outside_local = nil; }
    if (w->outside_global) { [NSEvent removeMonitor:w->outside_global]; w->outside_global = nil; }
}

// Outside-click monitors, in this process only. The global one sees mouse presses delivered to other applications, the local one presses on
// this application's other windows; a press on the panel itself and on a status item's button (whose own click toggles the flyout) is not
// outside. Neither monitor consumes the event.
static void flyout_monitors_install(ZrWin *w) {
    if (!w->panel || w->outside_local || w->window.ignoresMouseEvents) return;
    const NSEventMask mask = NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown;
    __weak ZrWin *weak = w;
    w->outside_global = [NSEvent addGlobalMonitorForEventsMatchingMask:mask handler:^(NSEvent *e) {
        (void)e;
        flyout_dismiss(weak);
    }];
    w->outside_local = [NSEvent addLocalMonitorForEventsMatchingMask:mask handler:^NSEvent *(NSEvent *e) {
        ZrWin *strong = weak;
        if (strong && e.window != strong->window && ![NSStringFromClass([e.window class]) containsString:@"StatusBar"]) flyout_dismiss(strong);
        return e;
    }];
}

int zw_open(const zw_params *params, const zw_host *host, void *mtl_device, zw_id *id_out, void **layer_out) {
    if (!params || !host || !id_out || !layer_out || !pthread_main_np()) return ZW_FAILED;
    if (params->initial_state != ZW_INITIAL_NORMAL && (params->style & ZW_STYLE_PANEL)) return ZW_UNAVAILABLE;
    if (params->initial_state == ZW_INITIAL_MINIMIZED && !(params->style & 4)) return ZW_UNAVAILABLE;
    if (params->initial_state == ZW_INITIAL_ZOOMED && !(params->style & 8)) return ZW_UNAVAILABLE;
    if (@available(macOS 14.0, *)) {
    } else {
        return ZW_UNAVAILABLE;  // NSView displayLink
    }
    @autoreleasepool {
        zw_id wid = 0;
        const int slot_rc = zw_slot_acquire(&wid);
        if (slot_rc != ZW_OK) return slot_rc;  // ZW_FULL: ZW_MAX_WINDOWS are open
        ZrWin *w = [ZrWin new];
        w->id = wid;
        w->host = *host;
        w->paused = true;
        w->probe = params->live_probe != 0;
        w->test_input = params->test_input != 0;
        w->automation = params->automation != 0;
        NSRect frame = NSMakeRect(0, 0, params->width, params->height);
        w->panel = (params->style & ZW_STYLE_PANEL) != 0;
        w->focusable = (params->style & ZW_STYLE_FOCUSABLE) != 0;
        w->transparent = (params->style & ZW_STYLE_TRANSPARENT) != 0;
        w->fade = (params->style & ZW_STYLE_FADE) != 0;
        w->inactive = (params->style & ZW_STYLE_INACTIVE) != 0;
        if (w->panel) {
            ZrPanel *panel = [[ZrPanel alloc] initWithContentRect:frame styleMask:panel_mask() backing:NSBackingStoreBuffered defer:NO];
            panel->_win = w;
            panel.styleMask = panel_mask();  // restates the non-activating bit after init so the window server tags the window as preventing activation
            panel.becomesKeyOnlyIfNeeded = NO;
            w->window = panel;
        } else {
            w->window = [[ZrWindow alloc] initWithContentRect:frame styleMask:style_mask_of(params->style) backing:NSBackingStoreBuffered defer:YES];
        }
        w->window.restorable = NO;
        w->window.releasedWhenClosed = NO;
        w->window.acceptsMouseMovedEvents = YES;
        // A managed window of a regular app: the window server and tiling window managers classify a window by these (normal level,
        // managed in Mission Control and the window cycle, full screen primary). Stated, not left to the NSWindow defaults.
        w->window.level = NSNormalWindowLevel;
        w->window.collectionBehavior = NSWindowCollectionBehaviorManaged | NSWindowCollectionBehaviorParticipatesInCycle |
                                       NSWindowCollectionBehaviorFullScreenPrimary;
        w->window.hidesOnDeactivate = NO;
        if (w->panel) {
            // Above the application's other windows and the Dock/menu-bar level, on every Space and over full-screen apps; never in the window cycle.
            w->window.level = NSStatusWindowLevel;
            w->window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                                           NSWindowCollectionBehaviorIgnoresCycle;
            w->window.hasShadow = (params->style & ZW_STYLE_SHADOW) != 0;
            ((NSPanel *)w->window).worksWhenModal = YES;
            w->window.ignoresMouseEvents = (params->style & ZW_STYLE_PASS_THROUGH) != 0;
        }
        apply_title(w, params);
        apply_limits(w, params);
        apply_background(w, params);
        if (!w->panel) {
            w->window.titlebarAppearsTransparent = (params->style & 16) != 0;
            w->window.titleVisibility = (params->style & 16) ? NSWindowTitleHidden : NSWindowTitleVisible;
            if (@available(macOS 11.0, *)) {
                w->window.titlebarSeparatorStyle = (params->style & 16) ? NSTitlebarSeparatorStyleNone : NSTitlebarSeparatorStyleAutomatic;
            }
        }
        w->helper = [ZrHelper new];
        w->helper->_win = w;
        w->window.delegate = w->helper;
        // AppKit owns the frame view. Keep Metal, WebView clips and vibrancy inside our content view.
        NSView *content = [[NSView alloc] initWithFrame:frame];
        w->window.contentView = content;
        w->view = [[ZrView alloc] initWithFrame:content.bounds];
        w->view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        zw_gestures_setup_view(w->view);
        if (w->host.drop_update && zw_drop_available()) zw_drop_register_view(w->view, NULL, 0);
        w->view->_win = w;
        w->view.wantsLayer = YES;
        w->view.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        [content addSubview:w->view];
        [w->window makeFirstResponder:w->view];
        CAMetalLayer *l = metal_layer(w);
        if (mtl_device) l.device = (__bridge id<MTLDevice>)mtl_device;
        l.pixelFormat = MTLPixelFormatBGRA8Unorm;
        l.framebufferOnly = params->capture == 0;
        l.presentsWithTransaction = YES;
        l.maximumDrawableCount = 2;
        l.opaque = YES;
        apply_vibrancy(w, (params->style & ZW_STYLE_VIBRANCY) != 0, params->vibrancy_material);
        l.contentsGravity = kCAGravityTopLeft;  // while a frame is late, show the old one unscaled rather than stretched
        CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        l.colorspace = srgb;
        if (srgb) CGColorSpaceRelease(srgb);
        apply_level(w, params);
        if (params->has_position) place_content(w->window, params->x, params->y);
        else [w->window center];
        // AppKit remembers the placed normal frame when zooming. Do this before the first frame is drawn.
        if (params->initial_state == ZW_INITIAL_ZOOMED && !w->window.isZoomed) [w->window zoom:nil];
        w->initial_state = params->initial_state;
        apply_appearance(w, params->appearance);
        w->has_traffic = params->has_traffic != 0;
        w->traffic_x = params->traffic_x;
        w->traffic_y = params->traffic_y;
        apply_traffic(w);
        w->link = nil;
        w->paused = true;
        w->hidden = true;  // not ordered in yet
        g_rec[ZW_SLOT_OF(wid)] = w;
        atomic_store(&g_live_test_input[ZW_SLOT_OF(wid)], w->test_input);
        atomic_store(&g_live_automation[ZW_SLOT_OF(wid)], w->automation);
        zw_wake_observers_ensure();
        sync_size(w, false);
        *layer_out = (__bridge void *)l;
        *id_out = wid;
        w->ready = true;
        return ZW_OK;
    }
}

// A window shown to the user belongs to a regular application (Dock, activation, window management). zl_run starts the loop as an
// accessory, so a tray-only app stays one; the first shown window makes the app regular (default AppKit activation policy).
static void ensure_regular_activation(void) {
    if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) return;
    if (![NSApp setActivationPolicy:NSApplicationActivationPolicyRegular]) fprintf(stderr, "[window] setActivationPolicy(regular) refused\n");
}

#ifdef ZR_TEST_HOOKS
static ZrWin *nth_panel(uint32_t n) {
    for (int i = 0; i < ZW_MAX_WINDOWS; i++) {
        ZrWin *w = g_rec[i];
        if (w && w->ready && w->panel && w->window && n-- == 0) return w;
    }
    return nil;
}
// TEST ONLY, main thread. The AppKit state of the n-th panel window (slot order): frame and its screen's visible frame in screen points (origin
// top left of the primary display), level, shadow, key ability, non-activating mask, visibility and whether the outside-click monitors are installed.
int zw_test_panel_snapshot(uint32_t n, zs_ui_snapshot *out) {
    if (!out || !pthread_main_np()) return ZW_FAILED;
    memset(out, 0, sizeof *out);
    out->kind = ZS_UI_PANEL;
    ZrWin *w = nth_panel(n);
    if (!w) return ZW_OK;
    NSWindow *win = w->window;
    out->present = 1;
    out->level = (int32_t)win.level;
    if (win.isVisible) out->flags |= ZS_UI_FLAG_VISIBLE;
    if (win.hasShadow) out->flags |= ZS_UI_FLAG_SHADOW;
    if (win.canBecomeKeyWindow) out->flags |= ZS_UI_FLAG_CAN_KEY;
    if (win.styleMask & NSWindowStyleMaskNonactivatingPanel) out->flags |= ZS_UI_FLAG_NONACTIVATING;
    if ([win isKindOfClass:[NSPanel class]]) out->flags |= ZS_UI_FLAG_PANEL;
    if (w->outside_local && w->outside_global) out->flags |= ZS_UI_FLAG_MONITORS;
    if (win.isOpaque) out->flags |= ZS_UI_FLAG_OPAQUE;
    if (w->fading) out->flags |= ZS_UI_FLAG_FADING;
    out->menu_items = (uint32_t)lround(win.alphaValue * 1000.0);  // panel: alphaValue in thousandths
    const CGFloat primary = primary_height();
    const NSRect f = [win contentRectForFrameRect:win.frame];
    out->bounds[0] = (float)f.origin.x; out->bounds[1] = (float)(primary - NSMaxY(f));
    out->bounds[2] = (float)f.size.width; out->bounds[3] = (float)f.size.height;
    NSRect best = NSZeroRect;
    CGFloat best_area = -1;
    for (NSScreen *screen in [NSScreen screens]) {
        const NSRect i = NSIntersectionRect(win.frame, screen.frame);
        const CGFloat area = i.size.width * i.size.height;
        if (area > best_area) { best_area = area; best = screen.visibleFrame; }
    }
    out->aux[0] = (float)best.origin.x; out->aux[1] = (float)(primary - NSMaxY(best));
    out->aux[2] = (float)best.size.width; out->aux[3] = (float)best.size.height;
    return ZW_OK;
}
// TEST ONLY, main thread. Runs the outside-click dismissal of the n-th panel window in-process (the monitors' own handler).
int zw_test_flyout_dismiss(uint32_t n) {
    if (!pthread_main_np()) return ZW_FAILED;
    ZrWin *w = nth_panel(n);
    if (!w) return ZW_STALE;
    flyout_dismiss(w);
    return ZW_OK;
}

#ifdef ZR_TEST_HOOKS
int zw_test_window_layer(zw_id id, int *synced, int *transaction, int *buffers, int *screen_hz, int *requested_hz) {
    ZrWin *w = lookup(id);
    if (!w || !w->view) return ZW_STALE;
    CAMetalLayer *layer = metal_layer(w);
    *synced = layer.displaySyncEnabled;
    *transaction = layer.presentsWithTransaction;
    *buffers = (int)layer.maximumDrawableCount;
    *screen_hz = (int)w->window.screen.maximumFramesPerSecond;
    CADisplayLink *link = ensure_display_link(w);
    *requested_hz = link ? (int)link.preferredFrameRateRange.preferred : 0;
    return ZW_OK;
}
#endif

// TEST ONLY: what a window server or tiling window manager reads about a window: the application's activation policy, the window's level,
// style, collection behaviour, class and key/main capability, and its accessibility role and subrole (the NSAccessibility values the
// accessibility tree reports for it). Read in-process: nothing is clicked or typed and no accessibility permission is needed.
int zw_test_classification(zw_id id, zw_classification *out) {
    if (!out || !pthread_main_np()) return ZW_FAILED;
    memset(out, 0, sizeof *out);
    ZrWin *w = lookup(id);
    if (!w || !w->window) return ZW_STALE;
    NSWindow *win = w->window;
    out->activation_policy = (int32_t)NSApp.activationPolicy;
    out->level = (int32_t)win.level;
    out->style_mask = (uint64_t)win.styleMask;
    out->collection_behavior = (uint64_t)win.collectionBehavior;
    out->is_panel = [win isKindOfClass:[NSPanel class]] ? 1 : 0;
    out->can_become_key = win.canBecomeKeyWindow ? 1 : 0;
    out->can_become_main = win.canBecomeMainWindow ? 1 : 0;
    out->is_visible = win.isVisible ? 1 : 0;
    out->is_key = win.isKeyWindow ? 1 : 0;
    out->app_active = NSApp.isActive ? 1 : 0;
    NSString *subrole = [win accessibilitySubrole];
    NSString *role = [win accessibilityRole];
    snprintf(out->subrole, sizeof out->subrole, "%s", subrole ? subrole.UTF8String : "");
    snprintf(out->role, sizeof out->role, "%s", role ? role.UTF8String : "");
    return ZW_OK;
}
#endif

int zw_any_shown(void) {
    if (!pthread_main_np()) return 0;
    for (int i = 0; i < ZW_MAX_WINDOWS; i++) {
        ZrWin *w = g_rec[i];
        if (w && w->ready && !w->hidden) return 1;
    }
    return 0;
}

// Show/hide fade: the window's alphaValue animates (NSWindow's animator) over ZW_FADE_IN / ZW_FADE_OUT seconds when the `fade` style is set and
// Reduce Motion is off; otherwise the window appears and disappears at once. Every show and hide bumps `fade_gen`, so the end of an interrupted
// fade does nothing. Main thread.
static const NSTimeInterval ZW_FADE_IN = 0.16, ZW_FADE_OUT = 0.12;

static void alpha_animate(ZrWin *w, CGFloat to, NSTimeInterval duration, void (^completion)(BOOL current)) {
    NSWindow *win = w->window;
    const uint32_t gen = w->fade_gen;
    __weak ZrWin *weak = w;
    w->fading = true;
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
        context.duration = duration;
        context.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
        win.animator.alphaValue = to;
    } completionHandler:^{
        ZrWin *s = weak;
        const BOOL current = s == nil || s->fade_gen == gen;  // a destroyed window's fade-out always completes
        if (s && current) s->fading = false;
        if (completion) completion(current);
    }];
}

// Called after the window was ordered in. Fades up from clear when the style asks for it and the window was not already showing.
static void fade_in(ZrWin *w, BOOL was_visible) {
    w->fade_gen++;
    if (!w->fade || zw_reduced_motion()) {
        w->fading = false;
        w->window.alphaValue = 1;
    } else if (!was_visible) {
        w->window.alphaValue = 0;
        alpha_animate(w, 1, ZW_FADE_IN, nil);
    } else if (w->fading || w->window.alphaValue < 1) {
        alpha_animate(w, 1, ZW_FADE_IN, nil);  // shown again during a fade-out: back up from the alpha it reached
    }
}

#include "window_presentation.inc"

// Inspect v11 (window.h): key within the application, never activating it or ordering the window front. AppKit decides; the caller reads it.
int zw_focus_in_app(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window) return ZW_STALE;
        if (w->hidden) return ZW_UNAVAILABLE;
        if (w->panel && !w->focusable) return ZW_UNAVAILABLE;
        if (!w->window.isKeyWindow) [w->window makeKeyWindow];
        if (w->view && w->window.firstResponder != (NSResponder *)w->view) [w->window makeFirstResponder:w->view];
        notify_state(w);
        return ZW_OK;
    }
}

uint32_t zw_inspect_key_flags(zw_id id) {
    if (!pthread_main_np()) return 0;
    ZrWin *w = lookup(id);
    if (!w || !w->window) return 0;
    return (w->window.isKeyWindow ? 1u : 0u) | (w->window.isMainWindow ? 2u : 0u);
}

// The record whose NSWindow is `win`, or nil. Main thread.
static ZrWin *record_of_window(NSWindow *win) {
    if (!win) return nil;
    for (int i = 0; i < ZW_MAX_WINDOWS; i++) {
        ZrWin *w = g_rec[i];
        if (w && w->window == win) return w;
    }
    return nil;
}

int zw_inspect_app_key(zw_id *key_window, int32_t *app_active) {
    if (!key_window || !app_active || !pthread_main_np()) return ZW_FAILED;
    ZrWin *w = record_of_window(NSApp.keyWindow);
    *key_window = w ? w->id : 0;
    *app_active = NSApp.isActive ? 1 : 0;
    return ZW_OK;
}

int zw_input_responder(zw_id id, int focused) {
    if (!pthread_main_np()) return ZW_UNAVAILABLE;
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window || !w->view) return ZW_STALE;
        // The responder is always the host view, never an extension-owned object.
        // Releasing a surface leaves that responder available to ordinary fields.
        if (!focused) return ZW_OK;
        if (w->hidden) return ZW_UNAVAILABLE;
        return [w->window makeFirstResponder:w->view] ? ZW_OK : ZW_UNAVAILABLE;
    }
}

#ifdef ZR_TEST_HOOKS
// Calls the real release entry without synth_depth, like a physical keyboard.
void zw_input_physical_release_probe(zw_id id) {
    ZrWin *w = lookup(id);
    if (!w || !w->view || !pthread_main_np()) return;
    NSEvent *e = [NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint modifierFlags:0
        timestamp:[NSProcessInfo processInfo].systemUptime windowNumber:w->window.windowNumber
        context:nil characters:@"a" charactersIgnoringModifiers:@"a" isARepeat:NO keyCode:0];
    [w->view keyUp:e];
}

// Host regressions: drive the view and delegate callbacks without OS input acquisition.
static NSEvent *test_saved_mouse;
__attribute__((visibility("hidden"))) int zw_test_mouse_scope(zw_id id, uint32_t action) {
    if (action == 9) {
        ZrSecondaryButtons devices[ZW_POINTER_PEN + 1] = {0};
        uint32_t pen = 0, primary = 0, right = 1;
        if (!map_mouse_button(&devices[ZW_POINTER_PEN], &pen, true, true) || pen != 1) return 0;
        if (!map_mouse_button(&devices[ZW_POINTER_MOUSE], &primary, true, false) || primary != 0) return 0;
        if (!map_mouse_button(&devices[ZW_POINTER_MOUSE], &right, true, false) || right != 1) return 0;
        pen = 0;
        if (!map_mouse_button(&devices[ZW_POINTER_PEN], &pen, false, false) || pen != 1) return 0;
        if (!map_mouse_button(&devices[ZW_POINTER_MOUSE], &primary, false, false) || primary != 0) return 0;
        return map_mouse_button(&devices[ZW_POINTER_MOUSE], &right, false, false) && right == 1;
    }
    ZrWin *w = lookup(id);
    if (!w || !w->view || !w->window || !pthread_main_np()) return 0;
    if (action == 10) {
        [w->helper windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:w->window]];
        return 1;
    }
    if (action == 0) { test_saved_mouse = w->scripted_mouse; return test_saved_mouse != nil; }
    if (action == 3) { test_saved_mouse = nil; return 1; }
    if (action >= 4 && action <= 8) {
        NSEventType type = action == 4 ? NSEventTypeMouseMoved : action == 5 ? NSEventTypeMouseEntered :
            action == 6 ? NSEventTypeLeftMouseDragged : action == 7 ? NSEventTypeRightMouseDragged : NSEventTypeOtherMouseDragged;
        NSTimeInterval stamp = [NSProcessInfo processInfo].systemUptime + action;
        NSEvent *move = action == 5 ?
            [NSEvent enterExitEventWithType:type location:NSMakePoint(20 + action, 30) modifierFlags:0 timestamp:stamp
                windowNumber:w->window.windowNumber context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER trackingNumber:0 userData:NULL] :
            [NSEvent mouseEventWithType:type location:NSMakePoint(20 + action, 30) modifierFlags:0 timestamp:stamp
                windowNumber:w->window.windowNumber context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER clickCount:0 pressure:0];
        if (!move) return 0;
        if (action == 4) [w->view mouseMoved:move];
        else if (action == 5) [w->view mouseEntered:move];
        else if (action == 6) [w->view mouseDragged:move];
        else if (action == 7) [w->view rightMouseDragged:move];
        else [w->view otherMouseDragged:move];
        return 1;
    }
    NSEvent *e = action == 1 ? test_saved_mouse : action == 2 ?
        [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSMakePoint(37, 43) modifierFlags:0
            timestamp:[NSProcessInfo processInfo].systemUptime windowNumber:w->window.windowNumber
            context:nil eventNumber:ZW_SYNTH_EVENT_NUMBER clickCount:1 pressure:1] : nil;
    if (!e) return 0;
    [w->view mouseDown:e];
    return 1;
}

__attribute__((visibility("hidden"))) int zw_test_right_mouse(zw_id id, int down, float x, float y) {
    ZrWin *w = lookup(id);
    if (!w || !w->view || !w->window || !pthread_main_np()) return 0;
    ZrView *view = w->view;
    NSPoint at = [view convertPoint:NSMakePoint(x, view.bounds.size.height - y) toView:nil];
    NSEvent *e = [NSEvent mouseEventWithType:down ? NSEventTypeRightMouseDown : NSEventTypeRightMouseUp
        location:at modifierFlags:0 timestamp:[NSProcessInfo processInfo].systemUptime
        windowNumber:w->window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:down ? 1 : 0];
    if (!e) return 0;
    if (down) [view rightMouseDown:e];
    else [view rightMouseUp:e];
    return 1;
}

#endif

// Text links slice 4b. Main thread: the link children of some rich text element changed (a new table or text, a node released): tell assistive clients to
// read the view's children again (the elements they hold are stale).
void zw_links_changed(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->view || !pthread_main_np()) return;
        NSAccessibilityPostNotification(w->view, NSAccessibilityLayoutChangedNotification);
    }
}

void zw_ax_changed(zw_id id, int layout, uint32_t focus_index, uint32_t focus_generation) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->view || !w->ready || !pthread_main_np()) return;
        ZrView *v = w->view;
        if (v->_axObserved || focus_generation) {
            [v nodeElements];
            if (v->_axObserved) [v postAxSelectionChanges];
        }
        if (layout) {
            w->ax_layout_posts++;
            NSAccessibilityPostNotification(v, NSAccessibilityLayoutChangedNotification);
        }
        if (focus_generation) {
            ZrNodeElement *e = [v nodeElementForNode:focus_index generation:focus_generation];
            w->ax_focus_posts++;
            NSObject *target = e ? (NSObject *)e : (NSObject *)v;
            NSAccessibilityPostNotification(target, NSAccessibilityFocusedUIElementChangedNotification);
        }
    }
}

#ifdef ZR_TEST_HOOKS
// Internal host-gate probe of the AXLink children (text links slice 4b): reads them as an accessibility client would (the view's AXChildren) and presses the
// first one. Bits: 1 one child, 2 role AXLink, 4 title equals `title`, 8 AXURL equals `href`, 16 frame non-empty and inside the window, 32 press performed and
// accepted by the host, 64 parent is the view, 128 activation point inside the frame.
uint32_t zw_ax_links_probe(zw_id id, const char *title, const char *href) {
    ZrWin *w = lookup(id);
    if (!w || !w->view || !pthread_main_np()) return 0;
    ZrView *v = w->view;
    NSArray *kids = [v accessibilityChildren];
    uint32_t result = 0;
    if (kids.count != 1) return result;
    result |= 1;
    NSAccessibilityElement *e = kids[0];
    if ([e.accessibilityRole isEqualToString:NSAccessibilityLinkRole]) result |= 2;
    if ([e.accessibilityTitle isEqualToString:[NSString stringWithUTF8String:title]]) result |= 4;
    if ([e.accessibilityURL.absoluteString isEqualToString:[NSString stringWithUTF8String:href]]) result |= 8;
    NSRect f = e.accessibilityFrame;
    NSRect win = [w->window convertRectToScreen:[v convertRect:v.bounds toView:nil]];
    if (f.size.width > 0 && f.size.height > 0 && NSContainsRect(win, f)) result |= 16;
    if ([e accessibilityPerformPress]) result |= 32;
    if (e.accessibilityParent == v) result |= 64;
    NSPoint p = e.accessibilityActivationPoint;
    if (NSPointInRect(p, f)) result |= 128;
    return result;
}

// R8d host-gate probe of the node elements, read as an assistive client does (the view's AXChildren, then each element's AXChildren): one line per element,
// depth first, fields separated by '|': depth, AXRole, AXSubrole, AXLabel, AXValue (number or string), frame in view points (x y w h, origin top left),
// AXFocused, AXEnabled, AXSelected, parent is the element above (or the view at depth 0), and (observe v35) AXIndex (-1 none), AXRowCount, AXColumnCount,
// AXRowIndexRange and AXColumnIndexRange locations (-1 none), the AXLabels of AXLinkedUIElements joined by ',', the count of AXSelectedChildren and of AXRows. Written NUL-terminated into `buf` (truncated at `cap`); returns the
// full length.
static void ax_dump(ZrView *v, id parent, NSArray *kids, int depth, NSMutableString *out) {
    for (id k in kids) {
        NSAccessibilityElement *e = k;
        NSRect sf = e.accessibilityFrame;
        NSRect wf = [v.window convertRectFromScreen:sf];
        NSRect vf = [v convertRect:wf fromView:nil];
        id value = e.accessibilityValue;
        NSMutableArray *linked = [NSMutableArray array];
        for (NSAccessibilityElement *l in [e accessibilityLinkedUIElements]) [linked addObject:l.accessibilityLabel ? l.accessibilityLabel : @""];
        const NSRange rr = [e accessibilityRowIndexRange], cr = [e accessibilityColumnIndexRange];
        const BOOL ranged = [e.accessibilityRole isEqualToString:NSAccessibilityCellRole];
        NSString *extra = [NSString stringWithFormat:@"|%ld|%ld|%ld|%ld|%ld|%@|%lu|%lu", (long)([e respondsToSelector:@selector(axIndex)] ? [(ZrNodeElement *)e axIndex] : -1),
            (long)[e accessibilityRowCount], (long)[e accessibilityColumnCount], (long)(ranged && rr.location != NSNotFound ? (NSInteger)rr.location : -1),
            (long)(ranged && cr.location != NSNotFound ? (NSInteger)cr.location : -1), [linked componentsJoinedByString:@","],
            (unsigned long)[[e accessibilitySelectedChildren] count], (unsigned long)[[e accessibilityRows] count]];
        [out appendFormat:@"%d|%@|%@|%@|%@|%.1f %.1f %.1f %.1f|%d|%d|%d|%d%@\n", depth, e.accessibilityRole ? e.accessibilityRole : @"", e.accessibilitySubrole ? e.accessibilitySubrole : @"",
            e.accessibilityLabel ? e.accessibilityLabel : @"", value ? value : @"", vf.origin.x, v.bounds.size.height - vf.origin.y - vf.size.height, vf.size.width, vf.size.height,
            e.isAccessibilityFocused ? 1 : 0, e.isAccessibilityEnabled ? 1 : 0, e.isAccessibilitySelected ? 1 : 0, e.accessibilityParent == parent ? 1 : 0, extra];
        ax_dump(v, e, [e accessibilityChildren], depth + 1, out);
    }
}
uint32_t zw_ax_nodes_dump(zw_id id, char *buf, uint32_t cap) {
    ZrWin *w = lookup(id);
    if (!w || !w->view || !pthread_main_np()) return 0;
    NSMutableString *out = [NSMutableString string];
    ax_dump(w->view, w->view, [w->view accessibilityChildren], 0, out);
    const char *u = out.UTF8String;
    const uint32_t n = (uint32_t)strlen(u);
    if (cap) {
        const uint32_t c = n < cap - 1 ? n : cap - 1;
        memcpy(buf, u, c);
        buf[c] = 0;
    }
    return n;
}
// Finds the first element in the tree whose AXLabel equals `label`; performs AXPress (action 1) or sets AXFocused (action 2) on it. 1 when it was found and
// the action was accepted, 0 otherwise (not found, refused, or an element that does not take the action).
static NSAccessibilityElement *ax_find(NSArray *kids, NSString *label) {
    for (NSAccessibilityElement *e in kids) {
        if ([e.accessibilityLabel isEqualToString:label]) return e;
        NSAccessibilityElement *r = ax_find([e accessibilityChildren], label);
        if (r) return r;
    }
    return nil;
}
uint32_t zw_ax_node_action(zw_id id, const char *label, uint32_t action) {
    ZrWin *w = lookup(id);
    if (!w || !w->view || !pthread_main_np()) return 0;
    NSAccessibilityElement *e = ax_find([w->view accessibilityChildren], [NSString stringWithUTF8String:label]);
    if (!e) return 0;
    if (action == 1) return [e accessibilityPerformPress] ? 1 : 0;
    [e setAccessibilityFocused:YES];
    return 1;
}
// The notifications posted so far: out[0] layout-changed, out[1] focused-element-changed.
void zw_ax_post_counts(zw_id id, uint32_t *out) {
    ZrWin *w = lookup(id);
    out[0] = w ? w->ax_layout_posts : 0;
    out[1] = w ? w->ax_focus_posts : 0;
}

// Internal host-gate probe: exercises NSAccessibilityProtocol, not inspector data.
uint32_t zw_input_ax_probe(zw_id id) {
    ZrWin *w = lookup(id);
    if (!w || !w->view || !pthread_main_np()) return 0;
    ZrView *v = w->view;
    uint32_t result = 0;
    if ([v isAccessibilityElement]) result |= 1;
    if ([[v accessibilityRole] isEqualToString:NSAccessibilityTextAreaRole]) result |= 2;
    NSRange selected = [v accessibilitySelectedTextRange];
    if (selected.location == 3 && selected.length == 0) result |= 4;
    if ([v accessibilityLineForIndex:3] == 0) result |= 8;
    NSRect caret = [v accessibilityFrameForRange:NSMakeRange(3, 0)];
    if (caret.size.width == 1 && caret.size.height == 16) result |= 16;
    if (w->window.firstResponder == v) result |= 32;
    if ([v isAccessibilityFocused] == (w->window.isKeyWindow && w->window.firstResponder == v)) result |= 64;
    return result;
}
#endif

void zw_input_ax_changed(zw_id id, int focus_changed) {
    if (!pthread_main_np()) return;
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->view) return;
        if (focus_changed) NSAccessibilityPostNotification(w->view, NSAccessibilityFocusedUIElementChangedNotification);
        NSAccessibilityPostNotification(w->view, NSAccessibilitySelectedTextChangedNotification);
    }
}

void zw_hide(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window) return;
        cancel_latch(w);
        w->hidden = true;
        flyout_monitors_remove(w);
        w->fade_gen++;
        if (w->fade && w->window.isVisible && !zw_reduced_motion()) {
            NSWindow *win = w->window;
            alpha_animate(w, 0, ZW_FADE_OUT, ^(BOOL current) {
                if (!current) return;
                [win orderOut:nil];
                win.alphaValue = 1;
            });
        } else {
            w->fading = false;
            [w->window orderOut:nil];
            w->window.alphaValue = 1;
        }
        notify_state(w);
    }
}

void zw_apply(zw_id id, const zw_params *p, uint32_t mask) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window || !p || !pthread_main_np()) return;
        if (mask & ZW_CHG_STYLE) apply_style(w, p);
        else if (mask & ZW_CHG_VIBRANCY_MATERIAL) apply_vibrancy(w, (p->style & ZW_STYLE_VIBRANCY) != 0, p->vibrancy_material);
        if (mask & ZW_CHG_LIMITS) apply_limits(w, p);
        if (mask & ZW_CHG_TITLE) apply_title(w, p);
        if (mask & ZW_CHG_BACKGROUND) apply_background(w, p);
        if (mask & ZW_CHG_SIZE) apply_size(w, p);
        if (mask & ZW_CHG_POSITION) place_content(w->window, p->x, p->y);
        if (mask & ZW_CHG_APPEARANCE) apply_appearance(w, p->appearance);
        if (mask & ZW_CHG_TRAFFIC) {
            w->has_traffic = p->has_traffic != 0;
            w->traffic_x = p->traffic_x;
            w->traffic_y = p->traffic_y;
        }
        if (mask & (ZW_CHG_TRAFFIC | ZW_CHG_STYLE | ZW_CHG_TITLE | ZW_CHG_SIZE | ZW_CHG_APPEARANCE)) apply_traffic(w);
        notify_state(w);
    }
}

#include "window_frame_state.h"
#include "window_commands.h"
#include "window_carry.h"

// TL1: the window chrome (zw_chrome): the traffic-light cluster is the union of the standard buttons that are shown, converted to window
// coordinates and flipped to the top left origin the traffic lights are stated in. The buttons are not shown in full screen.
void zw_chrome_state(zw_id id, zw_chrome *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window) return;
        NSWindow *win = w->window;
        static const NSWindowButton kinds[3] = {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton};
        NSRect u = NSZeroRect;
        BOOL any = NO;
        for (NSUInteger i = 0; i < 3; i++) {
            NSButton *b = [win standardWindowButton:kinds[i]];
            if (!b || b.isHiddenOrHasHiddenAncestor) continue;
            const NSRect r = [b convertRect:b.bounds toView:nil];
            u = any ? NSUnionRect(u, r) : r;
            any = YES;
        }
        out->titlebar = (float)titlebar_band(w);
        if (!any || w->hidden || !win.isVisible || (win.styleMask & NSWindowStyleMaskFullScreen)) return;
        out->x = (float)u.origin.x;
        out->y = (float)(win.frame.size.height - u.origin.y - u.size.height);
        out->w = (float)u.size.width;
        out->h = (float)u.size.height;
        out->flags |= ZW_CHROME_BUTTONS_VISIBLE;
    }
}

float zw_corner_radius(zw_id id, uint32_t as_os) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->window || !w->view) return 0;
        const NSWindowStyleMask m = w->window.styleMask;
        if (!(m & NSWindowStyleMaskTitled) || (m & NSWindowStyleMaskFullScreen)) return 0;
        const uint32_t os = as_os ? as_os : (uint32_t)NSProcessInfo.processInfo.operatingSystemVersion.majorVersion;
#if defined(__MAC_27_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_27_0
        if (@available(macOS 27.0, *)) {
            NSViewCornerRadii *r = os >= 27 ? w->view.effectiveCornerRadii : nil;
            if (r) return (float)MAX(r.bottomLeft, r.bottomRight);
        }
#endif
#if defined(__MAC_26_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_26_0
        if (@available(macOS 26.0, *)) {
            if (os >= 26) {
                const CGFloat clear = [w->view edgeInsetsForLayoutRegion:[NSViewLayoutRegion safeAreaLayoutRegionWithCornerAdaptation:NSViewLayoutRegionAdaptivityAxisHorizontal]].right -
                                      [w->view edgeInsetsForLayoutRegion:[NSViewLayoutRegion safeAreaLayoutRegionWithCornerAdaptation:NSViewLayoutRegionAdaptivityAxisNone]].right;
                if (clear >= 8 && clear <= 40) return (float)clear;
            }
        }
#endif
        return os >= 26 ? 16 : 10;
    }
}

#ifdef ZR_TEST_HOOKS
// Classification factored so host tests can deterministically exercise release/reuse between the two reads.
int zw_test_fullscreen_seq_validate(zw_id id, zw_id before, uint64_t tagged, zw_id after, uint32_t *out) {
    if (!out) return ZW_FAILED;
    if (!id || before != id || after != id || (uint32_t)(tagged >> 32) != ZW_GEN_OF(id)) return ZW_STALE;
    *out = (uint32_t)tagged;
    return ZW_OK;
}
int zw_test_fullscreen_enter_seq(zw_id id, uint32_t *out) {
    if (!out) return ZW_FAILED;
    const uint32_t slot = ZW_SLOT_OF(id);
    if (!id || slot >= ZW_MAX_WINDOWS) return ZW_STALE;
    const zw_id before = atomic_load_explicit(&g_live[slot], memory_order_acquire);
    const uint64_t tagged = atomic_load_explicit(&g_fullscreen_enter_seq[slot], memory_order_acquire);
    const zw_id after = atomic_load_explicit(&g_live[slot], memory_order_acquire);
    return zw_test_fullscreen_seq_validate(id, before, tagged, after, out);
}
int zw_test_fullscreen_enter_notify(zw_id id) {
    if (!pthread_main_np()) return ZW_FAILED;
    ZrWin *w = lookup(id);
    if (!w || !w->helper) return ZW_STALE;
    NSNotification *note = [NSNotification notificationWithName:NSWindowDidEnterFullScreenNotification object:w->window];
    [w->helper windowDidEnterFullScreen:note];
    return ZW_OK;
}
static int32_t appearance_dark(NSAppearance *a) {
    NSString *match = [a bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
    return [match isEqualToString:NSAppearanceNameDarkAqua] ? 1 : 0;
}
int zw_test_glass(zw_id id, zw_glass_probe *out) {
    if (!out || !pthread_main_np()) return ZW_FAILED;
    memset(out, 0, sizeof *out);
    ZrWin *w = lookup(id);
    if (!w || !w->window || !w->view) return ZW_STALE;
    [w->view layoutSubtreeIfNeeded];
    out->appearance = (int32_t)w->appearance;
    out->window_dark = appearance_dark(w->window.effectiveAppearance);
    out->content_dark = appearance_dark(w->view.effectiveAppearance);
    out->vibrancy_dark = -1;
    out->material = out->blending = out->below_content = -1;
    if (w->vibrancy) {
        out->vibrancy = 1;
        out->vibrancy_dark = appearance_dark(w->vibrancy.effectiveAppearance);
        out->material = (int32_t)w->vibrancy.material;
        out->blending = (int32_t)w->vibrancy.blendingMode;
        NSView *content = w->window.contentView;
        out->below_content = w->view.superview == content && content.subviews.firstObject == w->vibrancy;
    }
    NSButton *close = [w->window standardWindowButton:NSWindowCloseButton];
    out->close_dark = close ? appearance_dark(close.effectiveAppearance) : -1;
    out->window_opaque = w->window.opaque;
    out->layer_opaque = metal_layer(w).opaque;
    out->window_appearance_nil = w->window.appearance == nil;
    return ZW_OK;
}

int zw_test_chrome(zw_id id, zw_chrome_probe *out) {
    if (!out || !pthread_main_np()) return ZW_FAILED;
    memset(out, 0, sizeof *out);
    ZrWin *w = lookup(id);
    if (!w || !w->window) return ZW_STALE;
    NSButton *close = [w->window standardWindowButton:NSWindowCloseButton];
    if (close) {
        // The button's rectangle in window points (bottom left origin), flipped to the top left origin the traffic lights are stated in.
        const NSRect r = [close convertRect:close.bounds toView:nil];
        out->close_x = (float)r.origin.x;
        out->close_y = (float)(w->window.frame.size.height - r.origin.y - r.size.height);
        out->close_w = (float)r.size.width;
        out->close_h = (float)r.size.height;
    }
    NSButton *mini = [w->window standardWindowButton:NSWindowMiniaturizeButton];
    NSButton *zoom = [w->window standardWindowButton:NSWindowZoomButton];
    if (mini) {
        const NSRect r = [mini convertRect:mini.bounds toView:nil];
        out->mini_x = (float)r.origin.x;
        out->mini_y = (float)(w->window.frame.size.height - NSMaxY(r));
        out->mini_w = (float)r.size.width;
        out->mini_h = (float)r.size.height;
    }
    if (zoom) {
        const NSRect r = [zoom convertRect:zoom.bounds toView:nil];
        out->zoom_x = (float)r.origin.x;
        out->zoom_y = (float)(w->window.frame.size.height - NSMaxY(r));
        out->zoom_w = (float)r.size.width;
        out->zoom_h = (float)r.size.height;
    }
    zw_state s;
    zw_frame_state(id, &s);
    out->titlebar = s.titlebar;
    out->fx = s.fx;
    out->fy = s.fy;
    out->fw = s.fw;
    out->fh = s.fh;
    out->display = s.display;
    return ZW_OK;
}
#endif

void zw_destroy(zw_id id) {
    @autoreleasepool {
#ifdef ZR_TEST_HOOKS
        static BOOL teardown_traced;
        if (zw_key_trace_enabled() && cross_key_a_mode() && cross_key_wid == (uint64_t)id && !teardown_traced) {
            teardown_traced = YES;
            kt("CROSS_SETUP teardown state=%d showsDone=%d requested=%d active=%d wid=%llu", cross_key_state, cross_key_shows_done ? 1 : 0, cross_key_requested ? 1 : 0, NSApp.isActive ? 1 : 0, (unsigned long long)cross_key_wid);
        }
        if (cross_key_a_mode() && cross_key_state == 1 && cross_key_wid == (uint64_t)id) {
            cross_key_state = 3;
            cross_key_remove_observers();
        }
#endif
        ZrWin *w = lookup(id);
        if (!w) return;
        destroy_latch(w);
        zw_text_secure(id, 0);  // balanced: this window's enable goes with it
        w->ready = false;
        if (w->view) {
            [w->view zrReportOnRefresh:nil];
        }
        if (w->link) {
            [w->link invalidate];
            w->link = nil;
        }
        [w->keep_timer invalidate];
        w->keep_timer = nil;
        if (w->window) {
            // Sheets and popups that belong to this window finish CANCELED first: their requests must not outlive the window.
            zs_alerts_window_closing((__bridge void *)w->window);
            zs_panels_window_closing((__bridge void *)w->window);
            zs_popups_window_closing((__bridge void *)w->window);
            [w->vibrancy removeFromSuperview];
            w->vibrancy = nil;
            w->window.delegate = nil;
            flyout_monitors_remove(w);
            NSWindow *win = w->window;
            if (w->fade && !w->hidden && win.isVisible && !zw_reduced_motion()) {
                // The record goes away now; the NSWindow lives on (the block holds it) until its fade-out ends, then closes.
                w->fade_gen++;
                alpha_animate(w, 0, ZW_FADE_OUT, ^(BOOL current) {
                    (void)current;
                    [win orderOut:nil];
                    [win close];
                });
            } else {
                [win orderOut:nil];
                [win close];
            }
        }
        [w->view axInvalidate];  // R8d: the node elements a client still holds stop answering
        w->view->_win = nil;
        w->helper->_win = nil;
        w->window = nil;
        w->view = nil;
        w->helper = nil;
        memset(&w->host, 0, sizeof w->host);
        g_rec[ZW_SLOT_OF(id)] = nil;
        zw_wake_observers_maybe_remove();
        zw_slot_release(id);  // queued blocks naming this id are dropped from here on
    }
}

uint64_t zw_tick_target_ns(zw_id id) {
    ZrWin *w = lookup(id);
    return w && w->tick_target > 0 ? (uint64_t)(w->tick_target * 1e9) : 0;
}

uint64_t zw_tick_enter_ns(zw_id id) {
    ZrWin *w = lookup(id);
    return w && w->tick_enter > 0 ? (uint64_t)(w->tick_enter * 1e9) : 0;
}

uint64_t zw_tick_period_ns(zw_id id) {
    ZrWin *w = lookup(id);
    return w && !w->tick_keep && w->tick_dur > 0 ? (uint64_t)(w->tick_dur * 1e9) : 0;
}

int zw_tick_is_timer(zw_id id) {
    ZrWin *w = lookup(id);
    return w && w->tick_keep ? 1 : 0;
}

int zw_window_visible(zw_id id) {
    ZrWin *w = lookup(id);
    return w && w->window && !w->hidden && (w->window.occlusionState & NSWindowOcclusionStateVisible) ? 1 : 0;
}

int zw_reduced_motion(void) {
    if (g_reduced_override != 0) return g_reduced_override == 1 ? 1 : 0;
    return [[NSWorkspace sharedWorkspace] accessibilityDisplayShouldReduceMotion] ? 1 : 0;
}
#ifdef ZR_TEST_HOOKS
// TEST ONLY, main thread. mode 0: the system setting, 1: reduced, 2: not reduced (the fade tests cannot flip the system preference).
void zw_test_reduced_motion(uint32_t mode) { g_reduced_override = mode <= 2 ? (int)mode : 0; }
#endif

#ifdef ZR_TEST_HOOKS
@interface ZrDropInfo : NSObject
@property(nonatomic, strong) NSPasteboard *draggingPasteboard;
@property(nonatomic) NSDragOperation draggingSourceOperationMask;
@property(nonatomic) NSPoint draggingLocation;
@end
@implementation ZrDropInfo
@end
// A recording host: the semantics of the hit test, nesting, scopes and stale targets are core/input.zig's tests; this checks what the view
// asks the host and what it hands over.
typedef struct {
    uint32_t accept, take;
    uint32_t updates, leaves, performs;
    uint32_t kinds;
    float x, y;
    uint32_t count, first_kind, first_len, second_kind;
    uint8_t first[64];
} drop_rec;
static uint32_t th_update(void *u, float x, float y, uint32_t kinds) {
    drop_rec *r = u;
    r->updates++;
    r->kinds = kinds;
    r->x = x;
    r->y = y;
    return (kinds & ~r->accept) == 0;
}
static void th_leave(void *u) { ((drop_rec *)u)->leaves++; }
static uint32_t th_perform(void *u, float x, float y, uint32_t kinds, uint32_t count, const uint8_t *items, uint32_t len) {
    drop_rec *r = u;
    r->performs++;
    r->x = x;
    r->y = y;
    r->kinds = kinds;
    r->count = count;
    memcpy(&r->first_kind, items, 4);
    memcpy(&r->first_len, items + 4, 4);
    memcpy(r->first, items + 8, r->first_len < 64 ? r->first_len : 64);
    r->second_kind = 0;
    if (count > 1 && len > 8 + r->first_len + 4) memcpy(&r->second_kind, items + 8 + r->first_len, 4);
    return r->take;
}
static void drop_set(NSPasteboard *board, NSArray<NSPasteboardItem *> *items) {
    [board clearContents];
    [board writeObjects:items];
}
static NSPasteboardItem *drop_file_item(NSString *url) {
    NSPasteboardItem *item = [NSPasteboardItem new];
    [item setString:url forType:NSPasteboardTypeFileURL];
    return item;
}
static NSData *drop_test_png(void) {
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:2 pixelsHigh:2 bitsPerSample:8 samplesPerPixel:4
        hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    return [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
}
int zw_drop_test(void) {
    @autoreleasepool {
        if (!zw_drop_available()) return 0;  // a sandboxed or off-main run has no destination to test (the view then answers None everywhere)
        ZrWin *w = [ZrWin new];
        ZrView *view = [[ZrView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
        w->view = view; view->_win = w;
        drop_rec rec;
        memset(&rec, 0, sizeof rec);
        rec.accept = ZW_DROP_FILES;
        rec.take = 1;
        w->ready = true;
        ZrDropInfo *info = [ZrDropInfo new];
        info.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
        info.draggingLocation = NSMakePoint(10, 20);
        info.draggingSourceOperationMask = NSDragOperationCopy;
        id<NSDraggingInfo> drag = (id<NSDraggingInfo>)info;
        NSPasteboard *board = info.draggingPasteboard;
        int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "zw_drop_test: line %d: %s\n", __LINE__, #c); bad = 1; } } while (0)
        if (@available(macOS 14.0, *)) {} else { [board releaseGlobally]; return 0; }
        drop_set(board, @[drop_file_item(@"file:///tmp/%C3%A9%0Ax")]);
        NSInteger change = board.changeCount;
        // No host: the window is no destination (never a default one).
        CHECK([view draggingEntered:drag] == NSDragOperationNone);
        w->host.user = &rec; w->host.drop_update = th_update; w->host.drop_leave = th_leave; w->host.drop_perform = th_perform;
        // Operation mask: Copy is required to negotiate; Move alone is None, Copy|Move is Copy.
        info.draggingSourceOperationMask = NSDragOperationMove;
        CHECK([view draggingEntered:drag] == NSDragOperationNone && rec.updates == 0);
        info.draggingSourceOperationMask = NSDragOperationCopy | NSDragOperationMove;
        CHECK([view draggingEntered:drag] == NSDragOperationCopy && rec.updates == 1 && rec.kinds == ZW_DROP_FILES);
        CHECK(rec.x == 10 && rec.y == 80);  // the pointer in view points, origin top left
        // Hover: updates ask again, a refusal ends the hover, exiting ends it once.
        CHECK([view draggingUpdated:drag] == NSDragOperationCopy && rec.updates == 2);
        rec.accept = ZW_DROP_IMAGE;  // the target under the pointer changed to one that refuses files
        CHECK([view draggingUpdated:drag] == NSDragOperationNone && rec.leaves == 1);
        rec.accept = ZW_DROP_FILES;
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        [view draggingExited:drag];
        CHECK(rec.leaves == 2);
        [view draggingExited:drag];
        CHECK(rec.leaves == 2);  // nothing offered: no second leave
        // Perform: items arrive typed, once, with the pointer; the pasteboard is never written.
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK([view performDragOperation:drag] && rec.performs == 1 && rec.count == 1 && rec.kinds == ZW_DROP_FILES);
        CHECK(rec.first_kind == ZW_DROP_FILES && rec.first_len == 9 && memcmp(rec.first, "/tmp/\xc3\xa9\nx", 9) == 0);
        CHECK(![view performDragOperation:drag] && rec.performs == 1);  // one perform per negotiated drop
        CHECK(board.changeCount == change);
        // Close between enter and perform.
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        w->ready = false;
        CHECK(![view performDragOperation:drag] && rec.performs == 1);
        CHECK([view draggingEntered:drag] == NSDragOperationNone);
        w->ready = true;
        // Hidden windows are no destination.
        w->hidden = true;
        CHECK([view draggingEntered:drag] == NSDragOperationNone);
        w->hidden = false;
        // The host refuses the drop (full queue, stale target): NO.
        rec.take = 0;
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK(![view performDragOperation:drag] && rec.performs == 2);
        rec.take = 1;
        // Malformed items: the whole drop is refused at perform, the host sees no drop.
        NSArray<NSString *> *malformed = @[@"https://example.invalid/", @"file://[invalid/path", @"file:///tmp/%", @"file:///tmp/%GG",
            @"file:///tmp/unescaped space", @"file://remote.example/zrow-test/absent", @"file:///tmp/a?q=1", @"file:///tmp/a#f", @"file://user@/tmp/a", @"relative/path"];
        for (NSString *raw in malformed) {
            drop_set(board, @[drop_file_item(@"file:///tmp/ok"), drop_file_item(raw)]);  // a valid first item must not hide a bad second one
            const uint32_t performs = rec.performs;
            CHECK([view draggingEntered:drag] == NSDragOperationCopy);
            CHECK(![view performDragOperation:drag] && rec.performs == performs);
        }
        // Not droppable at all: text, an item of neither kind among valid ones.
        // An NSPasteboardItem can be written once: every board write gets fresh items.
        for (int variant = 0; variant < 2; variant++) {
            NSPasteboardItem *text = [NSPasteboardItem new];
            [text setString:@"ignored" forType:NSPasteboardTypeString];
            drop_set(board, variant == 0 ? @[text] : @[drop_file_item(@"file:///tmp/ok"), text]);
            CHECK([view draggingEntered:drag] == NSDragOperationNone);
            CHECK(![view performDragOperation:drag]);
        }
#undef CHECK
        [board releaseGlobally];
        return bad;
    }
}

// TIFF-only image items, with image-only pasteboard items and no file URL anywhere: writing a file URL to a pasteboard has hung inside
// CoreFoundation (`_sandbox_extension_issue`, sample in docs/handoff/dnd-os-drop.md), so this case never touches one and cannot hold a gate.
// The type is advertised, so the drag negotiates; at perform the view reads only the bytes and checks the header (never decodes) and hands the
// TIFF over as a native-internal kind 3 item that the services convert in the background (that path: services.zig "DnD TIFF drop" tests).
int zw_drop_image_test(void) {
    @autoreleasepool {
        if (!zw_drop_available()) return 0;
        ZrWin *w = [ZrWin new];
        ZrView *view = [[ZrView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
        w->view = view; view->_win = w;
        drop_rec rec;
        memset(&rec, 0, sizeof rec);
        rec.accept = ZW_DROP_IMAGE;
        rec.take = 1;
        w->ready = true;
        w->host.user = &rec; w->host.drop_update = th_update; w->host.drop_leave = th_leave; w->host.drop_perform = th_perform;
        ZrDropInfo *info = [ZrDropInfo new];
        info.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
        info.draggingLocation = NSMakePoint(10, 20);
        info.draggingSourceOperationMask = NSDragOperationCopy;
        id<NSDraggingInfo> drag = (id<NSDraggingInfo>)info;
        NSPasteboard *board = info.draggingPasteboard;
        int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "zw_drop_image_test: line %d: %s\n", __LINE__, #c); bad = 1; } } while (0)
        NSPasteboardItem *junk = [NSPasteboardItem new];
        [junk setData:[NSData dataWithBytes:"II*\0" length:4] forType:NSPasteboardTypeTIFF];
        drop_set(board, @[junk]);
        const uint32_t performs = rec.performs;
        CHECK([view draggingEntered:drag] == NSDragOperationCopy && rec.kinds == ZW_DROP_IMAGE);
        CHECK(![view performDragOperation:drag] && rec.performs == performs);  // not a readable TIFF: refused here, the host sees nothing
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:3 pixelsHigh:2 bitsPerSample:8 samplesPerPixel:4
            hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
        NSData *tiffData = [rep representationUsingType:NSBitmapImageFileTypeTIFF properties:@{}];
        CHECK(tiffData.length > 8);
        NSPasteboardItem *tiff = [NSPasteboardItem new];
        [tiff setData:tiffData forType:NSPasteboardTypeTIFF];
        drop_set(board, @[tiff]);
        const NSInteger change = board.changeCount;
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK([view performDragOperation:drag] && rec.performs == performs + 1 && rec.count == 1 && rec.kinds == ZW_DROP_IMAGE);
        CHECK(rec.first_kind == ZW_DROP_ITEM_TIFF && rec.first_len == tiffData.length && memcmp(rec.first, tiffData.bytes, 4) == 0);
        CHECK(board.changeCount == change);  // the board is never written
        // A files-only target refuses it.
        rec.accept = ZW_DROP_FILES;
        CHECK([view draggingEntered:drag] == NSDragOperationNone);
        rec.accept = ZW_DROP_IMAGE;
        // PNG and TIFF on one item: the PNG wins and needs no conversion.
        NSPasteboardItem *both = [NSPasteboardItem new];
        [both setData:drop_test_png() forType:NSPasteboardTypePNG];
        [both setData:tiffData forType:NSPasteboardTypeTIFF];
        drop_set(board, @[both]);
        CHECK([view draggingEntered:drag] == NSDragOperationCopy);
        CHECK([view performDragOperation:drag] && rec.first_kind == ZW_DROP_IMAGE);
#undef CHECK
        [board releaseGlobally];
        return bad;
    }
}
#endif

int zw_drop_available(void) {
    if (pthread_main_np() == 0) return 0;
    // Unknown sandbox status fails closed. No entitlements, permissions or file access are requested.
    int (*check)(pid_t, const char *, int, ...) = dlsym(RTLD_DEFAULT, "sandbox_check");
    return check && check(getpid(), NULL, 0) == 0;
}
void *zw_native_window(zw_id id) {
    ZrWin *w = lookup(id);
    return w ? (__bridge void *)w->window : NULL;
}

void *zw_content_view(zw_id id) {
    ZrWin *w = lookup(id);
    return w ? (__bridge void *)w->view : NULL;
}

// Pointer interruption does not change keyboard focus.
static void pointer_cancel_main(ZrWin *w, uint32_t kind, uint32_t button) {
    if (!w->ready || !w->host.on_input) return;
    zw_input in;
    memset(&in, 0, sizeof in);
    in.kind = kind;
    in.button = button;
    in.pointer_type = ZW_POINTER_MOUSE; // Only the button-scoped inspector record uses a device.
    in.timestamp_ns = (uint64_t)([NSProcessInfo processInfo].systemUptime * 1e9);
    w->host.on_input(w->host.user, &in);
}

void zw_pointer_cancel(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w) return;
        if (w->view) memset(w->view->_secondaryButtons, 0, sizeof w->view->_secondaryButtons);
        w->synth_held = 0;
        pointer_cancel_main(w, ZW_IN_POINTER_INTERRUPT, 0);
    }
}

int zw_scrollbars_always(void) {
    @autoreleasepool {
        return [NSScroller preferredScrollerStyle] == NSScrollerStyleLegacy ? 1 : 0;
    }
}

void zw_order_front(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (w && w->window && !w->hidden) [w->window orderFrontRegardless];
    }
}

void zw_window_state(zw_id id, int *visible, int *active_space) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        BOOL v = w && w->window && (w->window.occlusionState & NSWindowOcclusionStateVisible) != 0;
        if (visible) *visible = v ? 1 : 0;
        if (active_space) *active_space = (w && w->window && w->window.isOnActiveSpace) ? 1 : 0;
    }
}

int zw_wide_capable(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        NSScreen *screen = w ? w->window.screen : nil;
        return screen && [screen canRepresentDisplayGamut:NSDisplayGamutP3];
    }
}

void zw_size(zw_id id, uint32_t *w_px, uint32_t *h_px, float *scale) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        CGSize d = w && w->view ? metal_layer(w).drawableSize : CGSizeMake(1, 1);
        if (w_px) *w_px = (uint32_t)d.width;
        if (h_px) *h_px = (uint32_t)d.height;
        if (scale) *scale = w && w->window ? (float)w->window.backingScaleFactor : 1.0f;
    }
}

void zw_set_keep_drawing(zw_id id, int on) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->helper) return;
        if (!on) {
            [w->keep_timer invalidate];
            w->keep_timer = nil;
            return;
        }
        if (w->keep_timer) return;
        w->keep_timer = [NSTimer timerWithTimeInterval:1.0 / 60.0 target:w->helper selector:@selector(keepTick:) userInfo:nil repeats:YES];
        w->keep_timer.tolerance = 0.002;
        [[NSRunLoop mainRunLoop] addTimer:w->keep_timer forMode:NSRunLoopCommonModes];
    }
}

void zw_note_gpu_ns(zw_id id, uint64_t gpu_ns) {
    ZrWin *w = lookup(id);
    if (w && gpu_ns > 0) w->last_gpu_ns = gpu_ns;
}

void zw_set_paused(zw_id id, int paused) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || w->paused == (paused != 0)) return;
        w->paused = paused != 0;
        const double now = CACurrentMediaTime();
        if (w->paused) {
            w->wake_draw_at = 0;
            cancel_latch(w);
        }
        if (!w->paused && w->view && now - w->last_tick > 0.1)
            metal_layer(w).presentsWithTransaction = YES;
        const BOOL idle_wake = !w->paused && w->ready && !w->hidden && w->view &&
            (now - w->last_tick >= 0.012) && metal_layer(w).hidden && [w->view zrCanCompose];
        if (!w->paused) {
            CADisplayLink *link = ensure_display_link(w);
            if (link) link.paused = NO;
        } else if (w->link) {
            w->link.paused = !(w->view && w->view->_displayReportCount > 0);
        }
        if (idle_wake) {
            __weak ZrWin *weak = w;
            const double last = w->last_tick;
            dispatch_async(dispatch_get_main_queue(), ^{
                ZrWin *live = weak;
                if (!live || live->paused || !live->ready || live->hidden || live->last_tick != last ||
                    !live->view || !metal_layer(live).hidden || ![live->view zrCanCompose]) return;
                const double t = CACurrentMediaTime();
                live->tick_enter = live->last_tick = live->wake_draw_at = t;
                live->host.on_frame(live->host.user);
                live->tick_enter = 0;
            });
        }
        if (w->paused && w->transparent && !w->vibrancy && w->window.hasShadow) {
            __weak ZrWin *weak = w;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
                ZrWin *s = weak;
                if (s && s->window && s->transparent && !s->vibrancy) [s->window invalidateShadow];
            });
        }
    }
}

// The id is checked where the request is made (any thread: a request for a window that is gone is refused with ZW_STALE) and
// again on the main thread when the block runs (the window may have closed, or its slot been reused, in between).
int zw_request_resize(zw_id id, float width, float height) {
    if (!zw_slot_live(id)) return ZW_STALE;
    dispatch_async(dispatch_get_main_queue(), ^{
        ZrWin *w = lookup(id);
        if (!w || !w->window || w->hidden) return;
        if (w->probe) {
            [w->window orderFrontRegardless];  // a probe resize needs a window that can draw: not occluded behind another app
            [w->view viewWillStartLiveResize];
        }
        [w->window setContentSize:NSMakeSize(width, height)];
        if (getenv("ZROWUI_DEBUG_VIS")) {
            NSRect now = [w->window contentRectForFrameRect:w->window.frame];
            fprintf(stderr, "[resize] requested %.0fx%.0f, content now %.0fx%.0f, level %ld, visible %d\n", width, height, now.size.width, now.size.height, (long)w->window.level, (int)((w->window.occlusionState & NSWindowOcclusionStateVisible) != 0));
        }
        if (w->probe) [w->view viewDidEndLiveResize];
    });
    return ZW_OK;
}

// TL1: the main thread reports the window's state again: notify_state sends window_state and window_chrome when they changed (the id is
// checked here and again when the block runs, so a window that closed in between is dropped).
int zw_request_state(zw_id id) {
    if (!zw_slot_live(id)) return ZW_STALE;
    dispatch_async(dispatch_get_main_queue(), ^{
        ZrWin *w = lookup(id);
        if (w) notify_state(w);
    });
    return ZW_OK;
}

int zw_request_close(zw_id id) {
    if (!zw_slot_live(id)) return ZW_STALE;
    dispatch_async(dispatch_get_main_queue(), ^{
        ZrWin *w = lookup(id);
        if (w) request_close_main(w);
    });
    return ZW_OK;
}

#ifdef ZR_AUTOMATION_SYNTH
// Tests: the window, or with 0 any one that is open, never comes to the screen from now on and hears clicks and keys as one that is there.
zw_id zw_test_hear(zw_id id) {
    if (!pthread_main_np()) return 0;
    ZrWin *w = lookup(id);
    for (int i = 0; !id && !w && i < ZW_MAX_WINDOWS; i++) w = g_rec[i];
    if (!w || !w->window) return 0;
    w->off_screen = true;
    w->hidden = false;
    return w->id;
}
#endif

int zw_request_close_now(zw_id id) {
    if (!pthread_main_np()) return ZW_FAILED;
    ZrWin *w = lookup(id);
    if (!w || !w->window) return ZW_STALE;
    if (w->hidden || !w->ready) return ZW_UNAVAILABLE;
    request_close_main(w);
    return ZW_OK;
}

#include "window_synth.inc"

#include "window_text_services.inc"

void zw_set_cursor(zw_id id, int kind) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->view || kind < 0 || kind > ZW_CURSOR_LAST || w->cursor == kind) return;
        w->cursor = kind;
        [w->window invalidateCursorRectsForView:w->view];
    }
}

void zw_text_discard_marked(zw_id id) {
    @autoreleasepool {
        ZrWin *w = lookup(id);
        if (!w || !w->view) return;
        w->discards++;
        NSTextInputContext *ic = w->view.inputContext;
        [ic discardMarkedText];
        [ic invalidateCharacterCoordinates];
    }
}

// Runs `work` on the main thread for a test hook and waits for it, but not for ever: the wait ends after ZW_MAIN_WAIT_MS when the main thread has not taken the
// work up (nothing serves the main queue: the loop ended, or never ran). A late block that finds its caller gone does nothing and never touches the caller's
// stack; one that has started is always waited for (it is running now). Returns false on the deadline.
static uint32_t g_main_wait_ms = 5000;  // ZW_MAIN_WAIT_MS unless a test shortens it (zw_main_wait_ms)
#ifdef ZR_TEST_HOOKS
void zw_main_wait_ms(uint32_t ms) { g_main_wait_ms = ms ? ms : 5000; }
#endif
@interface ZrMainCall : NSObject {
@public
    void (^work)(void);
    NSLock *lock;
    dispatch_semaphore_t done;
    bool started, abandoned;
}
@end
@implementation ZrMainCall
@end
static bool run_on_main(void (^work)(void)) {
    if (pthread_main_np()) {
        work();
        return true;
    }
    ZrMainCall *c = [ZrMainCall new];
    c->work = [work copy];
    c->lock = [NSLock new];
    c->done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_main_queue(), ^{
        [c->lock lock];
        const bool skip = c->abandoned;
        if (!skip) c->started = true;
        [c->lock unlock];
        if (skip) return;
        c->work();
        dispatch_semaphore_signal(c->done);
    });
    if (dispatch_semaphore_wait(c->done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)g_main_wait_ms * NSEC_PER_MSEC)) == 0) return true;
    [c->lock lock];
    const bool running = c->started;
    if (!running) c->abandoned = true;
    [c->lock unlock];
    if (!running) return false;
    dispatch_semaphore_wait(c->done, DISPATCH_TIME_FOREVER);  // it has started on the main thread: it finishes
    return true;
}

int zw_run_on_main(void (*fn)(void *arg), void *arg) {
    return run_on_main(^{ fn(arg); }) ? ZW_OK : ZW_TIMEOUT;
}

#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
int zw_text_synth(zw_id id, uint32_t kind, const char *utf8, uint32_t bytes, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    if (!zw_slot_live(id)) return ZW_STALE;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(id)])) return ZW_UNAVAILABLE;
#ifdef ZR_TEST_HOOKS
    if (kind < ZW_TXS_SET_MARKED || kind > ZW_TXS_KEY_STATE || (bytes != 0 && !utf8)) return ZW_FAILED;
#else
    if (kind < ZW_TXS_SET_MARKED || kind > ZW_TXS_DO_COMMAND || (bytes != 0 && !utf8)) return ZW_FAILED;
#endif
    NSData *data = [NSData dataWithBytes:utf8 length:bytes];
    __block int rc = ZW_STALE;
    void (^work)(void) = ^{
        ZrWin *w = lookup(id);
        if (w && zs_alerts_window_blocked((__bridge void *)w->window)) { rc = ZW_UNAVAILABLE; return; }
        if (w && w->view) rc = [w->view synthText:kind utf8:data a:a b:b c:c d:d] ? ZW_OK : ZW_FAILED;
    };
    if (!run_on_main(work)) return ZW_TIMEOUT;
    return rc;
}
#endif

#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
static uint32_t float_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}
static float bits_float(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

int zw_text_query(zw_id id, uint32_t kind, uint32_t a, uint32_t b, uint32_t out[8], char *text, uint32_t text_cap, uint32_t *text_len) {
    if (!zw_slot_live(id)) return ZW_STALE;
    if (!atomic_load(&g_live_test_input[ZW_SLOT_OF(id)]) && !atomic_load(&g_live_automation[ZW_SLOT_OF(id)])) return ZW_UNAVAILABLE;
    if (kind == ZW_TXQ_INPUT_METHOD) return ZW_UNAVAILABLE; // the Linux input-method state (LX10a): AppKit owns its input context
    if (kind < ZW_TXQ_SELECTED || kind > ZW_TXQ_DISCARDS || !out) return ZW_FAILED;
    __block int rc = ZW_STALE;
    uint32_t res[8] = {0};
    __block uint32_t *r = res;
    __block NSString *result_text = nil;
    void (^work)(void) = ^{
        ZrWin *w = lookup(id);
        if (!w || !w->view) return;
        ZrView *v = w->view;
        rc = ZW_OK;
        switch (kind) {
        case ZW_TXQ_SELECTED: {
            NSRange x = [v selectedRange];
            r[0] = loc_of(x);
            r[1] = len_of(x);
            break;
        }
        case ZW_TXQ_MARKED: {
            NSRange x = [v markedRange];
            r[0] = loc_of(x);
            r[1] = len_of(x);
            break;
        }
        case ZW_TXQ_HAS_MARKED: r[0] = [v hasMarkedText] ? 1 : 0; break;
        case ZW_TXQ_SUBSTRING: {
            NSRange actual = NSMakeRange(NSNotFound, 0);
            NSAttributedString *s = [v attributedSubstringForProposedRange:NSMakeRange(a, b) actualRange:&actual];
            r[0] = loc_of(actual);
            r[1] = len_of(actual);
            r[2] = s ? 1 : 0;
            result_text = s.string;
            break;
        }
        case ZW_TXQ_FIRST_RECT:
        case ZW_TXQ_FIRST_RECT_VIEW: {
            NSRange actual = NSMakeRange(NSNotFound, 0);
            NSRect x = [v firstRectForCharacterRange:NSMakeRange(a, b) actualRange:&actual];
            if (kind == ZW_TXQ_FIRST_RECT_VIEW) {
                NSRect vr = [v convertRect:[w->window convertRectFromScreen:x] fromView:nil];
                x = NSMakeRect(vr.origin.x, v.bounds.size.height - vr.origin.y - vr.size.height, vr.size.width, vr.size.height);
            }
            r[0] = float_bits((float)x.origin.x);
            r[1] = float_bits((float)x.origin.y);
            r[2] = float_bits((float)x.size.width);
            r[3] = float_bits((float)x.size.height);
            r[4] = loc_of(actual);
            r[5] = len_of(actual);
            break;
        }
        case ZW_TXQ_INDEX: {
            NSPoint vp = NSMakePoint(bits_float(a), v.bounds.size.height - bits_float(b));
            NSPoint sp = [w->window convertPointToScreen:[v convertPoint:vp toView:nil]];
            const NSUInteger i = [v characterIndexForPoint:sp];
            r[0] = i == NSNotFound ? ZW_NO_RANGE : (uint32_t)i;
            break;
        }
        case ZW_TXQ_SECURE:
#ifdef ZR_TEST_HOOKS
            r[0] = (uint32_t)g_secure_enables;
            r[1] = w->secure ? 1 : 0;
            r[2] = secure_input_enabled();
            r[3] = v.inputContext.allowedInputSourceLocales != nil ? 1 : 0;
            r[4] = g_secure_unavailable;
            r[5] = g_saved_source != NULL ? 1 : 0;
            result_text = current_source_id();
#else
            rc = ZW_UNAVAILABLE;
#endif
            break;
        case ZW_TXQ_CURSOR:
            r[0] = w->cursor == 1 ? 1 : 0;  // 1 only for the I-beam (the query predates the other cursors)
            r[1] = w->cursor_resets;
            break;
        case ZW_TXQ_FIRST_RESPONDER:
            r[0] = w->window.firstResponder == v ? 1 : 0;
            r[1] = window_is_key(w) ? 1 : 0;
            break;
        case ZW_TXQ_DISCARDS: r[0] = w->discards; break;
        default: rc = ZW_FAILED; break;
        }
    };
    if (!run_on_main(work)) return ZW_TIMEOUT;
    if (rc != ZW_OK) return rc;
    memcpy(out, res, sizeof res);
    uint32_t n = 0;
    if (result_text && text && text_cap) {
        NSData *d = [result_text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
        n = (uint32_t)MIN(d.length, (NSUInteger)text_cap);
        memcpy(text, d.bytes, n);
    }
    if (text_len) *text_len = n;
    return ZW_OK;
}
#endif

// W2-5 webview hooks: expose parent view ordering (below Metal view) and restore CAMetalLayer opacity when last webview leaves.
NSView *zw_webview_window_parent(uint64_t wid, NSView **out_parent) {
    ZrWin *w = lookup((zw_id)wid);
    if (!w || !w->view || !w->view.superview) {
        if (out_parent) *out_parent = nil;
        return nil;
    }
    if (out_parent) *out_parent = w->view.superview;
    return (NSView *)w->view;
}

__attribute__((visibility("hidden"))) void zrw_webview_window_layer_count(uint64_t window_id, uint32_t count) {
    void (^apply)(void) = ^{
        ZrWin *w = lookup((zw_id)window_id);
        if (!w) return;
        w->webview_count = count;
        apply_translucency(w);
    };
    if ([NSThread isMainThread]) apply();
    else dispatch_async(dispatch_get_main_queue(), apply);
}

int32_t zw_can_compose(zw_id id) {
    ZrWin *w = lookup(id);
    return (w && w->view && [w->view zrCanCompose]) ? 1 : 0;
}
