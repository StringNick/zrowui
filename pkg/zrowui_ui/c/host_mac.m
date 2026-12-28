// The host contract (pkg/host/c/zh.h) over the AppKit window and loop of pkg/platform_macos and the event queue of ui_host_shim.c.
#import <AppKit/AppKit.h>

#include "ui_host_shim.h"
#include "zh.h"
#include "zh_apple.h"

extern int32_t zmb_win_open_plain(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t capture, void *host, void *mtl_device,
                                  uint64_t *out_id, void **out_layer);
extern void zmb_win_show(uint64_t id);
extern void zmb_win_destroy(uint64_t id);
extern void zmb_win_size(uint64_t id, uint32_t *w_px, uint32_t *h_px, float *scale);
extern void zmb_win_set_paused(uint64_t id, int32_t paused);
extern void zmb_win_set_cursor(uint64_t id, int32_t kind);
extern void zmb_win_ax_changed(uint64_t id, int32_t layout, uint32_t focus_index, uint32_t focus_gen);
extern int32_t zmb_loop_pump_begin_deferred(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake, uint64_t on_trigger, uint32_t signals, uint32_t deadline_ms);
extern void zmb_register_launch_defaults(void);
extern int32_t zmb_loop_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke);
extern int32_t zmb_loop_pump_end(uint32_t *signals, uint32_t *runs, uint32_t *off_main, uint32_t *teardown_failed);
extern int32_t zmb_guard_start(uint32_t threshold_ms, uint32_t say);
extern int32_t zmb_guard_stop(void);
extern int zl_wake(void);
extern void zmb_promote_foreground(void);

// A turn of the loop longer than this is told of on stderr, with the functions it was in.
enum { STALL_SAID_MS = 250 };

static uint64_t g_queue, g_window;
static bool g_guarded;
static bool g_ax_enabled;
static int g_last_cursor = -1;
static NSMutableArray *g_watching;

static void put_screen(void) {
    if (!g_window) return;
    zh_screen_info s = { .text_scale = 1.0f, .flags = 0u };
    zmb_win_size(g_window, &s.w_px, &s.h_px, &s.scale);
    NSAppearanceName look = [NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    if ([look isEqualToString:NSAppearanceNameDarkAqua]) s.flags |= ZH_SCREEN_DARK;
    NSWorkspace *ws = NSWorkspace.sharedWorkspace;
    if (ws.accessibilityDisplayShouldReduceMotion) s.flags |= ZH_SCREEN_REDUCED_MOTION;
    if (ws.accessibilityDisplayShouldIncreaseContrast) s.flags |= ZH_SCREEN_CONTRAST;
    if (NSApp.userInterfaceLayoutDirection == NSUserInterfaceLayoutDirectionRightToLeft) s.flags |= ZH_SCREEN_RTL;
    bool ax_on = ws.isVoiceOverEnabled || (g_queue && zui_macos_host_ax_queried(g_queue) != 0);
    g_ax_enabled = ax_on;
    if (ax_on) s.flags |= ZH_SCREEN_AX_ON;
    zh_put_screen(&s);
}

static void watch(NSNotificationCenter *center, NSNotificationName name, void (^then)(void)) {
    id token = [center addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) { (void)n; then(); }];
    [g_watching addObject:@[ center, token ]];
}

static void life(uint32_t what) { zh_push(ZH_EV_LIFE, &what, 1, NULL, 0, 0, NULL, 0); }

static int32_t mac_open(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device) {
    if (g_window) return ZH_UNAVAILABLE;
    zmb_promote_foreground();
    zmb_register_launch_defaults();
    [NSApplication sharedApplication];
    if (NSApp.activationPolicy != NSApplicationActivationPolicyRegular) {
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    }
    g_queue = zui_macos_host_create();
    if (!g_queue) return ZH_UNAVAILABLE;
    void *layer = NULL;
    int32_t rc = zmb_win_open_plain(title, w, h, bg_rgb, flags & 1u, (void *)(uintptr_t)zui_macos_host_ptr(g_queue), gpu_device, &g_window, &layer);
    if (rc) {
        zui_macos_host_destroy(g_queue);
        g_queue = g_window = 0;
        return rc;
    }
    if (zmb_loop_pump_begin_deferred(g_queue, zui_loop_cb_ready(), zui_loop_cb_stopped(), 0, zui_loop_cb_trigger(), 1, 0)) {
        zmb_win_destroy(g_window);
        zui_macos_host_destroy(g_queue);
        g_queue = g_window = 0;
        return ZH_UNAVAILABLE;
    }
    g_guarded = zmb_guard_start(STALL_SAID_MS, 1) == 0;
    g_watching = [NSMutableArray new];
    NSNotificationCenter *own = NSNotificationCenter.defaultCenter;
    watch(own, NSApplicationDidBecomeActiveNotification, ^{ life(ZH_LIFE_ACTIVE); zh_apple_permission_look(); });
    watch(own, NSApplicationDidResignActiveNotification, ^{ life(ZH_LIFE_INACTIVE); });
    watch(own, NSApplicationDidHideNotification, ^{ life(ZH_LIFE_BACKGROUND); });
    watch(own, NSApplicationDidUnhideNotification, ^{ life(ZH_LIFE_FOREGROUND); });
    watch(NSWorkspace.sharedWorkspace.notificationCenter, NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification, ^{ put_screen(); });
    watch(NSDistributedNotificationCenter.defaultCenter, @"AppleInterfaceThemeChangedNotification", ^{ dispatch_async(dispatch_get_main_queue(), ^{ put_screen(); }); });
    put_screen();
    zh_put_surface(layer, ZH_SURFACE_METAL);
    return ZH_OK;
}

