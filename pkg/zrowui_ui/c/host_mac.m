// The host contract (pkg/host/c/zh.h) over the AppKit window and loop of pkg/platform_macos and the event queue of ui_host_shim.c.
#import <AppKit/AppKit.h>

#include "ui_host_shim.h"
#include "zh.h"
#include "zh_apple.h"

extern int32_t zmb_win_open_plain(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t capture, uint32_t panel, uint32_t titlebar_flags, void *host, void *mtl_device,
                                  uint64_t *out_id, void **out_layer);
extern void zmb_win_show(uint64_t id);
extern int32_t zmb_win_focus(uint64_t id);
extern void zmb_win_set_title(uint64_t id, const char *title);
extern uint32_t zmb_win_drag_start(uint64_t id);
extern void zmb_win_chrome_state(uint64_t id, void *out_chrome);
extern uint32_t zmb_win_stand(uint64_t id, float place[4]);
extern void zmb_win_set_place(uint64_t id, const float place[4]);
extern uint32_t zmb_displays_room(float *rows, uint32_t cap);
extern void zmb_win_destroy(uint64_t id);
extern void zmb_win_size(uint64_t id, uint32_t *w_px, uint32_t *h_px, float *scale);
extern void zmb_win_set_paused(uint64_t id, int32_t paused);
extern void zmb_win_set_cursor(uint64_t id, int32_t kind);
extern void zmb_win_ax_changed(uint64_t id, int32_t layout, uint32_t focus_index, uint32_t focus_gen);
extern int32_t zmb_loop_pump_begin_deferred(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake, uint64_t on_trigger, uint32_t signals, uint32_t deadline_ms);
extern void zmb_register_launch_defaults(void);
extern int32_t zmb_loop_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke);
extern int32_t zmb_loop_pump_end(uint32_t *signals, uint32_t *runs, uint32_t *off_main, uint32_t *teardown_failed);
extern int32_t zmb_loop_watch_fd(uint32_t slot, int32_t fd, uint32_t want_write);
extern int32_t zmb_loop_watch_proc(uint32_t slot, int32_t pid);
extern int32_t zmb_loop_watch_arm(uint32_t slot);
extern int32_t zmb_loop_watch_cancel_begin(uint32_t slot);
extern uint64_t zmb_loop_watch_cancel_wait(uint64_t slots);
extern uint64_t zmb_loop_watch_ready_mask(void);
extern int32_t zmb_loop_watch_take(uint32_t slot);
extern int32_t zmb_guard_start(uint32_t threshold_ms, uint32_t say);
extern int32_t zmb_guard_stop(void);
extern int zl_wake(void);
extern void zmb_promote_foreground(void);
extern int32_t zmb_app_delegate_install(void);
extern void zmb_app_delegate_uninstall(void);
extern int32_t zmb_app_lifecycle_poll(uint32_t *out_words, size_t words, uint8_t *out_bytes, size_t bytes_cap, uint32_t *out_bytes_len);
extern int32_t zmb_app_termination_pending(void);
extern int32_t zmb_app_reply_terminate(int32_t accept);
extern int32_t zmb_win_is_key(uint64_t id);
extern uint64_t zmb_win_native_window(uint64_t id);
extern int32_t zmb_menu_new(uint64_t *out_menu);
extern int32_t zmb_menu_update(uint64_t menu, const uint8_t *packed, size_t len, uint32_t top, uint32_t *changes);
extern int32_t zmb_menu_install_bar(uint64_t menu);
extern int32_t zmb_menu_set_states(const uint32_t *pairs, size_t words);
extern void zmb_menu_set_handler(uint64_t cb_fn, uint64_t user);
extern int32_t zmb_tray_create(const uint8_t *id, size_t id_len, const uint8_t *title, size_t title_len, const uint8_t *tip, size_t tip_len, uint64_t *out_raw, uint64_t *out_tray_id);
extern void zmb_tray_close(uint64_t tray);
extern int32_t zmb_tray_icon(uint64_t tray, const uint8_t *png, size_t png_len, uint32_t templ);
extern int32_t zmb_tray_text(uint64_t tray, const uint8_t *text, size_t len, uint32_t tooltip);
extern int32_t zmb_tray_set_menu(uint64_t tray, const uint8_t *packed, size_t len, uint32_t top);
extern int32_t zmb_tray_set_manual_click(uint64_t tray, int32_t manual);
extern int32_t zmb_tray_popup_owned(uint64_t tray, uint64_t token);
extern int32_t zmb_tray_info(uint64_t tray, float *out_bounds, size_t bounds_len, uint32_t *out_dark, uint32_t *out_visible);
extern int32_t zmb_tray_poll_event(uint32_t *out_u32, size_t u32_len, uint64_t *out_tray_id, float *out_bounds, size_t bounds_len);

