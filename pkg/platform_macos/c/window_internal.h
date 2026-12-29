// Shared Objective-C declarations for ZrWin and ZrView across window.m, window_dragout.m, and window_gestures.m.
#ifndef ZROWUI_WINDOW_INTERNAL_H
#define ZROWUI_WINDOW_INTERNAL_H
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <stdbool.h>
#include "window.h"
#include "ax_node_element.h"
#include "services_internal.h"
#include "composition_host.h"

typedef enum {
    ZR_SECONDARY_IDLE,
    ZR_SECONDARY_OWNER,
    ZR_SECONDARY_DISPLACED,
} ZrSecondaryPress;

typedef struct {
    ZrSecondaryPress control_left;
    ZrSecondaryPress right;
} ZrSecondaryButtons;

#define ZW_DROP_FILES 1u
#define ZW_DROP_IMAGE 2u
#define ZW_DROP_TEXT 4u
#define ZW_DROP_URL 8u
#define ZW_DROP_HTML 16u
#define ZW_DROP_CUSTOM 32u

#define ZW_DROP_MAX_ITEMS 128u
#define ZW_DROP_MAX_BYTES (16u * 1024 * 1024 + 16u - 64u)

#define ZW_DROP_ITEM_FILE 1u
#define ZW_DROP_ITEM_IMAGE 2u
#define ZW_DROP_ITEM_TIFF 3u
#define ZW_DROP_ITEM_TEXT 5u
#define ZW_DROP_ITEM_URL 6u
#define ZW_DROP_ITEM_HTML 7u
#define ZW_DROP_ITEM_CUSTOM 8u
#define ZW_DROP_ITEM_PROMISE 9u

@class ZrView;
@class ZrHelper;
@class ZrLinkElement;

@interface ZrWin : NSObject {
@public
    zw_id id;
    zw_host host;
    bool ready;
    bool live;
    bool hidden;
    bool paused;
    bool probe;
    bool test_input;
    double tick_ts, tick_target, tick_dur;
    __unsafe_unretained NSEvent *scripted_mouse;
    __unsafe_unretained NSEvent *scripted_no_key;
    uint32_t synth_depth;
    uint32_t synth_held;
    uint32_t inspect_batch;
    bool automation;
    NSView *automation_badge;
    bool secure;
    int key_override;
    int32_t (*secure_disable)(void);
    int cursor;
    uint32_t cursor_resets;
    uint32_t discards;
    uint32_t ax_layout_posts, ax_focus_posts;
    uint32_t webview_count;
    NSWindow *window;
    ZrView *view;
    NSVisualEffectView *vibrancy;
    bool panel;
    bool focusable;
    bool transparent;
    bool fade;
    bool inactive;
    bool off_screen;  // tests: never ordered in (zw_test_hear)
    bool shown_once;
    uint32_t initial_state;  // one-shot order-in action for minimized/fullscreen
    bool entering_initial_fullscreen;
    bool exiting_fullscreen;
    uint32_t fade_gen;
    bool fading;
    id outside_local, outside_global;
    uint32_t background_rgb;
    uint32_t appearance;
    bool has_traffic;
    float traffic_x, traffic_y;
    bool drag_gesture;
    NSEvent *last_press;  // the left press the host has not started a drag with
    CADisplayLink *link;
    int tick_keep;
    double tick_enter;
    NSTimer *keep_timer;
    double last_tick;
    double tick_period;      // from the last tick of the display link to the refresh it draws for
    double wake_draw_at;
    CFRunLoopTimerRef latch_timer;
    double latch_cpu_est, latch_ts, latch_target, latch_dur;
    uint64_t latch_gen, last_gpu_ns;
    bool latch_pending;
    ZrHelper *helper;
}
@end

enum { ZR_DISPLAY_REPORT_CAP = 8 };

