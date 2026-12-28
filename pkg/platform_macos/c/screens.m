// FR-9 screens shim (service 22, core/screens_wire.zig): the displays as AppKit reports them, in AppKit's space (origin bottom left of the
// primary display, y up), and the screen-parameters notification. Mechanism only: services.zig flips, checks and encodes. Main thread only.
#import <AppKit/AppKit.h>
#include <pthread.h>
#include <stdint.h>

// Mirrors screens_wire.Raw (which asserts the same size).
typedef struct zs_screen {
    uint32_t id, wide;
    double x, y, w, h;
    double vx, vy, vw, vh;
    double scale, refresh_hz;
} zs_screen;
_Static_assert(sizeof(zs_screen) == 88, "zs_screen mirrors screens_wire.Raw");

// Writes up to `cap` displays in NSScreen order (index 0 is the primary display, the one with the menu bar) and returns how many there are;
// 0 off the main thread or without a window server.
uint32_t zs_screens_list(zs_screen *out, uint32_t cap) {
    if (!pthread_main_np()) return 0;
    @autoreleasepool {
        NSArray<NSScreen *> *screens = [NSScreen screens];
        const uint32_t count = (uint32_t)screens.count;
        for (uint32_t i = 0; out && i < count && i < cap; i++) {
            NSScreen *s = screens[i];
            NSNumber *number = s.deviceDescription[@"NSScreenNumber"];
            const NSRect f = s.frame;
            const NSRect v = s.visibleFrame;
            out[i] = (zs_screen){
                .id = [number isKindOfClass:NSNumber.class] ? (uint32_t)number.unsignedIntValue : 0,
                .wide = [s canRepresentDisplayGamut:NSDisplayGamutP3] ? 1 : 0,
                .x = f.origin.x, .y = f.origin.y, .w = f.size.width, .h = f.size.height,
                .vx = v.origin.x, .vy = v.origin.y, .vw = v.size.width, .vh = v.size.height,
                .scale = s.backingScaleFactor,
                .refresh_hz = (double)s.maximumFramesPerSecond,
            };
        }
        return count;
    }
}

static id g_observer;
static void (*g_changed)(void *);
static void *g_user;

// Calls `changed(user)` on the posting (main) thread, synchronously, after every NSApplicationDidChangeScreenParametersNotification (a display added, removed,
// rearranged, rescaled; the Dock or the menu bar moved the work area) until zs_screens_unobserve. One observer per process: a second call
// replaces the first. Main thread.
int zs_screens_observe(void (*changed)(void *), void *user) {
    if (!pthread_main_np() || !changed) return -1;
    if (g_observer) [NSNotificationCenter.defaultCenter removeObserver:g_observer];
    g_changed = changed;
    g_user = user;
    g_observer = [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification
                                                                 object:nil
                                                                  queue:nil
                                                             usingBlock:^(NSNotification *note) {
                                                                 (void)note;
                                                                 if (g_changed) g_changed(g_user);
                                                             }];
    return 0;
}

void zs_screens_unobserve(void) {
    if (g_observer) [NSNotificationCenter.defaultCenter removeObserver:g_observer];
    g_observer = nil;
    g_changed = NULL;
    g_user = NULL;
}

// TEST ONLY (the test UI service's `screens_changed`): posts the notification AppKit posts, so the observer above runs as it does for a
// real change. Main thread.
void zs_screens_test_changed(void) {
    [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidChangeScreenParametersNotification object:NSApp];
}