// A turn of the loop longer than this is told of on stderr, with the functions it was in.
enum { STALL_SAID_MS = 250 };

typedef struct mac_win {
    uint64_t queue, id;  // both 0 while no window has the number
    int cursor;
    bool ax_on, panel, titlebar;
} mac_win;

typedef struct mac_chrome_state {
    float x, y, w, h, titlebar;
    uint32_t flags;
} mac_chrome_state;

static mac_win g_wins[ZH_WINDOWS + 1u];  // by number
static uint32_t g_open, g_heard;         // how many there are, and whose event was polled last
static uint32_t g_reason;                // why the loop was asked to stop
static uint64_t g_tray;                  // the icon in the menu bar, 0 for none
static bool g_running, g_guarded, g_signaled;
static NSMutableArray *g_watching;

static void put_screen(uint32_t win) {
    mac_win *w = &g_wins[win];
    if (!w->id) return;
    zh_screen_info s = { .text_scale = 1.0f, .flags = 0u };
    zmb_win_size(w->id, &s.w_px, &s.h_px, &s.scale);
    if (w->titlebar) {
        mac_chrome_state ch = { 0 };
        zmb_win_chrome_state(w->id, &ch);
        if ((ch.flags & 1u) != 0u && ch.x + ch.w > 0.0f) s.caption[0] = ch.x + ch.w;
        if (ch.titlebar > 0.0f) s.caption[2] = ch.titlebar;
    }
    NSAppearanceName look = [NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    if ([look isEqualToString:NSAppearanceNameDarkAqua]) s.flags |= ZH_SCREEN_DARK;
    NSWorkspace *ws = NSWorkspace.sharedWorkspace;
    if (ws.accessibilityDisplayShouldReduceMotion) s.flags |= ZH_SCREEN_REDUCED_MOTION;
    if (ws.accessibilityDisplayShouldIncreaseContrast) s.flags |= ZH_SCREEN_CONTRAST;
    if (NSApp.userInterfaceLayoutDirection == NSUserInterfaceLayoutDirectionRightToLeft) s.flags |= ZH_SCREEN_RTL;
    w->ax_on = ws.isVoiceOverEnabled || zui_macos_host_ax_queried(w->queue) != 0;
    if (w->ax_on) s.flags |= ZH_SCREEN_AX_ON;
    zh_put_screen(win, &s);
}

static void put_screens(void) { for (uint32_t win = ZH_FIRST; win <= ZH_WINDOWS; win++) put_screen(win); }

static void watch(NSNotificationCenter *center, NSNotificationName name, void (^then)(void)) {
    id token = [center addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) { (void)n; then(); }];
    [g_watching addObject:@[ center, token ]];
}

static void life(uint32_t what) { zh_push(0, ZH_EV_LIFE, &what, 1, NULL, 0, 0, NULL, 0); }

static void ask_to_quit(uint32_t who) { zh_push(0, ZH_EV_QUIT, &who, 1, NULL, 0, 0, NULL, 0); }

// The first signal is a request the app may refuse, the second one is not. 1: the loop ends.
static int on_trigger(void *user, uint32_t reason, uint32_t arg) {
    (void)user; (void)arg;
    if (reason == 2u && !g_signaled) { g_signaled = true; ask_to_quit(ZH_QUIT_SYSTEM); return 0; }
    g_reason = reason;
    return 1;
}