static void mac_show(void) {
    if (!g_window) return;
    zmb_win_show(g_window);
}

static void mac_close(void) {
    if (!g_window) return;
    for (NSArray *w in g_watching) [w[0] removeObserver:w[1]];
    g_watching = nil;
    if (g_guarded) zmb_guard_stop();
    uint32_t a, b, c, d;
    zmb_loop_pump_end(&a, &b, &c, &d);
    zmb_win_destroy(g_window);
    zui_macos_host_destroy(g_queue);
    g_window = g_queue = 0;
    g_ax_enabled = false;
    g_last_cursor = -1;
}

static int32_t mac_wait(uint32_t timeout_ms) {
    if (!g_queue) return ZH_STOPPED;
    uint32_t events, woke, ready, wakes, reason = 0;
    if (zmb_loop_pump_step(timeout_ms, &events, &woke)) return ZH_STOPPED;
    zui_loop_state_poll(g_queue, &ready, &wakes, &reason);
    zui_loop_state_reset(g_queue);
    if (!g_ax_enabled && zui_macos_host_ax_queried(g_queue) != 0) put_screen();
    return reason == 1u || reason == 2u ? ZH_STOPPED : ZH_OK;  // asked to stop, or a signal
}

static int32_t mac_poll(uint32_t *u, float *f, uint64_t *ts_ns, uint8_t *chars, uint32_t *chars_len) {
    if (!g_queue) return ZUI_EV_NONE;
    int32_t kind = zui_macos_host_poll(g_queue, u, 8, f, 4, ts_ns, chars, 16, chars_len);
    if (kind == ZUI_EV_RESIZE) {
        put_screen();
        return ZH_EV_WAKE;
    }
    // Seen again after it was covered: what is on the layer may be old.
    if (kind == ZUI_EV_STATE) return u[0] & 1u ? ZH_EV_FRAME : ZH_EV_WAKE;
    return kind;
}

static int32_t mac_text(uint8_t *out, size_t cap, uint32_t *len) { return g_queue ? zui_macos_host_event_text(g_queue, out, cap, len) : -1; }
static void mac_frames(int on) { if (g_window) zmb_win_set_paused(g_window, !on); }
static void mac_cursor(int kind) {
    if (!g_window || kind == g_last_cursor) return;
    g_last_cursor = kind;
    zmb_win_set_cursor(g_window, kind);
}

static void mac_editor(const zh_editor *e) {
    if (!g_queue || !e) return;
    zui_macos_host_set_text_active(g_queue, e->active ? 1 : 0);
    if (e->active) zui_macos_host_set_caret(g_queue, e->caret[0], e->caret[1], e->caret[2], e->caret[3]);
}

static void mac_ax(const uint8_t *packed, size_t len, const uint32_t *dropped, size_t dropped_count, int layout_changed, uint32_t focus_index, uint32_t focus_generation) {
    if (!g_queue || !g_window) return;
    zui_macos_host_set_ax_tree(g_queue, packed, len, dropped, dropped_count);
    zmb_win_ax_changed(g_window, layout_changed, focus_index, focus_generation);
}

static void mac_wake(void) { zl_wake(); }

__attribute__((constructor)) static void mac_register(void) {
    static zh_system s = {
        .open = mac_open, .show = mac_show, .close = mac_close, .wait = mac_wait, .poll = mac_poll, .text = mac_text, .frames = mac_frames,
        .editor = mac_editor, .cursor = mac_cursor, .ax = mac_ax, .ask = zh_apple_ask, .info = zh_apple_info, .wake = mac_wake,
    };
    s.uses = zh_apple_uses();
    s.caps = zh_apple_caps();
    zh_register(&s);
}
