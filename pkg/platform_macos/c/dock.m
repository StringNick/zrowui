// Dock badge label and attention bounce. ARC; main thread only. No bundle, signing or entitlement is needed for either.
#import <AppKit/AppKit.h>
#include "dock_internal.h"

#ifdef ZR_TEST_HOOKS
// A recording fake: the host test never touches the real Dock tile.
static BOOL fake_on;
static char fake_label[65];
static uint32_t fake_next = 1, fake_bounces, fake_last_kind, fake_cancelled, fake_active;
void zs_dock_test_fake(BOOL on, BOOL app_active) {
    fake_on = on; fake_active = app_active;
    fake_label[0] = 0; fake_next = 1; fake_bounces = fake_last_kind = fake_cancelled = 0;
}
const char *zs_dock_test_label(void) { return fake_label; }
uint32_t zs_dock_test_bounces(uint32_t *last_kind, uint32_t *cancelled) {
    if (last_kind) *last_kind = fake_last_kind;
    if (cancelled) *cancelled = fake_cancelled;
    return fake_bounces;
}
#endif

int zs_dock_set_badge(zs_span label) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (label.len > ZROWUI_DOCK_MAX_BADGE_BYTES || !zs_span_valid(label) || (label.len && memchr(label.ptr, 0, label.len))) return ZS_INVALID;
    @autoreleasepool {
        NSString *text = zs_string(label);
        if (!text) return ZS_INVALID;
#ifdef ZR_TEST_HOOKS
        if (fake_on) { memcpy(fake_label, label.ptr, label.len); fake_label[label.len] = 0; return ZS_OK; }
#endif
        if (!NSApp) return ZS_UNAVAILABLE;
        @try { NSApp.dockTile.badgeLabel = text.length ? text : nil; }
        @catch (NSException *exception) { (void)exception; return ZS_FAILED; }
        return ZS_OK;
    }
}

int zs_dock_bounce(uint32_t kind, uint32_t *token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (kind > 1 || !token) return ZS_INVALID;
    @autoreleasepool {
#ifdef ZR_TEST_HOOKS
        if (fake_on) {
            *token = 0;
            if (fake_active) return ZS_OK;
            fake_bounces++; fake_last_kind = kind; *token = fake_next++;
            return ZS_OK;
        }
#endif
        if (!NSApp) return ZS_UNAVAILABLE;
        @try {
            const NSInteger request = [NSApp requestUserAttention:kind == 1 ? NSCriticalRequest : NSInformationalRequest];
            *token = request > 0 && request <= (NSInteger)UINT32_MAX ? (uint32_t)request : 0;
        } @catch (NSException *exception) { (void)exception; return ZS_FAILED; }
        return ZS_OK;
    }
}

int zs_dock_cancel_bounce(uint32_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!token) return ZS_INVALID;
    @autoreleasepool {
#ifdef ZR_TEST_HOOKS
        if (fake_on) { fake_cancelled = token; return ZS_OK; }
#endif
        if (!NSApp) return ZS_UNAVAILABLE;
        @try { [NSApp cancelUserAttentionRequest:(NSInteger)token]; }
        @catch (NSException *exception) { (void)exception; return ZS_FAILED; }
        return ZS_OK;
    }
}

#ifdef ZR_TEST_HOOKS
#include "ui_snapshot.h"
// TEST ONLY, main thread. The REAL Dock tile badge label (what NSApp.dockTile shows), also when the fake recorder is off.
int zs_dock_test_snapshot(zs_ui_snapshot *out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out || !NSApp) return ZS_INVALID;
    memset(out, 0, sizeof *out);
    out->kind = ZS_UI_DOCK;
    out->present = 1;
    const char *u = NSApp.dockTile.badgeLabel.UTF8String ?: "";
    size_t n = strlen(u);
    if (n > sizeof out->badge) n = sizeof out->badge;
    memcpy(out->badge, u, n);
    out->badge_len = (uint32_t)n;
    return ZS_OK;
}
#endif
