// System appearance (docs/decisions/appearance.md). Objective-C with ARC; MAIN THREAD ONLY. `zap_read` samples the values;
// `zap_observe` tells ONE owner (the loop's Services) that something may have changed. There is no polling: the callback is driven by
//   - KVO of NSApp.effectiveAppearance (light/dark, including the app's own override),
//   - NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification (increase contrast, reduce transparency, reduce motion),
//   - NSSystemColorsDidChangeNotification (the accent colour).
// A burst of notifications is coalesced into one callback on the next main-queue turn; the callback re-reads, so it never carries stale values.
#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdint.h>

typedef struct zap_state {
    uint32_t dark;                // 1: the app's effective appearance is dark
    uint32_t high_contrast;       // 1: Increase Contrast
    uint32_t reduce_transparency; // 1: Reduce Transparency
    uint32_t reduce_motion;       // 1: Reduce Motion
    uint32_t accent_valid;        // 1: accent_rgb holds the accent colour
    uint32_t accent_rgb;          // 0xRRGGBB, sRGB
    uint32_t color_mask;
    uint32_t colors[21];          // zrowui_appearance: app, light window, dark window
} zap_state;

typedef void (*zap_callback)(void *user);

int zap_read(zap_state *out);
int zap_observe(zap_callback cb, void *user);
void zap_unobserve(void *user);
int zap_observed(void);

static zap_callback g_cb;
static void *g_user;
static bool g_scheduled;
@class ZAObserver;
static ZAObserver *g_observer;

static bool on_main(void) { return pthread_main_np() != 0; }

static uint32_t channel(CGFloat v) {
    long n = lround(v * 255.0);
    return (uint32_t)(n < 0 ? 0 : (n > 255 ? 255 : n));
}

static void read_palette(zap_state *out, NSAppearance *appearance, unsigned offset) {
    [appearance performAsCurrentDrawingAppearance:^{
        NSColor *colors[] = { NSColor.labelColor, NSColor.secondaryLabelColor, NSColor.windowBackgroundColor,
                              NSColor.separatorColor, NSColor.controlBackgroundColor, NSColor.linkColor, NSColor.controlAccentColor };
        for (unsigned i = 0; i < sizeof(colors) / sizeof(colors[0]); i++) {
            NSColor *rgb = [colors[i] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            if (!rgb) continue;
            out->color_mask |= 1u << (offset + i);
            out->colors[offset + i] = (channel(rgb.redComponent) << 24) | (channel(rgb.greenComponent) << 16) |
                                      (channel(rgb.blueComponent) << 8) | channel(rgb.alphaComponent);
        }
    }];
}

int zap_read(zap_state *out) {
    if (!out || !on_main()) return -1;
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSAppearanceName name = [NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
        out->dark = [name isEqualToString:NSAppearanceNameDarkAqua] ? 1 : 0;
        NSWorkspace *ws = NSWorkspace.sharedWorkspace;
        out->high_contrast = ws.accessibilityDisplayShouldIncreaseContrast ? 1 : 0;
        out->reduce_transparency = ws.accessibilityDisplayShouldReduceTransparency ? 1 : 0;
        out->reduce_motion = ws.accessibilityDisplayShouldReduceMotion ? 1 : 0;
        out->color_mask = 0;
        memset(out->colors, 0, sizeof(out->colors));
        read_palette(out, NSApp.effectiveAppearance, 0);
        read_palette(out, [NSAppearance appearanceNamed:NSAppearanceNameAqua], 7);
        read_palette(out, [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua], 14);
        out->accent_valid = (out->color_mask >> 6) & 1;
        out->accent_rgb = out->colors[6] >> 8;
    }
    return 0;
}

static void schedule(void) {
    if (g_scheduled || !g_cb) return;
    g_scheduled = true;
    dispatch_async(dispatch_get_main_queue(), ^{
        g_scheduled = false;
        zap_callback cb = g_cb;
        void *user = g_user;
        if (cb) cb(user);
    });
}

@interface ZAObserver : NSObject
@end
@implementation ZAObserver
- (void)changed:(NSNotification *)n {
    (void)n;
    schedule();
}
- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
    (void)keyPath; (void)object; (void)change; (void)context;
    schedule();
}
@end

int zap_observe(zap_callback cb, void *user) {
    if (!on_main() || !cb) return -1;
    if (g_observer) return -2; // one owner at a time
    [NSApplication sharedApplication];
    g_observer = [ZAObserver new];
    g_cb = cb;
    g_user = user;
    [NSApp addObserver:g_observer forKeyPath:@"effectiveAppearance" options:0 context:NULL];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:g_observer selector:@selector(changed:) name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification object:nil];
    [NSNotificationCenter.defaultCenter addObserver:g_observer selector:@selector(changed:) name:NSSystemColorsDidChangeNotification object:nil];
    return 0;
}

void zap_unobserve(void *user) {
    if (!on_main() || !g_observer || g_user != user) return;
    [NSApp removeObserver:g_observer forKeyPath:@"effectiveAppearance"];
    [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:g_observer];
    [NSNotificationCenter.defaultCenter removeObserver:g_observer];
    g_observer = nil;
    g_cb = NULL;
    g_user = NULL; // a block already queued sees a null callback and does nothing
}

int zap_observed(void) { return g_observer ? 1 : 0; }

// FR-7 OS locale: NSCurrentLocaleDidChangeNotification (System Settings > Language & Region) calls `cb` on the main queue. One owner, kept
// apart from the appearance observer so neither depends on the other.
static id g_locale_token;
static void *g_locale_user;

int zap_locale_observe(zap_callback cb, void *user) {
    if (!on_main() || !cb) return -1;
    if (g_locale_token) return -2;
    g_locale_user = user;
    g_locale_token = [NSNotificationCenter.defaultCenter addObserverForName:NSCurrentLocaleDidChangeNotification
                                                                     object:nil
                                                                      queue:NSOperationQueue.mainQueue
                                                                 usingBlock:^(NSNotification *n) {
                                                                     (void)n;
                                                                     if (g_locale_token && g_locale_user == user) cb(user);
                                                                 }];
    return 0;
}

void zap_locale_unobserve(void *user) {
    if (!on_main() || !g_locale_token || g_locale_user != user) return;
    [NSNotificationCenter.defaultCenter removeObserver:g_locale_token];
    g_locale_token = nil;
    g_locale_user = NULL;
}

void zap_locale_post_test(void) {
    if (!on_main()) return;
    [NSNotificationCenter.defaultCenter postNotificationName:NSCurrentLocaleDidChangeNotification object:nil];
}