@interface ZrView : NSView <NSTextInputClient, ZrAxHost, ZrCompositionHost> {
@public
    ZrDisplayReport _displayReports[ZR_DISPLAY_REPORT_CAP];
    ZrDisplaySeqReport _displaySeqReport;
    uint32_t _displayReportSeqs[ZR_DISPLAY_REPORT_CAP];
    CFTimeInterval _displayPublishedAt[ZR_DISPLAY_REPORT_CAP];
    uint32_t _displayReportHead;
    uint32_t _displayReportCount;
    CAMetalLayer *_drawableLayer;
    uint32_t _drop_kinds;
    NSTrackingArea *_track;
    NSTimeInterval _lastMoveTs;
    NSPoint _lastMoveAt;
    NSPoint _selectionMenuAt;
    BOOL _inserted;
    BOOL _cmd_handled;
    BOOL _cmd_unhandled;
    NSMutableDictionary<NSNumber *, ZrNodeElement *> *_axNodes;
    NSMutableDictionary<NSNumber *, ZrNodeElement *> *_axNodesByNode;
    NSArray *_axTop;
    NSArray *_looseLinks;
    BOOL _axObserved;
    NSDictionary<NSString *, NSAccessibilityElement *> *_linkCache;
    __weak ZrWin *_win;
    ZrSecondaryButtons _secondaryButtons[ZW_POINTER_PEN + 1];
    NSMutableDictionary *_touchIds;
}
#ifdef ZR_TEST_HOOKS
- (BOOL)synthText:(uint32_t)kind utf8:(NSData *)data a:(uint32_t)a b:(uint32_t)b c:(uint32_t)c d:(uint32_t)d;
#endif
- (NSArray<NSAccessibilityElement *> *)linkElements;
- (NSRect)screenRectOfViewRect:(zw_rect)r;
- (NSArray<ZrNodeElement *> *)nodeElements;
- (void)bindLinkChildren;
- (ZrNodeElement *)nodeElementForNode:(uint32_t)node generation:(uint32_t)generation;
- (ZrNodeElement *)nodeElementWithId:(uint32_t)element;
- (void)postAxSelectionChanges;
- (void)showSelectionMenu:(NSEvent *)event;
- (BOOL)axAct:(uint32_t)node generation:(uint32_t)generation action:(uint32_t)action;
- (void)axInvalidate;
- (BOOL)pressLink:(uint32_t)node generation:(uint32_t)generation tableGeneration:(uint32_t)table link:(uint32_t)link;
- (BOOL)pressText:(uint32_t)node generation:(uint32_t)generation child:(uint32_t)child childGeneration:(uint32_t)childGeneration revision:(uint32_t)revision stableId:(uint32_t)stableId;
@end

static inline uint32_t zw_modifiers_of(NSEventModifierFlags f) {
    uint32_t m = 0;
    if (f & NSEventModifierFlagShift) m |= 1;
    if (f & NSEventModifierFlagControl) m |= 2;
    if (f & NSEventModifierFlagOption) m |= 4;
    if (f & NSEventModifierFlagCommand) m |= 8;
    return m;
}

static inline uint32_t zw_wheel_phase(NSEventPhase phase) {
    uint32_t bits = 0;
    if (phase & NSEventPhaseBegan) bits |= ZW_WHEEL_BEGAN;
    if (phase & NSEventPhaseStationary) bits |= ZW_WHEEL_STATIONARY;
    if (phase & NSEventPhaseChanged) bits |= ZW_WHEEL_CHANGED;
    if (phase & NSEventPhaseEnded) bits |= ZW_WHEEL_ENDED;
    if (phase & NSEventPhaseCancelled) bits |= ZW_WHEEL_CANCELLED;
    if (phase & NSEventPhaseMayBegin) bits |= ZW_WHEEL_MAY_BEGIN;
    return bits;
}

static inline uint64_t zw_timestamp_ns(NSEvent *e) {
    const double s = e.timestamp * 1e9;
    return (s >= 0 && s < 0x1p64) ? (uint64_t)s : 0;
}

ZrWin *zw_lookup_win(zw_id id);
void zw_drop_register_view(ZrView *view, const char *const *custom_types, uint32_t custom_count);
int zw_drop_set_custom_types(zw_id id, const char *const *custom_types, uint32_t custom_count);
void zw_drop_remove_dir(const char *dir_utf8, uint32_t dir_len);
void zw_gestures_setup_view(ZrView *view);
NSView *zw_webview_window_parent(uint64_t wid, NSView **out_parent);

#endif
