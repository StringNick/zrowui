// Shared by the services shims (pasteboard/panels/workspace/menu/app.m) and the host tests; not a public interface.
// Handles of services.h are retained Objective-C objects bridged to opaque pointers: the tests look inside them.
#ifndef ZROWUI_SERVICES_INTERNAL_H
#define ZROWUI_SERVICES_INTERNAL_H
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <pthread.h>
#include <stdbool.h>

#include "services.h"

static inline bool zs_is_main(void) { return pthread_main_np() != 0; }

// UTF-8 span -> NSString. nil for NULL data with a length, or invalid UTF-8. An empty span is @"".
static inline NSString *zs_string(zs_span s) {
    if (s.len == 0) return @"";
    if (!s.ptr) return nil;
    return [[NSString alloc] initWithBytes:s.ptr length:s.len encoding:NSUTF8StringEncoding];
}

static inline bool zs_span_valid(zs_span s) { return s.len == 0 || s.ptr != NULL; }

// pasteboard.m, shared readers (also for file drops). Main thread or any; none touches a pasteboard except zs_pasteboard_image_png.
// A local absolute file URL string -> its path; nil for any other URL (remote host, credentials, query, fragment, relative or NUL path).
ZS_API NSString *zs_file_url_path(NSString *urlString);
// Appends {u32 LE length, UTF-8 bytes} (core/path_list.zig). NO for an empty, over-long or unencodable path.
ZS_API BOOL zs_path_list_append(NSMutableData *out, NSString *path);
// Parses exactly `count` entries of the same list; nil unless every path is valid and nothing trails.
ZS_API NSArray<NSString *> *zs_path_list_parse(const uint8_t *b, size_t len, uint32_t count, uint32_t max_items);
// Image helpers. The cheap main-thread part and the expensive conversion are separate on purpose: nothing below converts on the main
// thread except the two explicitly synchronous ones.
// Main-thread part: the bytes of the best image candidate of an NSPasteboard or NSPasteboardItem (PNG, else TIFF; a PNG that is over the
// cap, CgBI, not a PNG or unreadable falls back to the TIFF) after the byte cap and the header pixel claim (PNG IHDR, TIFF IFD 0, ImageIO
// header; ZS_IMAGE_MAX_PIXELS) were checked. Nothing is decoded. *is_png says whether *data is final or still a TIFF to convert.
// ZS_FORMAT_UNAVAILABLE when there is no usable image, ZS_LIMIT when the (best) candidate is over a cap.
ZS_API int zs_pasteboard_image_source(id src, NSData **data, BOOL *is_png);
// The expensive part: ImageIO decode + PNG encode of the first image. Any thread (no AppKit); ZS_LIMIT when the PNG exceeds ZS_MAX_RESULT_BYTES.
ZS_API int zs_image_png_convert(NSData *data, NSData **png);
// Asynchronous conversion for ObjC callers (file drops): runs zs_image_png_convert on a background queue, then `done` on the main thread in the
// common run loop modes, once, never inline, dropped when services stopped meanwhile. Main only; ZS_UNAVAILABLE when services are not
// started, ZS_LIMIT at ZS_IMAGE_MAX_INFLIGHT. Same lifetime rules as zs_image_png_begin (services.h).
ZS_API int zs_image_png_async(NSData *data, BOOL is_png, void (^done)(int status, NSData *png));
// SYNCHRONOUS (converts on the calling thread; kept for tests and callers off the hot main path): check + convert of bytes in hand
// (`is_png`: claimed to be PNG, verified) / of a pasteboard or item. Do not use these for the clipboard service or drops.
ZS_API int zs_pasteboard_image_png(id src, NSData **png);
ZS_API int zs_image_png_from_data(NSData *data, BOOL is_png, NSData **png);
#ifdef ZR_TEST_HOOKS
// Test-only: lowers the PNG result cap of zs_image_png_convert (0 restores ZS_MAX_RESULT_BYTES); replaces a board with one w x h RGBA TIFF.
ZS_API void zs_image_test_result_cap(uint32_t cap);
ZS_API int zs_pb_test_put_tiff(zs_pb *pb, uint32_t w, uint32_t h);
// TEST ONLY. Pasteboard calls by thread since the last reset (main thread; any other thread is the queue), and a stall seam: while on, every
// queued job blocks before touching the board until zs_pb_test_release.
ZS_API void zs_pb_test_counts(uint32_t *main_calls, uint32_t *queue_calls, int reset);
ZS_API void zs_pb_test_stall(int on);
ZS_API void zs_pb_test_release(void);
// TEST ONLY. Main. How many items of the board carry type `uti` (a ZS_PB_WRITE_CONCEALED write marks every item).
ZS_API int zs_pb_test_item_count_with_type(zs_pb *pb, zs_span uti);
#endif