// What the delegate of the app was told. For LIFE_REOPEN it has brought a window back from the Dock, if one lies there.
enum { LIFE_QUIT = 1, LIFE_REOPEN = 3, LIFE_OPEN_URLS = 4, LIFE_OPEN_FILES = 5 };

// [1, count, then the length and the bytes of each], all words of 32 bits.
static NSArray<NSString *> *names_of(const uint8_t *b, uint32_t len) {
    NSMutableArray<NSString *> *out = [NSMutableArray new];
    for (uint32_t at = 8, n; at + 4 <= len; at += 4 + n) {
        memcpy(&n, b + at, 4);
        if (n > len - at - 4) break;
        NSString *name = [[NSString alloc] initWithBytes:b + at + 4 length:n encoding:NSUTF8StringEncoding];
        if (name) [out addObject:name];
    }
    return out;
}

static void tell(NSDictionary *event) {
    NSData *json = [NSJSONSerialization dataWithJSONObject:event options:0 error:NULL];
    if (json) zh_push_system(json.bytes, json.length);
}

static void hear_delegate(void) {
    static uint8_t bytes[64 * 1024];  // the most it gives
    uint32_t w[4], len;
    while (zmb_app_lifecycle_poll(w, 4, bytes, sizeof bytes, &len) == 1) {
        // A held Cmd+Q asks once.
        if (w[0] == LIFE_QUIT && !w[3]) ask_to_quit(w[2] ? ZH_QUIT_SYSTEM : ZH_QUIT_PERSON);
        if (w[0] == LIFE_REOPEN && !w[1]) zh_push(0, ZH_EV_REOPEN, NULL, 0, NULL, 0, 0, NULL, 0);
        if (w[0] != LIFE_OPEN_URLS && w[0] != LIFE_OPEN_FILES) continue;
        NSArray<NSString *> *names = names_of(bytes, len);
        if (!names.count) { fputs("zrowui: more was opened with the app at once than it can take, and nothing of it is told\n", stderr); continue; }
        if (w[0] == LIFE_OPEN_FILES) tell(@{ @"Files" : @{ @"paths" : names } });
        else for (NSString *url in names) tell(@{ @"Link" : @{ @"url" : url } });
    }
}

static void mac_stay(void) { if (zmb_app_termination_pending()) zmb_app_reply_terminate(0); }

static NSMenu *g_bar;    // ours, once it is there
static uint64_t g_menu;  // what makes it
static bool g_asks;
static NSData *g_rows;   // the menus of the app
static uint32_t g_top;

// As `MenuItem.pack` writes it.
static void put_row(NSMutableData *out, uint32_t kind, uint32_t role, uint32_t mods, const char *key, NSString *label, uint32_t below) {
    const uint32_t head[] = { kind, role, 0, 0, mods, below };
    const char *texts[] = { label.UTF8String, key };
    [out appendBytes:head length:sizeof head];
    for (int i = 0; i < 2; i++) {
        const uint32_t n = (uint32_t)strlen(texts[i]);
        [out appendBytes:&n length:sizeof n];
        [out appendBytes:texts[i] length:n];
    }
}

static void on_menu(void *user, uint32_t command, uint32_t source) {
    (void)user; (void)source;
    uint32_t front = 0;
    for (uint32_t win = ZH_FIRST; win <= ZH_WINDOWS; win++) if (g_wins[win].id && zmb_win_is_key(g_wins[win].id)) front = win;
    zh_push(front, ZH_EV_MENU, &command, 1, NULL, 0, 0, NULL, 0);
    zl_wake();
}

