// a11y-announcements (docs/CONTRACT.md "Live regions"): the screen-reader announcement of a window (window.h `zw_ax_announce`). Main thread only.
#import <AppKit/AppKit.h>
#include <pthread.h>
#include <stdatomic.h>
#include "window.h"

static _Atomic uint32_t announce_posts; // AnnouncementRequested notifications posted (test hooks read it)

// Posted on the NSWindow (an element of this app), the documented carrier of AnnouncementRequested; the priority key makes VoiceOver interrupt speech
// for an assertive one. Id 0: the window the user is in (key, else main).
int zw_ax_announce(zw_id id, const char *text, uint32_t len, int assertive) {
    if (!pthread_main_np()) return ZW_FAILED;
    @autoreleasepool {
        NSWindow *target = id ? (__bridge NSWindow *)zw_native_window(id) : (NSApp.keyWindow ?: NSApp.mainWindow);
        if (!target) return ZW_STALE;
        NSString *s = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding];
        if (!s) return ZW_FAILED;
        NSDictionary *info = @{
            NSAccessibilityAnnouncementKey : s,
            NSAccessibilityPriorityKey : @(assertive ? NSAccessibilityPriorityHigh : NSAccessibilityPriorityMedium),
        };
        atomic_fetch_add(&announce_posts, 1);
        NSAccessibilityPostNotificationWithUserInfo(target, NSAccessibilityAnnouncementRequestedNotification, info);
        return ZW_OK;
    }
}

#ifdef ZR_TEST_HOOKS
// The AnnouncementRequested notifications `zw_ax_announce` posted so far, in this process (the id is not used: one counter).
uint32_t zw_ax_announce_posts(zw_id id) {
    (void)id;
    return atomic_load(&announce_posts);
}
#endif