@interface ZSPasteboard : NSObject
@property(nonatomic, strong) NSPasteboard *board;
@property(nonatomic) BOOL unique;  // closing releases the board globally
@end

@interface ZSPanel : NSObject
@property(nonatomic, strong) NSSavePanel *panel;  // NSOpenPanel for ZS_PANEL_OPEN
@property(nonatomic) uint32_t kind, flags;
@property(nonatomic, strong) NSWindow *parent;  // the sheet's parent while it shows
@property(nonatomic) uint64_t token, generation;
@property(nonatomic) BOOL begun, finished;
// A10: what the panel asks, as the request gave it (for zs_modals_json), and when and for whom it began.
@property(nonatomic, copy) NSString *titleText, *messageText, *promptText, *defaultName, *defaultDir;
@property(nonatomic, copy) NSArray<NSString *> *typeSpecs;   // as given: ".ext", a UTI or "*"
@property(nonatomic, copy) NSArray<UTType *> *types;         // resolved; nil = every type
@property(nonatomic) uint64_t beganNs;                       // CLOCK_UPTIME_RAW at zs_panel_begin
@property(nonatomic) uint32_t ownerIndex, ownerGeneration;   // zs_modal_set_owner; 0, 0 = none
@property(nonatomic) BOOL hidden, sheet;                     // begun in hidden mode; shown (or would be) as a sheet of its window
@end

@interface ZSAlert : NSObject
@property(nonatomic, strong) NSAlert *alert;
@property(nonatomic, strong) NSWindow *parent;
@property(nonatomic) uint64_t token, generation;
@property(nonatomic) uint32_t count, defaultButton, cancelButton;
@property(nonatomic) BOOL finished, hidden;
@property(nonatomic) zs_alert_done done;
@property(nonatomic) void *user;
// A10: what the alert shows (for zs_modals_json), and when and for whom it began.
@property(nonatomic) uint32_t style;
@property(nonatomic, copy) NSString *messageText, *informativeText;
@property(nonatomic, copy) NSArray<NSString *> *labels;
@property(nonatomic) uint64_t beganNs;
@property(nonatomic) uint32_t ownerIndex, ownerGeneration;
@end
// Main, borrowed until completion; host tests retain it to inject late/repeated responses.
ZS_API ZSAlert *zs_alert_for_token(uint64_t token);
ZS_API void zs_alert_response(ZSAlert *h, NSModalResponse response);

@interface ZSMenu : NSObject
@property(nonatomic, strong) NSMenu *menu;
@property(nonatomic) BOOL isStatic;  // last zs_menu_update was a ZS_SPEC_STATIC one
@end

@interface ZSAccess : NSObject
@property(nonatomic, strong) NSURL *url;
@property(nonatomic) BOOL started;
@end

// menu.m, used by panels/app: the shared action target (also the delegate-side validator).
@interface ZSMenuTarget : NSObject <NSMenuItemValidation>
+ (ZSMenuTarget *)shared;
- (void)menuItemClicked:(NSMenuItem *)item;
@end

// The app delegate, so tests can call its methods directly.
@interface ZSAppDelegate : NSObject <NSApplicationDelegate>
@end
ZS_API ZSAppDelegate *zs_app_delegate_for_test(void);
#ifdef ZR_TEST_HOOKS
// Test-only metadata fixture; nil restores the real bundle. Only changes while uninstalled.
ZS_API void zs_app_test_bundle_info(NSDictionary *info);
#endif