// The menu with Cmd+Q and Cmd+H, those of the app, and Cmd+W once the app is asked before a window closes: AppKit greys that out where the window in
// front has no close button. A bar the app has made with calls of its own stays.
static int32_t put_menu_bar(void) {
    enum { ITEM = 1, LINE = 2, MENU = 3, MINIMIZE = 9, ZOOM = 10, CLOSE = 11, HIDE = 15, HIDE_OTHERS = 16, UNHIDE = 17, QUIT = 18, WINDOW = 22, ALT = 4, CMD = 8 };
    if (NSApp.mainMenu && NSApp.mainMenu != g_bar) return ZH_UNAVAILABLE;
    if (!g_menu && zmb_menu_new(&g_menu)) return ZH_UNAVAILABLE;
    NSString *name = NSProcessInfo.processInfo.processName;
    NSMutableData *all = [NSMutableData new];
    put_row(all, MENU, 0, 0, "", @"", 5);
    put_row(all, ITEM, HIDE, CMD, "h", [@"Hide " stringByAppendingString:name], 0);
    put_row(all, ITEM, HIDE_OTHERS, CMD | ALT, "h", @"Hide Others", 0);
    put_row(all, ITEM, UNHIDE, 0, "", @"Show All", 0);
    put_row(all, LINE, 0, 0, "", @"", 0);
    put_row(all, ITEM, QUIT, CMD, "q", [@"Quit " stringByAppendingString:name], 0);
    if (g_rows) [all appendData:g_rows];
    if (g_asks) {
        put_row(all, MENU, WINDOW, 0, "", @"Window", 3);
        put_row(all, ITEM, CLOSE, CMD, "w", @"Close Window", 0);
        put_row(all, ITEM, MINIMIZE, CMD, "m", @"Minimize", 0);
        put_row(all, ITEM, ZOOM, 0, "", @"Zoom", 0);
    }
    uint32_t changes;
    if (zmb_menu_update(g_menu, all.bytes, all.length, g_top + (g_asks ? 2 : 1), &changes)) return ZH_STOPPED;
    if (g_bar) return ZH_OK;
    zmb_menu_set_handler((uint64_t)(uintptr_t)on_menu, 0);
    if (zmb_menu_install_bar(g_menu)) return ZH_STOPPED;
    g_bar = NSApp.mainMenu;
    return ZH_OK;
}

static int32_t mac_menu_bar(const uint8_t *rows, size_t len, uint32_t top, const uint32_t *states, size_t words) {
    NSData *was = g_rows;
    const uint32_t was_top = g_top;
    g_rows = [NSData dataWithBytes:rows length:len];
    g_top = top;
    int32_t rc = zmb_menu_set_states(states, words) ? ZH_STOPPED : put_menu_bar();
    if (rc) { g_rows = was; g_top = was_top; }
    return rc;
}

static void let_go(uint32_t win) {
    mac_win *w = &g_wins[win];
    if (w->id) {
        uint64_t native = zmb_win_native_window(w->id);
        if (native) zh_apple_pick_window_closing((void *)(uintptr_t)native);
        zmb_win_destroy(w->id);
    }
    zui_macos_host_destroy(w->queue);
    *w = (mac_win){ 0 };
    if (g_heard == win) g_heard = 0;
}

// What all windows and the tray share: it comes with the first and goes with the last.
static bool begin(void) {
    if (g_running) return true;
    g_reason = 0;
    g_signaled = false;
    if (zmb_loop_pump_begin_deferred((uint64_t)(uintptr_t)g_wins, 0, 0, 0, (uint64_t)(uintptr_t)on_trigger, 1, 0)) return false;
    g_guarded = zmb_guard_start(STALL_SAID_MS, 1) == 0;
    zmb_app_delegate_install();
    g_asks = false;
    g_rows = nil;
    g_top = 0;
    put_menu_bar();
    g_watching = [NSMutableArray new];
    NSNotificationCenter *own = NSNotificationCenter.defaultCenter;
    watch(own, NSApplicationDidBecomeActiveNotification, ^{ life(ZH_LIFE_ACTIVE); zh_apple_permission_look(); });
    watch(own, NSApplicationDidResignActiveNotification, ^{ life(ZH_LIFE_INACTIVE); });
    watch(own, NSApplicationDidHideNotification, ^{ life(ZH_LIFE_BACKGROUND); });
    watch(own, NSApplicationDidUnhideNotification, ^{ life(ZH_LIFE_FOREGROUND); });
    watch(NSWorkspace.sharedWorkspace.notificationCenter, NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification, ^{ put_screens(); });
    watch(NSDistributedNotificationCenter.defaultCenter, @"AppleInterfaceThemeChangedNotification", ^{ dispatch_async(dispatch_get_main_queue(), ^{ put_screens(); }); });
    return g_running = true;
}

