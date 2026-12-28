// Main-thread prewarm (docs/decisions/blisk-single-image.md, section 2 item 6). Objective-C with ARC; MAIN THREAD ONLY.
// Each step does once, ahead of time, the first-use work AppKit and the system frameworks otherwise do inside the first
// zrowui_context_create, zrowui_loop_run and window open: class and framework initialisation, asset catalogues, the Metal driver, the
// system font and the keyboard input sources. A step creates nothing the library keeps: what it warms is process-wide state of the
// frameworks, so the loop and the window need no "already done" check and a run without prewarm behaves the same.
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Metal/Metal.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>

#include "prewarm.h"

static uint32_t next_step; // main thread only

// The process's first NSApplication and its activation policy (shared with zl_run, which sets it only if no step did), then one appearance
// read: the first one loads AppKit's appearance and colour catalogues, which zrowui_context_create's sample otherwise pays.
static void step_app(void) {
    zl_app_init();
    NSAppearance *appearance = NSApp.effectiveAppearance;
    (void)[appearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    (void)[[NSColor controlAccentColor] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    (void)NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

// The Metal driver and the system font, off the main thread: they need no AppKit. The default device is a process-wide object Metal keeps; the
// font and the line are dropped, the caches they filled stay.
static void step_background(void) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool {
            id<MTLDevice> device = MTLCreateSystemDefaultDevice();
            (void)device;
        }
    });
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool {
            CTFontRef font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 13.0, NULL);
            if (!font) return;
            NSDictionary *attrs = @{(__bridge id)kCTFontAttributeName : (__bridge id)font};
            NSAttributedString *s = [[NSAttributedString alloc] initWithString:@"Ag" attributes:attrs];
            CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)s);
            if (line) CFRelease(line);
            CFRelease(font);
        }
    });
}

// A titled window that is never shown (deferred: no window-server window) and released at once: the first window's theme frame, title bar
// and class set-up.
static void step_window(void) {
    NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 64, 64) styleMask:mask backing:NSBackingStoreBuffered defer:YES];
    w.releasedWhenClosed = NO;
    NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 64, 64)];
    v.wantsLayer = YES;
    w.contentView = v;
    w = nil;
}

// The keyboard input sources the text input system reads when the first window becomes key, and the menu classes the menu bar uses.
// HIToolbox (where TIS lives) is loaded by AppKit; it is looked up rather than linked, because linking it means linking the Carbon umbrella,
// whose other frameworks dyld would then load at every start.
static void step_input(void) {
    CFTypeRef (*copy_source)(void) = (CFTypeRef (*)(void))dlsym(RTLD_DEFAULT, "TISCopyCurrentKeyboardInputSource");
    CFTypeRef src = copy_source ? copy_source() : NULL;
    if (src) CFRelease(src);
    NSMenu *m = [[NSMenu alloc] initWithTitle:@""];
    [m addItemWithTitle:@"" action:NULL keyEquivalent:@""];
    m = nil;
}

static void (*const steps[])(void) = {step_app, step_background, step_window, step_input};
enum { STEP_COUNT = sizeof steps / sizeof steps[0] };

int zp_prewarm_step(uint32_t *remaining) {
    if (!pthread_main_np()) return -1;
    if (next_step == 0) {
        // No window-server session (zl_run refuses with ZL_UNAVAILABLE then): there is no AppKit start to warm, and AppKit must not be touched.
        CFDictionaryRef session = CGSessionCopyCurrentDictionary();
        if (session) CFRelease(session);
        else next_step = STEP_COUNT;
    }
    if (next_step < STEP_COUNT) {
        @autoreleasepool {
            steps[next_step]();
        }
        next_step++;
    }
    *remaining = STEP_COUNT - next_step;
    return 0;
}

#ifdef ZR_TEST_HOOKS
// Tests: the windows AppKit knows (the prewarm window must not stay among them) and the app's activation policy.
int zp_test_app_windows(void) { return (int)NSApp.windows.count; }
int zp_test_activation_policy(void) { return (int)NSApp.activationPolicy; }
#endif