// Sink and generation (app.m). generation is 0 while services are not started. A completion captured at generation g is
// delivered only if zs_generation() == g still; delivery goes through zs_sink().
ZS_API uint64_t zs_generation(void);
ZS_API const zs_completions *zs_sink(void);
// Runs `block` on the main thread in the common modes of the main run loop (also while a menu is tracked); from any thread.
static inline void zs_perform_main(void (^block)(void)) {
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, block);
    CFRunLoopWakeUp(CFRunLoopGetMain());
}
// menu.m: classify an activation by its current event (key down = key equivalent), exposed for the tests.
ZS_API uint32_t zs_menu_source_of_event(NSEvent *event, bool popup_active);
// menu.m: effective source for Edit-role fallback (popup CONTEXT wins, then the scoped KEY origin of a targeted
// synthesis, else the current event). Main thread. Hidden; no new ABI.
ZS_API uint32_t zs_menu_effective_source(void);
ZS_API int zs_menu_is_popup(void);
// window.m: the content view of a live window id, or nil when the id is stale, hidden, not ready or viewless.
// Main thread. Hidden; lets the menu forward a scoped Edit role to its originating window without a menu walk.
ZS_API NSView *zw_origin_view(uint64_t wid);

// menu.m: stateless forwarding target for the six standard Edit roles (copy/cut/paste/selectAll/undo/redo).
// It keeps the standard first-responder selectors and forwards them with the original menu item as sender, so the
// field's edit_key_of sees the actual accelerator. Inside an applicable scoped KEY dispatch it uses the origin
// window's content view; otherwise it uses AppKit's ordinary nil-target responder lookup. Stale or unknown origins
// never fall back to another window. Outside the key scope it preserves standard AppKit role behaviour.
@interface ZSEditForwarder : NSObject <NSMenuItemValidation, NSUserInterfaceValidations>
+ (ZSEditForwarder *)shared;
- (void)copy:(id)sender;
- (void)cut:(id)sender;
- (void)paste:(id)sender;
- (void)selectAll:(id)sender;
- (void)undo:(id)sender;
- (void)redo:(id)sender;
@end
// menu.m test seam: the forwarder's effective responder (uses the stub zw_origin_view in the windowless host).
// Hidden; lets host tests prove scoped A/B resolution, 0/stale/unknown no-fallback, and disabled-role gating.
ZS_API id zs_edit_test_effective_responder(SEL action, id sender);

// menu.m, for the open-modal registry of panels.m (A10; main thread). Appends a description of every open popup; sets the owner of
// the popup `token` (false: no such popup); answers it (ZS_OK; ZS_INVALID with *why; ZS_FORMAT_UNAVAILABLE: no open popup has it);
// counts the open popups and gives the token of the last one.
ZS_API void zs_popups_describe(NSMutableArray<NSDictionary *> *out, uint64_t now_ns);
ZS_API BOOL zs_popup_set_owner(uint64_t token, uint32_t index, uint32_t generation);
ZS_API int zs_popup_answer(uint64_t token, uint32_t action, uint32_t value, NSString **why);
ZS_API uint32_t zs_popups_open(uint64_t *last_token);
ZS_API int zs_tray_set_manual_click(zs_tray *tray, int manual);
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
ZS_API int zs_tray_test_hide(int on);
ZS_API int zs_tray_test_click(zs_tray *tray, uint32_t kind);
ZS_API int zs_tray_test_appearance(zs_tray *tray, uint32_t mode);
ZS_API int zs_tray_test_choose_menu(zs_tray *tray, uint32_t command_id);
#endif
// menu.m (inspect v13): a popup the framework itself shows (the window's selection menu). It is queued, tracked, listed by zs_modals_json and
// answered by zs_modal_answer exactly like an app's context menu, and completes once through `done` (status ZS_OK with the chosen item's tag, or
// ZS_CANCELED) instead of the platform sink. `items` are the titles of its items, tagged 1..count. Main thread. ZS_OK, ZS_NOT_MAIN, ZS_INVALID,
// ZS_UNAVAILABLE (the platform services are not running: the caller shows the menu itself).
ZS_API int zs_menu_popup_native(NSView *view, float x, float y, NSArray<NSString *> *items, uint32_t owner_index, uint32_t owner_generation,
                                void (^done)(int32_t status, uint32_t item));
// "i:g" of an owner window node, or NSNull for none.
static inline id zs_owner_json(uint32_t index, uint32_t generation) {
    if (generation == 0) return [NSNull null];
    return [NSString stringWithFormat:@"%u:%u", index, generation];
}

// Completion helper of panels.m reachable by the tests: encodes an NSSavePanel response + URLs and calls done.
ZS_API void zs_panel_finish(ZSPanel *p, NSModalResponse response, NSArray<NSURL *> *urls);