static void end(void) {
    if (g_open || g_tray) return;
    g_running = false;
    for (NSArray *w in g_watching) [w[0] removeObserver:w[1]];
    g_watching = nil;
    // The app ends, so a logout may go on.
    if (zmb_app_termination_pending()) zmb_app_reply_terminate(1);
    zmb_app_delegate_uninstall();
    if (g_guarded) zmb_guard_stop();
    uint32_t a, b, c, d;
    zmb_loop_pump_end(&a, &b, &c, &d);
}

// The app is in the Dock from its first window on, and stays there: a click on it brings a window back. With only a tray it is not.
static void be_an_app(NSApplicationActivationPolicy least) {
    if (!g_running) {
        zmb_promote_foreground();
        zmb_register_launch_defaults();
        [NSApplication sharedApplication];
    }
    NSApplicationActivationPolicy now = NSApp.activationPolicy;
    if (now != least && now != NSApplicationActivationPolicyRegular) [NSApp setActivationPolicy:least];
}

static int32_t mac_open(uint32_t win, const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device) {
    const bool panel = (flags & ZH_OPEN_PANEL) != 0u;
    const bool titlebar = !panel && (flags & ZH_OPEN_TITLEBAR) != 0u;
    be_an_app(panel ? NSApplicationActivationPolicyAccessory : NSApplicationActivationPolicyRegular);
    mac_win *at = &g_wins[win];
    *at = (mac_win){ .queue = zui_macos_host_create(), .cursor = -1, .panel = panel, .titlebar = titlebar };
    if (!at->queue) return ZH_UNAVAILABLE;
    if (!panel) zui_macos_host_take_drops(at->queue, 3u);
    const uint32_t bar_h = (flags >> ZH_OPEN_TITLEBAR_HEIGHT_SHIFT) & 0xFFu;
    const uint32_t tb_flags = titlebar ? (1u | (bar_h << 16)) : 0u;
    void *layer = NULL;
    int32_t rc = zmb_win_open_plain(title, w, h, bg_rgb, flags & ZH_OPEN_CAPTURE, panel, tb_flags, (void *)(uintptr_t)zui_macos_host_ptr(at->queue), gpu_device, &at->id, &layer);
    if (rc) at->id = 0;
    else if (!begin()) rc = ZH_UNAVAILABLE;
    if (rc) { let_go(win); return rc; }
    g_open++;
    if (!panel && flags & ZH_OPEN_ASKS && !g_asks) { g_asks = true; put_menu_bar(); }
    zui_macos_host_set_menu_first(at->queue, NSApp.mainMenu == g_bar);
    // What has nothing to copy or to undo does nothing with it, as with the key.
    zui_macos_host_set_edits(at->queue, UINT32_MAX);
    put_screen(win);
    zh_put_surface(win, layer, ZH_SURFACE_METAL);
    return ZH_OK;
}

static void mac_show(uint32_t win) { zmb_win_show(g_wins[win].id); }

// A panel does not take the place of the app in front.
static void mac_front(uint32_t win) { if (g_wins[win].panel) zmb_win_show(g_wins[win].id); else zmb_win_focus(g_wins[win].id); }
static void mac_title(uint32_t win, const char *title) { zmb_win_set_title(g_wins[win].id, title); }
static uint32_t mac_window_drag(uint32_t win) { return zmb_win_drag_start(g_wins[win].id); }
static uint64_t mac_native(uint32_t win) { return g_wins[win].id; }
static uint32_t mac_stand(uint32_t win, float place[4]) { return zmb_win_stand(g_wins[win].id, place); }

static void mac_place(uint32_t win, const float place[4]) {
    zmb_win_set_place(g_wins[win].id, place);
    put_screen(win);
}

static void mac_close(uint32_t win) {
    g_open--;
    end();
    let_go(win);
}

static int32_t tray_open(void) {
    be_an_app(NSApplicationActivationPolicyAccessory);
    if (!begin()) return ZH_UNAVAILABLE;
    uint64_t number;
    int32_t rc = zmb_tray_create(NULL, 0, NULL, 0, NULL, 0, &g_tray, &number);
    if (rc) { g_tray = 0; end(); }
    return rc;
}

static void tray_close(void) {
    zmb_tray_close(g_tray);
    g_tray = 0;
    end();
}

static int32_t tray_icon(const uint8_t *png, size_t len, int mask) { return zmb_tray_icon(g_tray, png, len, mask != 0); }

static void tray_text(const uint8_t *beside, size_t beside_len, const uint8_t *tip, size_t tip_len) {
    zmb_tray_text(g_tray, beside, beside_len, 0);
    zmb_tray_text(g_tray, tip, tip_len, 1);
}

static int32_t tray_menu(const uint8_t *rows, size_t len, uint32_t top, int clicks) {
    zmb_tray_set_manual_click(g_tray, clicks);
    return zmb_tray_set_menu(g_tray, rows, len, top);
}

static int32_t tray_place(float f[8]) {
    uint32_t dark, seen = 0;
    if (zmb_tray_info(g_tray, f, 4, &dark, &seen) || !seen) return 0;
    const CGFloat top = NSMaxY(NSScreen.screens.firstObject.frame);
    const NSPoint middle = NSMakePoint(f[0] + f[2] / 2, top - f[1] - f[3] / 2);
    for (NSScreen *screen in NSScreen.screens) {
        if (!NSPointInRect(middle, screen.frame)) continue;
        const NSRect room = screen.visibleFrame;
        f[4] = NSMinX(room); f[5] = top - NSMaxY(room); f[6] = NSWidth(room); f[7] = NSHeight(room);
        return 1;
    }
    return 0;
}

static void hear_tray(void) {
    enum { LEFT = 1, RIGHT = 2, DOUBLE = 4, PICKED = 5 };
    uint32_t u[4];
    uint64_t number;
    float place[4];
    while (g_tray && zmb_tray_poll_event(u, 4, &number, place, 4)) {
        // The second click of a double one is a click too.
        if (u[0] == LEFT || u[0] == DOUBLE) zh_push(0, ZH_EV_TRAY, (uint32_t[]){ ZH_TRAY_CLICK, 0 }, 2, NULL, 0, 0, NULL, 0);
        if (u[0] == RIGHT) zmb_tray_popup_owned(g_tray, 0);
        if (u[0] == PICKED) zh_push(0, ZH_EV_TRAY, (uint32_t[]){ ZH_TRAY_ITEM, u[1] }, 2, NULL, 0, 0, NULL, 0);
    }
}

static int32_t mac_wait(uint32_t timeout_ms) {
    if (!g_running) return ZH_STOPPED;
    uint32_t events, woke;
    if (zmb_loop_pump_step(timeout_ms, &events, &woke)) return ZH_STOPPED;
    hear_delegate();
    hear_tray();
    uint32_t reason = g_reason;
    g_reason = 0;
    for (uint32_t win = ZH_FIRST; win <= ZH_WINDOWS; win++) {
        const mac_win *w = &g_wins[win];
        if (w->id && !w->ax_on && zui_macos_host_ax_queried(w->queue) != 0) put_screen(win);
    }
    return reason == 1u || reason == 2u ? ZH_STOPPED : ZH_OK;  // asked to stop, or a second signal
}