// ---------------------------------------------------------------- OS drag out & promised files (drag_source.m)
enum {
    ZS_DRAG_ITEM_TEXT = 1,
    ZS_DRAG_ITEM_URL = 2,
    ZS_DRAG_ITEM_HTML = 3,
    ZS_DRAG_ITEM_FILES = 4,
    ZS_DRAG_ITEM_IMAGE = 5,
    ZS_DRAG_ITEM_CUSTOM = 6,
    ZS_DRAG_ITEM_PROMISE = 7,
};

typedef struct zs_drag_item {
    uint32_t kind;
    uint32_t promise_id; // ZS_DRAG_ITEM_PROMISE
    uint32_t file_count; // ZS_DRAG_ITEM_FILES
    uint32_t reserved;
    zs_span data;      // text, url, html, path_list, png, custom data, or promise filename
    zs_span extra;     // url title, html fallback text, custom type, or promise UTI/type
} zs_drag_item;

typedef struct zs_drag_callbacks {
    void *user;
    void (*on_started)(void *user, uint32_t node_index, uint32_t node_generation);
    void (*on_ended)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t op, int cancelled);
    uint64_t (*on_promise)(void *user, uint32_t promise_id, uint32_t node_index, uint32_t node_generation, const char *dest_path, uint32_t path_len);
} zs_drag_callbacks;

ZS_API void zs_drag_out_set_callbacks(const zs_drag_callbacks *cb);
ZS_API int zs_drag_out_begin(void *ns_view, void *ns_event, uint32_t node_index, uint32_t node_gen,
                             float x, float y, float w, float h, uint32_t ops_mask,
                             const uint8_t *preview_rgba, uint32_t preview_w, uint32_t preview_h,
                             const zs_drag_item *items, uint32_t item_count);
ZS_API void zs_drag_out_settle_promise(uint64_t ticket, int ok);
ZS_API void zs_drag_out_stop(void);

#ifdef ZR_TEST_HOOKS
typedef struct zs_drag_out_test_snapshot {
    uint32_t active;
    uint32_t item_count;
    uint32_t ops_mask;
    uint32_t ended_count;
    uint32_t last_end_op;
    uint32_t last_cancelled;
    uint32_t settled_promises;
    uint32_t last_promise_ok;
} zs_drag_out_test_snapshot;

ZS_API void zs_drag_out_test_mode(int on);
ZS_API void zs_drag_out_test_snapshot_get(zs_drag_out_test_snapshot *out);
ZS_API int zs_drag_out_test_item_info(uint32_t idx, uint32_t *kind_out, uint32_t *len_out);
ZS_API int zs_drag_out_test_trigger_promise(uint32_t item_idx, const char *dest_dir, uint32_t dir_len,
                                            uint64_t *ticket_out, char *path_out, uint32_t path_cap, uint32_t *path_len_out);
ZS_API int zs_drag_out_test_promise_state(uint64_t ticket, uint32_t *settled_out, uint32_t *ok_out, uint32_t *file_exists_out);
ZS_API int zs_drag_out_test_finish(uint32_t op, int cancelled);
#endif

// ---------------------------------------------------------------- Incoming file promise staging (window_dragout.m)
typedef void (*zw_drop_promise_done)(void *user, uint64_t ticket, uint32_t item_index, const char *path_utf8, uint32_t path_len, int ok);
ZS_API void zw_drop_discard_promises(uint32_t cookie);
ZS_API int zw_drop_begin_promises(uint32_t cookie, uint64_t ticket, const uint32_t *item_indices, uint32_t count,
                                  void *user, zw_drop_promise_done cb, char *dir_out, uint32_t dir_cap, uint32_t *dir_len_out);

// ---------------------------------------------------------------- Screen colour sampler (color_sampler.m, platform v43, service 24)
typedef void (*zs_color_sampler_done)(void *user, uint64_t token, int32_t status, uint32_t picked, float r, float g, float b);
ZS_API int zs_color_sampler_start(uint64_t token, zs_color_sampler_done done, void *user);
ZS_API void zs_color_sampler_cancel(uint64_t token);
ZS_API void zs_color_sampler_stop(void);
#ifdef ZR_TEST_HOOKS
ZS_API void zs_color_sampler_test_mode(int on);
ZS_API int zs_color_sampler_test_complete(uint64_t token, uint32_t picked, float r, float g, float b);
#endif

#endif