static int32_t mac_poll(uint32_t *win, uint32_t *u, float *f, uint64_t *ts_ns, uint8_t *chars, uint32_t *chars_len) {
    uint32_t first = 0;
    uint64_t place = 0, at = 0;
    for (uint32_t i = ZH_FIRST; i <= ZH_WINDOWS; i++) {
        if (zui_macos_host_waits(g_wins[i].queue, &at) && (!first || at < place)) { place = at; first = i; }
    }
    if (!first) return ZH_EV_NONE;
    *win = g_heard = first;
    int32_t kind = zui_macos_host_poll(g_wins[first].queue, u, 8, f, 4, ts_ns, chars, 16, chars_len);
    if (kind == ZUI_EV_RESIZE) {
        put_screen(first);
        return ZH_EV_WAKE;
    }
    // Seen again after it was covered: what is on the layer may be old. Fullscreen changes titlebar caption insets.
    if (kind == ZUI_EV_STATE) {
        if (g_wins[first].titlebar) put_screen(first);
        return u[0] & 1u ? ZH_EV_FRAME : ZH_EV_WAKE;
    }
    return kind;
}

static int32_t mac_text(uint8_t *out, size_t cap, uint32_t *len) { return zui_macos_host_event_text(g_wins[g_heard].queue, out, cap, len); }
static void mac_frames(uint32_t win, int on) { zmb_win_set_paused(g_wins[win].id, !on); }
static void mac_cursor(uint32_t win, int kind) {
    mac_win *w = &g_wins[win];
    if (kind == w->cursor) return;
    w->cursor = kind;
    zmb_win_set_cursor(w->id, kind);
}

static void mac_editor(uint32_t win, const zh_editor *e) {
    uint64_t queue = g_wins[win].queue;
    zui_macos_host_set_text_active(queue, e->active ? 1 : 0);
    if (e->active) zui_macos_host_set_caret(queue, e->caret[0], e->caret[1], e->caret[2], e->caret[3]);
}

static void mac_ax(uint32_t win, const uint8_t *packed, size_t len, const uint32_t *dropped, size_t dropped_count, int layout_changed, uint32_t focus_index, uint32_t focus_generation) {
    zui_macos_host_set_ax_tree(g_wins[win].queue, packed, len, dropped, dropped_count);
    zmb_win_ax_changed(g_wins[win].id, layout_changed, focus_index, focus_generation);
}

static void mac_wake(void) { zl_wake(); }

static void watch_stop(uint32_t slot) {
    zmb_loop_watch_cancel_begin(slot);
    // The descriptor may be closed after this.
    zmb_loop_watch_cancel_wait(1ull << slot);
}

static int32_t watch_start(uint32_t slot, uint32_t what, int32_t of) {
    if (!g_running) return ZH_UNAVAILABLE;
    int32_t rc = what == ZH_WATCH_EXIT ? zmb_loop_watch_proc(slot, of) : zmb_loop_watch_fd(slot, of, 0u);
    return rc ? ZH_STOPPED : zmb_loop_watch_arm(slot);
}

static uint64_t watch_told(void) {
    uint64_t told = zmb_loop_watch_ready_mask();
    for (uint32_t slot = 0; slot < ZH_WATCHES; slot++) if (told >> slot & 1u) zmb_loop_watch_take(slot);
    return told;
}

static void mac_register_once(void) {
    static const zh_tray tray = { .open = tray_open, .close = tray_close, .icon = tray_icon, .text = tray_text, .menu = tray_menu, .place = tray_place };
    static const zh_watcher watcher = { .start = watch_start, .stop = watch_stop, .told = watch_told };
    static zh_system s = {
        .open = mac_open, .show = mac_show, .close = mac_close, .front = mac_front, .title = mac_title, .window_drag = mac_window_drag, .stand = mac_stand,
        .place = mac_place, .displays = zmb_displays_room, .native = mac_native, .wait = mac_wait, .stay = mac_stay, .poll = mac_poll, .text = mac_text, .frames = mac_frames,
        .editor = mac_editor, .cursor = mac_cursor, .ax = mac_ax, .ask = zh_apple_ask, .info = zh_apple_info, .wake = mac_wake, .tray = &tray, .menu_bar = mac_menu_bar, .watcher = &watcher,
        .window_native = zmb_win_native_window,
    };
    @autoreleasepool {
        s.uses = zh_apple_uses();
        s.caps = zh_apple_caps();
        if ([NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleURLTypes"]) s.caps |= ZH_CAN_LINKS;
    }
    zh_register(&s);
}

void zh_host_auto_register(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{ mac_register_once(); });
}
