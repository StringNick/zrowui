// Platform services (P0c): OS-neutral C interface of the pasteboard, file panel, URL opening, menu and application shims.
// Mechanism only. Policy (request slots, ids, statuses on the wire, command routing, quit handshake) is P0d/P0e and lives in
// the core; this header is NOT the zrowui C ABI (include/zrowui.h) and nothing here is exported from the library: every
// function has hidden visibility. docs/decisions/platform-services.md decides what the core does with it; docs/CONTRACT.md
// ("Platform shims") states the thread rules again.
//
// Conventions
//  - THREAD: "main" = the process main thread (the AppKit thread, pthread_main_np() != 0). Every function here is main thread
//    only unless its comment says "any thread". A main-thread function called elsewhere returns ZS_NOT_MAIN and touches nothing.
//  - Strings are UTF-8 (ptr, len), not NUL terminated, validated; bytes the shim keeps are copied before the call returns.
//    Memory a result hands out is either malloc'd (release with zs_free) or valid only inside the callback that receives it.
//  - Completions run on the main thread, exactly once, never inside the call that started them. They carry the caller's opaque
//    64-bit `token` (P0d passes request id + generation), never a pointer: the shim keeps no caller memory. They are delivered
//    through the sink given to zs_services_start. zs_services_stop completes every open panel and popup synchronously with
//    ZS_CANCELED, then clears the sink and bumps the generation: anything that arrives later (an NSWorkspace answer, a
//    queued block) is dropped, never delivered. The sink's `user` is only valid between start and stop.
//  - No callback runs on a thread other than main and none calls into JavaScript: they only queue.
#ifndef ZROWUI_SERVICES_H
#define ZROWUI_SERVICES_H
#include <stddef.h>
#include <stdint.h>
#include "zrowui_consts.h" // the generated platform constants (caps, ops); the one source of every notification/Dock cap

#define ZS_API __attribute__((visibility("hidden")))

typedef struct zs_span {
    const void *ptr;
    uint32_t len;
} zs_span;

// Statuses (negative or zero, the core maps them to wire statuses in P0d).
enum {
    ZS_OK = 0,
    ZS_INVALID = -1,            // malformed argument, unknown enum value, bad UTF-8, scheme not allowed by the list rules
    ZS_NOT_MAIN = -2,           // called off the main thread
    ZS_LIMIT = -3,              // a bound was exceeded (16 MiB result, item count, depth)
    ZS_CHANGED = -4,            // conditional pasteboard write/read lost a race with another writer
    ZS_FORMAT_UNAVAILABLE = -5, // none of the requested representations is on the pasteboard
    ZS_DISALLOWED = -6,         // URL scheme refused (file:, javascript:, or not on the allow-list)
    ZS_CANCELED = -7,           // user, zs_panel_cancel/zs_popup_cancel or zs_services_stop canceled a panel/popup
    ZS_FAILED = -8,             // the platform reported an error
    ZS_UNAVAILABLE = -9,        // not installed/started (no delegate, no sink) or already installed
    ZS_CLEARED = -10,           // pasteboard: the write failed AFTER the board was cleared; the board is now empty
    ZS_SHUTDOWN = -11,          // notifications: services stopped; never a user-denial outcome
    ZS_BUSY = -14,              // zs_image_png_begin / zs_pb_submit: every slot taken (process-wide cap); retry later, nothing was started
    ZS_TIMEOUT = -13,          // zs_pb_drain: the pasteboard queue did not finish in time (a stuck operation); the caller reports teardown failed
    ZS_PENDING = -12,           // zs_pb_read only: the winner is a TIFF; the bytes returned still have to be converted (zs_image_png_begin)
};

#define ZS_MAX_RESULT_BYTES (16u << 20)

// Frees memory returned by this interface (zs_pb_read data, zs_bookmark_access path). Any thread. NULL is fine.
ZS_API void zs_free(void *p);

// ---------------------------------------------------------------- notifications (notifications.m), provisional ABI40 service 9
// Main. Strings are copied, UTF-8/no NUL, title<=256/body<=4096 bytes, validated before OS interaction.
// op 1/2 require empty strings; op3 is immediate, never prompts. No result suppression is permitted by the bridge.
// One authorization request at a time (including an aborted OS request); at most 64 operations, else ZS_LIMIT.
// Permission: 0 notDetermined/1 denied/2 granted; post: 0 accepted/1 denied/2 permissionRequired.
// Errors contain no payload. Completion main, generation checked, exactly once, never inline.
typedef void (*zs_notification_done)(void *user, uint64_t token, int32_t status, uint32_t value);
ZS_API int zs_notifications_begin(uint32_t op, zs_span title, zs_span body, uint64_t token, zs_notification_done done, void *user);
// Extended requests (platform notifications, docs/decisions/platform-services.md "Notifications and Dock"). Caps are the Zig
// `notifications_wire.caps` table, checked here again before any OS interaction. Ops: 1 permission, 2 requestPermission
// (`flags` = ZS_NOTIFY_PERM_* set, 0 = alert), 3 post (legacy), 4 show (id/title required; subtitle/body/thread optional,
// <=4 actions with unique non-reserved ids). show replaces a notification with the same id, registers one category per
// distinct action list (<=32) and always asks for dismiss responses. Permission value 3 is provisional, op 4 outcome as op 3.
enum {
    ZS_NOTIFY_PERM_ALERT = ZROWUI_NOTIFICATIONS_PERM_ALERT, ZS_NOTIFY_PERM_SOUND = ZROWUI_NOTIFICATIONS_PERM_SOUND,
    ZS_NOTIFY_PERM_BADGE = ZROWUI_NOTIFICATIONS_PERM_BADGE, ZS_NOTIFY_SHOW_SOUND = ZROWUI_NOTIFICATIONS_SHOW_SOUND
};
typedef struct zs_notification_action {
    zs_span id, title;
    uint32_t destructive;
} zs_notification_action;
typedef struct zs_notification_request {
    uint32_t op, flags;
    zs_span title, body, subtitle, id, thread;
    uint32_t action_count;
    zs_notification_action actions[ZROWUI_NOTIFICATIONS_CAP_ACTIONS];
} zs_notification_request;
ZS_API int zs_notifications_start(const zs_notification_request *request, uint64_t token, zs_notification_done done, void *user);
// Main, synchronous: removes pending and delivered notifications with these ids (1..32 ids, each 1..128 bytes).
// ZS_UNAVAILABLE without a usable notification center.
ZS_API int zs_notifications_remove(const zs_span *ids, uint32_t count);
// Main. User responses, copied and delivered on the main thread, generation checked, never inline in the OS callback.
// kind: 0 default (clicked), 1 dismiss, 2 action (`action` non-empty). The OS completion handler is always answered.
// Responses go to `zs_completions.notification`, armed by zs_services_start and cleared by zs_services_stop, so a response is
// queued as soon as the delegate exists (any show/permission/remove call installs it), with or without a poller. An empty id or
// action is still delivered, so the core counts it as a loss. zs_notifications_attach installs the delegate without any
// request (ZS_UNAVAILABLE exactly when show would be): a notification activating the app while it was not running is
// delivered by the OS once the delegate exists.
ZS_API int zs_notifications_attach(void);
// Main. 1 when show would reach a notification center (the identity gate zs_notifications_attach applies: a signed .app bundle in a
// console session), else 0. Installs nothing (LX12a: zrowui_platform_info services_live).
ZS_API int zs_notifications_available(void);
// Main. Detaches callback only; cannot recall an OS authorization dialog or an add already issued.
ZS_API void zs_notifications_cancel(uint64_t token);

// ---------------------------------------------------------------- Dock (dock.m), service 16
// Main. Label is UTF-8, <=64 bytes, no NUL; empty clears. Kind 0 informational, 1 critical. `token` is the AppKit request id;
// 0 means no bounce started (the app is active). Cancelling a stale or zero token is a no-op. ZS_UNAVAILABLE without NSApp.
ZS_API int zs_dock_set_badge(zs_span label);
ZS_API int zs_dock_bounce(uint32_t kind, uint32_t *token);
ZS_API int zs_dock_cancel_bounce(uint32_t token);
// Main. Completes live operations ZS_SHUTDOWN, detaches callbacks/delegate; late answers are dropped.
ZS_API void zs_notifications_stop(void);

// ---------------------------------------------------------------- pasteboard (pasteboard.m)
// Representation kinds, in the fixed type order of decision 9: text, html, rtf, png/tiff, file urls, custom.
enum {
    ZS_REP_TEXT = 1,       // UTF-8 text <-> NSPasteboardTypeString
    ZS_REP_HTML = 2,       // UTF-8 html <-> public.html
    ZS_REP_RTF = 3,        // rtf bytes <-> public.rtf
    ZS_REP_IMAGE = 4,      // PNG bytes <-> public.png; a read also accepts public.tiff and converts it to PNG
    ZS_REP_FILE_URLS = 5,  // {u32 count LE}{length-prefixed UTF-8 absolute paths} (core/path_list.zig) <-> one public.file-url item per path
    ZS_REP_CUSTOM = 6,     // raw bytes under a caller UTI string (zs_rep.uti)
};
typedef struct zs_rep {
    uint32_t kind;
    uint32_t reserved;  // must be 0
    zs_span uti;        // ZS_REP_CUSTOM only (printable ASCII, 1..255 bytes, not a type of the other kinds); else empty
    zs_span data;
} zs_rep;
#define ZS_PB_MAX_REPS 32
#define ZS_PB_MAX_FILES 4096
#define ZS_PATH_MAX_BYTES 4096u
// An image is refused (ZS_LIMIT) when its header claims more pixels, before any conversion (a small file can claim a huge picture).
#define ZS_IMAGE_MAX_PIXELS (1ull << 26)

// Background image conversion (pasteboard.m). Bounded: at most ZS_IMAGE_MAX_INFLIGHT conversions run at once process-wide (more: ZS_BUSY,
// retry later). The callback runs on the MAIN thread, exactly once per accepted begin, never before begin returns, with `png` valid only
// inside it (ZS_OK) or NULL/0 (ZS_LIMIT result over ZS_MAX_RESULT_BYTES, ZS_FORMAT_UNAVAILABLE undecodable, ZS_FAILED). It is dropped,
// never called, when zs_services_stop ran in between (the generation changed): the work owns a copy of the bytes and touches no caller
// memory, so the caller's `user` may be gone by then. zs_image_png_drain waits until every accepted conversion has finished and posted
// (call it after zs_services_stop, before unloading or freeing what the callbacks used).
#define ZS_IMAGE_MAX_INFLIGHT 8u
typedef void (*zs_image_done)(void *user, uint64_t token, int32_t status, const uint8_t *png, uint32_t len);
// Main, services started (else ZS_UNAVAILABLE). Copies `bytes` (a TIFF; with is_png != 0 a header-checked PNG that is delivered unchanged).
ZS_API int zs_image_png_begin(const uint8_t *bytes, uint32_t len, uint32_t is_png, uint64_t token, zs_image_done done, void *user);
// Any thread. Blocks until no accepted conversion is running; bounded by the pixel cap (a conversion cannot be cancelled once running).
ZS_API void zs_image_png_drain(void);

typedef struct zs_pb zs_pb;
enum { ZS_PB_GENERAL = 1, ZS_PB_NAMED = 2, ZS_PB_UNIQUE = 3 };
// Main. Opens a pasteboard handle. ZS_PB_GENERAL: the system clipboard (name ignored). ZS_PB_NAMED: a named board.
// ZS_PB_UNIQUE: a fresh private board (tests; name ignored); closing the handle releases it globally.
ZS_API int zs_pb_open(uint32_t kind, zs_span name, zs_pb **out);
// Main. Writes every representation as ONE pasteboard item (file urls: one more item per path) after clearing the board.
// expect_change >= 0: the write happens only if the board's changeCount still equals it, else ZS_CHANGED and the board is
// untouched; < 0: unconditional. The condition is best-effort: another process can write between the check and the clear
// (AppKit has no atomic compare-and-write), and that write is lost without a status. ZS_CLEARED: the platform refused the
// items after the board was cleared (the previous contents are NOT restored; the board is empty, *out_change is set).
// Everything that can be checked is checked before clearing, so ZS_CLEARED is a platform failure, not bad input. Bytes go to the board before the call returns (no lazy providers). *out_change = the new
// changeCount. At most ZS_PB_MAX_REPS reps, ZS_MAX_RESULT_BYTES of data in total, else ZS_LIMIT; ZS_INVALID for none,
// duplicate kinds/UTIs, bad UTF-8 text/html, bad uti.
ZS_API int zs_pb_write(zs_pb *pb, const zs_rep *reps, uint32_t count, int64_t expect_change, int64_t *out_change);
// Main. The first representation of `order` that is on the board wins (`order` uses kind and uti only, data is ignored).
// *out_index = its position in `order`, *out_data malloc'd (zs_free), *out_change = changeCount observed before reading.
// ZS_FORMAT_UNAVAILABLE: none present. ZS_LIMIT: the winner exceeds ZS_MAX_RESULT_BYTES (nothing returned).
// ZS_CHANGED: the board changed while reading.
// ZS_PENDING: the winner is the image kind and only a TIFF (no usable PNG) is on the board. *out_data / *out_len are then the TIFF bytes
// (header checked: byte cap, pixel claim; nothing decoded), NOT a PNG: the caller converts them OFF the main thread with
// zs_image_png_begin and completes its request from the callback. ZS_REP_IMAGE reads never decode on the calling thread. dataForType
// loads the board item's full data first (a promised type is fulfilled by its owner), which is the only main-thread cost left.
ZS_API int zs_pb_read(zs_pb *pb, const zs_rep *order, uint32_t count, uint32_t *out_index, uint8_t **out_data, uint32_t *out_len, int64_t *out_change);
ZS_API int zs_pb_change_count(zs_pb *pb, int64_t *out_change);
// Main. The kinds the board holds, a bit per ZS_REP_* kind (text, image: PNG or TIFF present, file urls: some item carries a file URL), and
// the changeCount observed. A type list only: nothing is read or decoded, so a listed image can still be refused by a read.
ZS_API int zs_pb_types(zs_pb *pb, uint32_t *out_mask, int64_t *out_change);
// The clipboard service's serial pasteboard queue (docs/decisions/platform-services.md "Clipboard queue"). Every service-side read, write,
// type list and changeCount check runs on ONE serial dispatch queue, never on the main thread (the pasteboard daemon can stall for
// seconds). Main, services started (else ZS_UNAVAILABLE; ZS_BUSY beyond ZS_PB_MAX_INFLIGHT queued jobs, ZS_LIMIT for too many reps or too much data, ZS_INVALID for bad arguments).
// The job copies `reps` (kinds, UTIs and data; for READ only kind/uti matter) and retains the board handle, so the caller's memory and a
// later zs_pb_close are independent of the job. `done` runs on the MAIN thread, exactly once per accepted submit, never before submit
// returns, in submit order, and only while the services generation is the one that submitted; otherwise it is dropped (the result is
// freed with the posted block). `r->data` is valid only inside the callback.
// TYPES (W2-1) also lists the board's custom types in `data` ({u32 count}{u32 len, bytes}..., at most 64; empty when none) and sets bit
// ZS_REP_CUSTOM of the mask when one exists. READ_ALL (W2-1) reads every rep of `reps` the board holds under one changeCount: `value` = the
// item count, `data` = the items ({u32 kind, u32 type_len, u32 data_len, u32 0} type data, core/platform_wire.zig ItemRecord); a TIFF-only
// image is converted on the queue.
enum { ZS_PB_OP_READ = 1, ZS_PB_OP_WRITE = 2, ZS_PB_OP_CHANGE_COUNT = 3, ZS_PB_OP_TYPES = 4, ZS_PB_OP_READ_ALL = 5 };
// `write_flags` of a ZS_PB_OP_WRITE (0 for every other op, else ZS_INVALID; unknown bits ZS_INVALID). CONCEALED: the items are a secret;
// every written item also carries the empty nspasteboard.org markers org.nspasteboard.ConcealedType and org.nspasteboard.TransientType,
// which clipboard managers honour by keeping the write out of their history (a custom rep of either name is then ZS_INVALID).
enum { ZS_PB_WRITE_CONCEALED = 1 };
#define ZS_PB_MAX_INFLIGHT 16u
typedef struct zs_pb_result {
    int32_t status;   // ZS_OK, ZS_PENDING (READ: data is a TIFF to convert), ZS_FORMAT_UNAVAILABLE, ZS_LIMIT, ...; READ retries ZS_CHANGED 3 times
    uint32_t index;   // READ: position in `reps` of the winner
    uint32_t value;   // TYPES: kind mask; WRITE: 1 written, 0 the expect_change condition failed (the board is untouched)
    uint32_t len;     // READ: bytes in data
    int64_t change;   // the changeCount observed (READ/TYPES/CHANGE_COUNT) or produced (WRITE)
    const uint8_t *data;
} zs_pb_result;
typedef void (*zs_pb_done)(void *user, uint64_t token, const zs_pb_result *r);
ZS_API int zs_pb_submit(zs_pb *pb, uint32_t op, const zs_rep *reps, uint32_t count, int64_t expect_change, uint32_t write_flags, uint64_t token, zs_pb_done done, void *user);
// Any thread. Waits at most timeout_ms for every accepted job to finish and post. ZS_OK, or ZS_TIMEOUT when a job is stuck (it cannot be
// canceled). Call after zs_services_stop. While a job is outstanding, zs_services_start refuses (ZS_UNAVAILABLE): a new run never overlaps it.
ZS_API int zs_pb_drain(uint32_t timeout_ms);
ZS_API uint32_t zs_pb_outstanding(void);
// Main. Clears the board (conditional, best-effort, like zs_pb_write).
ZS_API int zs_pb_clear(zs_pb *pb, int64_t expect_change, int64_t *out_change);
// Main. The board's name (unique boards: the generated one), copied into buf (NUL terminated); *out_len = needed length.
ZS_API int zs_pb_name(zs_pb *pb, char *buf, uint32_t cap, uint32_t *out_len);
// Main. Quit hook. Writes are eager, so nothing is pending and the data already outlives the process: closing only releases
// a unique board globally. Frees the handle; NULL is fine.
ZS_API void zs_pb_close(zs_pb *pb);

// ---------------------------------------------------------------- alerts (panels.m; separate lifecycle, never ZSPanel)
// Main only. Copies all text before returning; success owns a bounded record until exactly-once completion.
// Styles 0 informative / 1 critical; button indices are source-array indices, UINT32_MAX means no cancel/choice.
// ZS_CHANGED means BUSY here (existing sheet/alert); no queue or app-modal fallback. Hidden mode accepts a NULL parent (a headless
// window node, A10): the caller then checks BUSY per window node.
// callback/user borrowed until completion or services_stop; callback data never reaches JS directly.
typedef void (*zs_alert_done)(void *user, uint64_t token, int32_t status, uint32_t index);
ZS_API int zs_alert_begin(void *parent, uint64_t token, uint32_t style, zs_span message, zs_span informative,
                          const zs_span *labels, uint32_t count, uint32_t default_button, uint32_t cancel_button,
                          zs_alert_done done, void *user);
ZS_API int zs_alert_cancel_token(uint64_t token);
ZS_API void zs_alerts_cancel_all(void);
ZS_API void zs_alerts_window_closing(void *window);
ZS_API int zs_alerts_window_blocked(void *window);
// TEST ONLY callers are gated by service 15; value UINT32_MAX dismisses without choosing. key: 0 Enter, 1 Escape.
ZS_API int zs_alert_test_choose(uint64_t token, uint32_t index);
ZS_API int zs_alert_test_key(uint64_t token, uint32_t key);
ZS_API uint64_t zs_alert_latest_token(void);

// ---------------------------------------------------------------- file panels (panels.m)
enum {
    ZS_PANEL_OPEN = 1,
    ZS_PANEL_SAVE = 2,
};
enum {
    ZS_PANEL_MULTIPLE = 1u << 0,      // open: allow several selections
    ZS_PANEL_FILES = 1u << 1,         // open: files can be chosen
    ZS_PANEL_DIRECTORIES = 1u << 2,   // open: directories can be chosen
    ZS_PANEL_HIDDEN = 1u << 3,        // show hidden files
    ZS_PANEL_CREATE_DIRS = 1u << 4,   // new-folder button
    ZS_PANEL_PACKAGES = 1u << 5,      // packages are browsed as directories
    ZS_PANEL_PERSIST = 1u << 6,       // open panels only: result carries a security-scoped bookmark per path
    ZS_PANEL_ALL = (1u << 7) - 1,
};
typedef struct zs_panel_opts {
    uint32_t kind;       // ZS_PANEL_*
    uint32_t flags;      // ZS_PANEL_* bits; an open panel needs FILES or DIRECTORIES
    zs_span title, message, button;  // optional
    zs_span default_name;  // save: the name field; other kinds ignore it
    zs_span default_dir;   // absolute directory path; a directory that does not exist is ignored
    const zs_span *types;  // each ".ext" (a filename extension) or a UTI such as "public.png"; "*" alone = every type
    uint32_t type_count;   // all must resolve, else ZS_INVALID (never silently widens the filter)
} zs_panel_opts;
#define ZS_PANEL_MAX_TYPES 64
#define ZS_PANEL_MAX_PATHS 4096

typedef struct zs_panel_result {
    int32_t status;               // ZS_OK, ZS_CANCELED, ZS_LIMIT (result larger than the bound), ZS_FAILED
    uint32_t count;               // chosen paths (save: 1)
    const zs_span *paths;         // UTF-8, valid inside the completion only
    const zs_span *bookmarks;     // count entries when ZS_PANEL_PERSIST, else NULL
} zs_panel_result;

typedef struct zs_panel zs_panel;
// Main. Builds and configures the panel; nothing is shown. ZS_INVALID for bad options.
ZS_API int zs_panel_new(const zs_panel_opts *opts, zs_panel **out);
// Main. Needs zs_services_start (ZS_UNAVAILABLE otherwise). Shows it with begin...completionHandler: (never runModal): a sheet of `parent_window` (an NSWindow*, NULL = none) when
// that window is visible, else a free panel. On success ownership of `panel` passes to the shim: the pointer stays valid for
// the test hooks and zs_panel_cancel until the completion ran, and must not be used after it. On any error the caller still
// owns the panel (a second begin on a begun panel is ZS_INVALID and changes nothing). The sink's panel completion runs once,
// also when the panel is canceled.
ZS_API int zs_panel_begin(zs_panel *panel, void *parent_window, uint64_t token);
// Main. Frees a panel that was never begun; NULL is fine.
// ZS_INVALID (and nothing freed) if it was begun: the shim owns it then.
ZS_API int zs_panel_destroy(zs_panel *panel);
// Main. Cancel hook: an open panel finishes with ZS_CANCELED. The completion is delivered by this call itself (guarded by a
// once flag), so it does not depend on a run loop turn; the later AppKit completion is ignored. Ignored for panels not begun.
ZS_API void zs_panel_cancel(zs_panel *panel);
// Main. Cancels every open panel (zs_services_stop does this).
ZS_API void zs_panels_cancel_all(void);
// Main. The begun, unfinished panel that was started with `token`, or NULL. Borrowed: valid until its completion ran. This is how the
// request path finds a panel for zrowui_platform_cancel and the test hooks (the shim keeps no caller memory, only the token).
ZS_API zs_panel *zs_panel_for_token(uint64_t token);
// Main. zs_panel_cancel of that panel; ZS_INVALID if no open panel has the token (already completed).
ZS_API int zs_panel_cancel_token(uint64_t token);
// Main. The window `window` (an NSWindow*) is about to close: every open panel that is a sheet of it finishes ZS_CANCELED (the sheet is
// ended first), so no request waits on a sheet whose parent is gone. Free panels and panels of other windows are untouched.
ZS_API void zs_panels_window_closing(void *window);
// Main, tests: while on, zs_panel_begin registers the panel (done, cancel, stop and completion injection all work) but shows
// nothing. For tests that must not put a window on screen.
ZS_API void zs_panel_test_hidden(int on);
// Main, tests: is the panel (sheet or free) showing right now? Never true in hidden mode.
ZS_API int zs_panel_test_visible(zs_panel *panel);
// Main, GUI tests: programmatic user action on a showing panel. ok != 0: set `name` on a save panel (NULL/empty = keep; observed: a
// sheet's remote panel does not take a name set after it showed, the result keeps the default name), then end it OK (a sheet through its
// parent window's endSheet:, a free panel with ok:); ok == 0: Cancel.
ZS_API int zs_panel_test_action(zs_panel *panel, int ok, zs_span name);
// Main, tests: the token of the panel that was begun last and has not finished, 0 if none (what the test UI service means by "the one started last").
ZS_API uint64_t zs_panel_latest_token(void);
// Main, tests: complete a begun panel with `count` chosen paths (ok != 0) or as canceled, through the same result encoding
// as a real completion (bookmarks included). This is how the out-of-process open panel's answer is injected.
ZS_API int zs_panel_test_complete(zs_panel *panel, int ok, const zs_span *paths, uint32_t count);

// ---- Open native modals (A10, docs/decisions/inspect-modals.md): the panels, alerts and popup menus begun here and not finished.
// Main. Records the window node that asked for the modal with request id `token` (index, generation; 0, 0 = none). The shims keep
// no caller memory otherwise: this is only for describing it. ZS_INVALID when no open modal has the token.
ZS_API int zs_modal_set_owner(uint64_t token, uint32_t index, uint32_t generation);
// Main. Every open modal as one UTF-8 JSON array (sorted keys, oldest first): kind, request id, owner window, presentation, how long
// it has been pending and what it asks (docs/CONTRACT.md "Native modals over the inspector"). *out is malloc'd (zs_free).
ZS_API int zs_modals_json(uint8_t **out, uint32_t *out_len);
enum {
    ZS_MODAL_CHOOSE = 1,  // panels: the person chose `paths` and pressed the default button
    ZS_MODAL_CANCEL = 2,  // panels and menus: Cancel / Escape / a click outside; alerts: the cancel button (Escape)
    ZS_MODAL_BUTTON = 3,  // alerts: the button at source index `value`
    ZS_MODAL_ITEM = 4,    // popup menus: the item with id `value`
};
// Main. Answers the open modal `token` as a person would and ends its AppKit UI: the result reaches the request through the same
// completion as the real button (zs_panel_finish with the chosen URLs, the alert's or popup's finish). Every path is checked against
// the panel's constraints first (exists, absolute and canonical, files/directories, allowed types, multiple; a save panel: one path
// whose parent folder exists and that is not a folder). ZS_OK: answered. ZS_INVALID: refused, nothing changed; `why` (at most
// `why_cap` bytes, NUL-terminated) is "<refusal>: <text>" with a stable refusal keyword (not-open, kind, empty, multiple,
// not-absolute, not-canonical, duplicate, missing, directory-not-allowed, file-not-allowed, type-not-allowed, parent-missing,
// is-directory, button, no-cancel-button, item, too-many). The text names the path when the refusal is about one.
ZS_API int zs_modal_answer(uint64_t token, uint32_t action, uint32_t value, const zs_span *paths, uint32_t count, char *why, uint32_t why_cap);
// Main. The request id of the only open modal (0: none), or UINT64_MAX when more than one is open.
ZS_API uint64_t zs_modal_only_token(void);
// Main, hidden mode: 1 when an alert of window node (index, generation) without an NSWindow is open (BUSY for another).
ZS_API int zs_alerts_owner_busy(uint32_t index, uint32_t generation);

typedef struct zs_access zs_access;
// Main. Resolves security-scoped bookmark bytes (as produced by a panel with ZS_PANEL_PERSIST) and starts access.
// *out_path malloc'd (zs_free). *out_stale nonzero: the bookmark no longer matches the file's current identity (it moved or the
// volume changed) and *out_fresh / *out_fresh_len hold a replacement the caller should store (malloc'd, zs_free; NULL/0 when the
// platform could not create one, stale stays set). *out_fresh is NULL and *out_fresh_len 0 when not stale. Unsandboxed processes
// resolve fine; the matching start/stop pair is still performed so a sandboxed build behaves the same.
// ZS_INVALID: invalid request shape or empty bytes; ZS_LIMIT: over the shim cap. ZS_FAILED: Foundation could not resolve the opaque bytes
// (including malformed, unsupported or missing targets); this does not establish authenticity or deletion.
ZS_API int zs_bookmark_access(zs_span bookmark, zs_access **out, char **out_path, uint32_t *out_path_len, uint32_t *out_stale,
                              uint8_t **out_fresh, uint32_t *out_fresh_len);
// Main. Stops access and frees the handle; NULL is fine, calling it twice on one handle is a caller bug.
ZS_API void zs_access_stop(zs_access *access);
// Main, tests: handles zs_bookmark_access returned that zs_access_stop has not freed yet (process wide). It counts handles, so the
// start/stop balance is observable outside a sandbox too, where startAccessingSecurityScopedResource answers NO.
ZS_API uint32_t zs_access_open_count(void);

// ---------------------------------------------------------------- URL opening (workspace.m)
// Main. Replaces the extra allowed schemes (lower case [a-z][a-z0-9+.-]*, at most 32). "file" and "javascript" are never
// allowed and are refused here with ZS_INVALID. http, https, mailto are always allowed.
ZS_API int zs_url_set_schemes(const zs_span *schemes, uint32_t count);
// Any thread. ZS_OK if `url` parses, is absolute (scheme present), is at most 8192 bytes with no control characters and its
// scheme (case-insensitive) is allowed; ZS_DISALLOWED for a scheme outside the list; ZS_INVALID otherwise.
ZS_API int zs_url_check(zs_span url);
// Main. Needs zs_services_start. Checks, then opens with NSWorkspace asynchronously (or records, see the hook); the sink's url
// completion (ZS_OK or ZS_FAILED) runs later on the main thread, unless zs_services_stop ran meanwhile (then it is dropped).
// A refused url returns its status immediately and no completion follows.
ZS_API int zs_url_open(zs_span url, uint64_t token);
// Main (platform v23). Shows `path` (an absolute UTF-8 path, checked by the core) selected in the Finder: synchronous, ZS_OK or ZS_INVALID for a
// path NSURL refuses. No completion follows (the caller completes the request).
ZS_API int zs_url_reveal(zs_span path);
// Main, tests: while set, zs_url_open calls `record` (synchronously, with the checked URL) instead of opening anything.
// record == NULL clears it.
ZS_API void zs_url_test_recorder(void (*record)(void *user, zs_span url), void *user);

// ---------------------------------------------------------------- menus (menu.m)
// Command state mirror, owned by the core and updated on the main thread only. Sorted by id ascending, ids unique, id 0 unused.
enum { ZS_CMD_ENABLED = 1u << 0, ZS_CMD_CHECKED = 1u << 1 };
typedef struct zs_command_state {
    uint32_t id;
    uint32_t flags;
} zs_command_state;
typedef struct zs_command_table {
    const zs_command_state *entries;
    uint32_t count;
} zs_command_table;
// Main. Points the shim at the table (debug builds assert strictly ascending, nonzero ids; zs_command_table_valid is that check).
ZS_API int zs_command_table_valid(const zs_command_table *table);
// Main. Points the shim at the table. validateMenuItem reads it synchronously (binary search); a command id that is not in it
// is disabled and unchecked. The pointer (and its entries) must stay valid until replaced or NULL; the shim never writes it.
ZS_API void zs_menu_set_state_table(const zs_command_table *table);
// Main. Menu item activation. source: ZS_SRC_BAR (clicked in the bar), ZS_SRC_KEY (a key equivalent: the current event is a key
// down), ZS_SRC_CONTEXT (chosen in a popup). The handler must only queue. Cleared by zs_services_stop.
enum { ZS_SRC_BAR = 0, ZS_SRC_KEY = 1, ZS_SRC_CONTEXT = 2 };
ZS_API void zs_menu_set_handler(void (*on_command)(void *user, uint32_t command_id, uint32_t source), void *user);
// Main. While on (a native text field's marked IME composition), command items validate as disabled, so their key equivalents do not
// fire and a click cannot activate them. Role items stay with the responder chain (a composing field refuses the Edit selectors itself).
ZS_API void zs_menu_set_ime_block(int on);

enum { ZS_MENU_ITEM = 1, ZS_MENU_SEPARATOR = 2, ZS_MENU_SUBMENU = 3 };
// Roles map to standard AppKit first-responder selectors: the item then has
// no target and AppKit validates it along the responder chain. The submenu roles register the menu with NSApp.
//
// Per key profile (LX2, core/key_bindings.zig; zrowui_platform_info reports the profile). The ids and the edit commands (AppKit spelling, the
// selector names below) are the same on every profile; what a role does and its standard accelerator follow the profile. `mac` is what this
// shim does on macOS. `pc` is the meaning a pc platform's menus give the role (on Linux the zrowui-drawn menus of LX9; until they exist the menu
// requests answer UNAVAILABLE there): the Edit roles run the same edit command on the focused field, Mod is Control.
//   UNDO               mac Cmd+Z                     pc Ctrl+Z
//   REDO               mac Cmd+Shift+Z               pc Ctrl+Shift+Z (Ctrl+Y is bound too)
//   CUT / COPY / PASTE mac Cmd+X / Cmd+C / Cmd+V     pc Ctrl+X / Ctrl+C / Ctrl+V (Shift+Delete / Ctrl+Insert / Shift+Insert are bound too)
//   PASTE_AND_MATCH    mac Cmd+Option+Shift+V        pc Ctrl+Shift+V
//   DELETE             mac the selection (no key)    pc the selection (no key)
//   SELECT_ALL         mac Cmd+A                     pc Ctrl+A
//   MINIMIZE / ZOOM    mac miniaturize / zoom        pc minimize / maximize the window (no standard key)
//   CLOSE              mac Cmd+W                     pc Ctrl+W
//   FRONT              mac bring all windows forward pc no equivalent: the item is not shown
//   TOGGLE_FULLSCREEN  mac Ctrl+Cmd+F                pc F11
//   ABOUT              mac the standard about panel  pc the application's about dialog (zrowui-drawn)
//   HIDE / HIDE_OTHERS / UNHIDE  mac the app's hide commands  pc no equivalent: the items are not shown
//   QUIT               mac Cmd+Q, a quit_request     pc Ctrl+Q, a quit_request
//   START/STOP_SPEAKING mac the speech commands      pc no equivalent: the items are not shown
//   SERVICES / WINDOW / HELP  mac NSApp's services, windows and help menus  pc no services menu (not shown); Window and Help are ordinary submenus
enum {
    ZS_ROLE_NONE = 0,
    ZS_ROLE_UNDO = 1,               // undo:
    ZS_ROLE_REDO = 2,               // redo:
    ZS_ROLE_CUT = 3,                // cut:
    ZS_ROLE_COPY = 4,               // copy:
    ZS_ROLE_PASTE = 5,              // paste:
    ZS_ROLE_PASTE_AND_MATCH = 6,    // pasteAsPlainText:
    ZS_ROLE_DELETE = 7,             // delete:
    ZS_ROLE_SELECT_ALL = 8,         // selectAll:
    ZS_ROLE_MINIMIZE = 9,           // performMiniaturize:
    ZS_ROLE_ZOOM = 10,             // performZoom:
    ZS_ROLE_CLOSE = 11,             // performClose:
    ZS_ROLE_FRONT = 12,             // arrangeInFront:
    ZS_ROLE_TOGGLE_FULLSCREEN = 13, // toggleFullScreen:
    ZS_ROLE_ABOUT = 14,             // orderFrontStandardAboutPanel:
    ZS_ROLE_HIDE = 15,              // hide:
    ZS_ROLE_HIDE_OTHERS = 16,       // hideOtherApplications:
    ZS_ROLE_UNHIDE = 17,            // unhideAllApplications:
    ZS_ROLE_QUIT = 18,              // terminate:  (reaches the app delegate: a quit_request, not an exit)
    ZS_ROLE_START_SPEAKING = 19,    // startSpeaking:
    ZS_ROLE_STOP_SPEAKING = 20,     // stopSpeaking:
    ZS_ROLE_SERVICES = 21,          // submenu: NSApp servicesMenu
    ZS_ROLE_WINDOW = 22,            // submenu: NSApp windowsMenu
    ZS_ROLE_HELP = 23,              // submenu: NSApp helpMenu
    ZS_ROLE_LAST = 23,
};
enum {
    ZS_MI_DISABLED = 1u << 0,  // static: command items only (role items are validated by the responder chain)
    ZS_MI_HIDDEN = 1u << 1,
    ZS_MI_CHECKABLE = 1u << 2, // the table's CHECKED flag shows as a check mark (static menus: ZS_MI_CHECKED)
    ZS_MI_CHECKED = 1u << 3,   // static menus only: the check mark shows (with ZS_MI_CHECKABLE); rejected in a table-driven spec
};
enum { ZS_MOD_SHIFT = 1, ZS_MOD_CTRL = 2, ZS_MOD_ALT = 4, ZS_MOD_CMD = 8 };  // same bits as zw_input.modifiers
// Accelerator identity: modifiers plus a UI Events key name as the key normalization produces them ("a", "+", "Enter", "ArrowLeft", "F5",
// " "). Letters are case folded and the key is matched by character, ignoring modifiers (non-US layouts). ZS_MOD_CMD is Command on macOS; an
// accelerator's Mod is the profile's primary modifier (Command on mac, Control on pc), resolved by the runtime before it reaches here.
typedef struct zs_accel {
    uint32_t mods;
    zs_span key;  // empty = no accelerator
} zs_accel;
typedef struct zs_menu_item {
    uint32_t kind;         // ZS_MENU_*
    uint32_t role;         // ZS_ROLE_*
    uint32_t command_id;   // 0 = none; becomes the item's tag
    uint32_t flags;        // ZS_MI_*
    zs_span label;
    zs_accel accel;
    const struct zs_menu_item *children;  // ZS_MENU_SUBMENU
    uint32_t child_count;
} zs_menu_item;
// A static spec (ZS_SPEC_STATIC) describes a menu that is built, shown once and dropped (a context menu): its items do not read
// the command state table. NSMenu.autoenablesItems is off, a command item is enabled unless ZS_MI_DISABLED and shows a check mark
// when ZS_MI_CHECKABLE | ZS_MI_CHECKED; roles are refused (a role item is validated by the responder chain). Activating an item of
// a popup completes the popup (the command handler is NOT called for popups, the popup completion carries the id).
enum { ZS_SPEC_STATIC = 1u << 0 };
typedef struct zs_menu_spec {
    const zs_menu_item *items;
    uint32_t count;
    uint32_t flags;  // ZS_SPEC_*
} zs_menu_spec;
#define ZS_MENU_MAX_ITEMS 1024
#define ZS_MENU_MAX_DEPTH 8

typedef struct zs_menu zs_menu;
// Main. A detached menu (nothing is installed or shown).
ZS_API int zs_menu_new(zs_menu **out);
// Main. Makes the menu match `spec` in place: items whose kind, role and submenu-ness are unchanged are updated, others are
// replaced, extras removed. *out_changes = number of items created, replaced, removed or changed (0 for an identical spec).
// ZS_INVALID: bad kind/role/key/UTF-8; ZS_LIMIT: more than ZS_MENU_MAX_ITEMS items or ZS_MENU_MAX_DEPTH levels. Nothing is
// modified when the spec is refused.
ZS_API int zs_menu_update(zs_menu *menu, const zs_menu_spec *spec, uint32_t *out_changes);
// Main. Installs the menu as the application menu bar (top-level items must be submenus; the first is the app menu). NULL
// removes the bar. The previous bar is not freed. Activation policy is separate (zs_app_set_activation).
ZS_API int zs_menu_install_bar(zs_menu *menu);
ZS_API void zs_menu_free(zs_menu *menu);

// ZS_POPUP_RTL: the menu (and, while it shows, the view) is laid out right to left for RTL apps.
enum { ZS_POPUP_AT_MOUSE = 1u << 0, ZS_POPUP_RTL = 1u << 1 };
// Main. Shows the menu with popUpMenuPositioningItem:atLocation:inView: later on the main thread (tracking is a nested loop
// inside the call that runs it, never inside this one). `view` is an NSView* or opaque host view (NULL: screen); x,y are
// points from the view's top left (NULL view: screen points from the top left of the primary display, like zw_state). Needs zs_services_start; `token` must
// not belong to another open popup (ZS_INVALID). The tracking block is queued in the main run loop's common modes (it does not
// wait behind or stall main-queue work). The sink's popup completion (ZS_OK + command id, or ZS_CANCELED) runs once after
// tracking ended (the popup holds the menu; do not update it before then). A popup that would nest inside another tracking
// completes ZS_CANCELED.
ZS_API int zs_menu_popup(zs_menu *menu, void *view, float x, float y, uint32_t flags, uint64_t token);
// Main. Cancels the popup started with `token` (queued or tracking): its completion (ZS_CANCELED, id 0) is delivered by this
// call. ZS_INVALID if no such popup is open (it already completed). This is what zrowui_platform_cancel(id) maps to.
ZS_API int zs_popup_cancel(uint64_t token);
// Main. Ends all menu tracking and cancels every popup (each completes ZS_CANCELED, synchronously).
ZS_API void zs_menu_cancel_tracking(void);

// P1 tray: main-thread-only, hidden shim API (not exported zrowui C ABI).
// Borrowed spans/spec are copied synchronously. Returned opaque object is owned until zs_tray_free.
// All calls return ZS_NOT_MAIN off-main, ZS_INVALID for malformed input, ZS_UNAVAILABLE without services.
// Handler is native-only, removed before free; PNG <=1 MiB, UTF-8 ID <=256/title+tip <=4096.
typedef struct zs_tray zs_tray;
ZS_API int zs_tray_new(zs_span id, zs_span title, zs_span tip, zs_span png, uint32_t templ,
                      void (*event)(void *, uint64_t, uint32_t, uint32_t), void *user, uint64_t handle, zs_tray **out);
ZS_API int zs_tray_icon(zs_tray *tray, zs_span png, uint32_t templ);
ZS_API int zs_tray_text(zs_tray *tray, zs_span text, uint32_t tooltip);
ZS_API int zs_tray_menu(zs_tray *tray, const zs_menu_spec *spec);
ZS_API int zs_tray_popup(zs_tray *tray, uint64_t token);
ZS_API int zs_tray_info(zs_tray *tray, float bounds[4], uint32_t *dark);
ZS_API void zs_tray_free(zs_tray *tray);
// Main. The window `window` (an NSWindow*) is about to close: every popup shown in one of its views, queued or tracking, completes
// ZS_CANCELED and its tracking ends. A popup whose view has no window when it runs completes ZS_CANCELED too (a closed window's view).
ZS_API void zs_popups_window_closing(void *window);
// Main, tests: performs the action of the item at an index path (like a click on a non-displayed menu).
ZS_API int zs_menu_test_activate(zs_menu *menu, const uint32_t *path, uint32_t depth);
// Main, tests: while on, a popup is registered (it can be chosen, canceled and stopped) but never tracks: nothing appears on screen.
ZS_API void zs_popup_test_hidden(int on);
// Main, tests: the user chooses the item with command id `id` of the popup started with `token`. A popup that is not tracking
// (hidden mode, or still queued) completes OK with that id now; a tracking popup is ended and completes OK with it, as if the item
// had been clicked. ZS_INVALID: no such popup, or no enabled item of the menu has that id.
ZS_API int zs_popup_test_choose(uint64_t token, uint32_t id);
// Main, tests: the token of the popup that was started last and has not finished, 0 if none.
ZS_API uint64_t zs_popup_latest_token(void);
// Main, tests: holds the tracking state of the popup started with `token` without AppKit's modal loop (nothing is shown): phase 1 begins
// tracking a registered popup that is not tracking (hidden mode keeps it from tracking by itself), phase 2 ends it as AppKit does when
// an item was chosen (`popUpMenuPositioningItem:` returned YES), phase 3 as when the menu was dismissed. Between 1 and 2 activations
// (`zs_menu_test_activate`, `zs_menu_test_bar_activate`) run as they would while the menu tracks. ZS_INVALID for a wrong token or phase.
ZS_API int zs_popup_test_track(uint64_t token, int phase);
// Main, tests: is the popup started with `token` tracking right now (its menu is on screen)? 0 in hidden mode.
ZS_API int zs_popup_test_tracking(uint64_t token);
// Main, tests: reads the installed application menu bar (NSApp.mainMenu) in preorder, without the core. Each item reports
// {kind, role, command id, flags, immediate child count, enabled as AppKit validates it, checked}. `zs_menu_test_bar_activate`
// performs the item's action the way a click does.
ZS_API int zs_menu_test_bar_count(uint32_t *out);
// Any thread, test only: the live menu objects and live status items of this process (zrowui_platform_test_residue).
ZS_API int zs_test_residue(uint32_t *menus, uint32_t *status_items);
ZS_API int zs_menu_test_bar_item(uint32_t index, uint32_t out[8], char *label, uint32_t cap, uint32_t *label_len, uint16_t key[2], uint32_t *key_len);
ZS_API int zs_menu_test_bar_activate(uint32_t index);
// Main, tests: the installed bar's object identity (the NSMenu * NSApp holds; 0 without a bar). An update that fails must keep it.
ZS_API uint64_t zs_menu_test_bar_pointer(void);

// Key equivalent for an accelerator: `chars` = the keyEquivalent as UTF-16 (at most 2 units) and the AppKit modifier mask
// (shift 1<<17, ctrl 1<<18, option 1<<19, command 1<<20). Any thread.
// ZS_INVALID for an unknown key name or a key that has no menu character.
ZS_API int zs_key_equivalent(zs_accel accel, uint16_t chars[2], uint32_t *out_len, uint64_t *out_mask);
// Any thread. The selector name of a role ("copy:"), or NULL for ZS_ROLE_NONE/submenu roles/out of range.
ZS_API const char *zs_role_selector(uint32_t role);

// ---------------------------------------------------------------- application (app.m)
typedef struct zs_app_host {
    void *user;
    // Main. [NSApp terminate:] (Cmd+Q, Dock Quit, the Quit role). `token` is nonzero and increases by one per request.
    //  - kind ZS_QUIT_USER: the delegate answered NSTerminateCancel. The core runs the two-phase quit with the Worker; if it
    //    accepts it starts the loop's own stop. Policy that belongs to the CORE, not here: a second Cmd+Q within 5 s without a
    //    reply stops anyway.
    //  - kind ZS_QUIT_SYSTEM (logout, restart or shutdown, from the quit Apple Event's reason): the delegate answered
    //    NSTerminateLater so the user's logout is not aborted. The core MUST answer with zs_app_reply_terminate soon, or the
    //    system waits and may time out.
    void (*on_quit_request)(void *user, uint32_t token, uint32_t kind);
    // Main. The application became (1) or stopped being (0) active.
    void (*on_active)(void *user, uint32_t active);
    // Main. Dock click / reopen. The delegate returns YES (default reopen behaviour).
    void (*on_reopen)(void *user, uint32_t has_visible_windows);
    // Main, synchronous borrowed v1 batch; NULL/0 reports a content-free overflow.
    void (*on_open_urls)(void *user, const uint8_t *bytes, uint32_t length);
} zs_app_host;
// Main. Bundle metadata admission only, not proof of Launch Services registration.
ZS_API int zs_app_deeplink_available(void);
enum { ZS_QUIT_USER = 0, ZS_QUIT_SYSTEM = 1 };
enum { ZS_ACTIVATION_ACCESSORY = 0, ZS_ACTIVATION_REGULAR = 1 };
// Main. Answers a ZS_QUIT_SYSTEM request (replyToApplicationShouldTerminate:). accept != 0: AppKit terminates the process (the
// core must have stopped its Worker and loop work first); 0: the logout is told the app refuses. ZS_INVALID if no system
// request is pending. A ZS_QUIT_USER request is never answered here. In a pumped loop (zl_pump_step) the shim holds the Apple
// Event itself: accept only lets the logout go on, and the process has to end by itself.
ZS_API int zs_app_reply_terminate(int accept);
// Main. The final answer to a pending ZS_QUIT_SYSTEM request: accept (AppKit terminates the process). Call only after the
// Worker exited, the event/queue drain and shutdown ran, the zrowui context was destroyed and its reader fd closed, and
// before the library unloads. No context pointer: the state lives in this shim and survives context teardown. ZS_OK is an
// idempotent no-op when no system request is pending; ZS_UNAVAILABLE for a pending request without a delegate.
ZS_API int zs_app_finalize_termination(void);
// Main, tests: pretend the current quit Apple Event carries this reason (a four-char code such as 'logo'); 0 = read the real one.
ZS_API void zs_app_test_quit_reason(uint32_t reason);
// TEST ONLY (the library exports wrappers only with -Dtest-hooks=true). Any thread: schedules the real delegate path on the main
// queue. kind 0 USER: applicationShouldTerminate: like Cmd+Q (no Cmd+Q event, no accessibility). kind 1 SYSTEM: the same with the
// logout reason, so the core answers NSTerminateLater and stops; reason reset afterwards. Never exits the process.
ZS_API int zs_app_test_quit(uint32_t kind);
// TEST ONLY, any thread, call before teardown. 1: zs_app_finalize_termination records the acceptance (finalize calls, accepted,
// pending) instead of answering AppKit, so no real logout or process exit happens; 0: normal finalization.
ZS_API void zs_app_test_terminate_record(int record);
// TEST ONLY, main thread, after finalization and before unload: out = {finalize calls, accepted, pending (0/1)}.
ZS_API int zs_app_test_terminate_state(uint32_t *out);
// Main, tests: sends this process the quit Apple Event of a logout, and what the last one held by a pumped loop was told: 0 nothing
// yet, 1 accepted, 2 refused.
ZS_API int zs_app_test_quit_event(void);
ZS_API uint32_t zs_app_test_quit_answer(void);
// Main. 1 while a ZS_QUIT_SYSTEM request awaits zs_app_reply_terminate (a genuine NSTerminateLater obligation, also after
// zs_app_detach). 0 when no delegate is installed or nothing is pending.
ZS_API int zs_app_termination_pending(void);
// Main. While on_quit_request runs for a ZS_QUIT_USER request: 1 when the request is a held Cmd+Q's auto-repeat, else 0. The core
// treats a repeat as neither a new request nor a second deliberate press. 0 outside the callback.
ZS_API int zs_app_quit_is_repeat(void);
// Main. Brings the application and its key window forward for a second user quit while the Worker is deciding: activates the app, then
// orders the key window (else the main window, else the first visible or minimized regular window) to the front, deminiaturizing it. A
// non-activating panel (a flyout) is never chosen. No window: only the activation. Off the main thread: nothing.
ZS_API void zs_app_activate_front(void);
// Main. Clears the callback host after its owner (the loop's services) is gone: no callback can reach freed memory, and a pending
// ZS_QUIT_SYSTEM obligation stays pending for zs_app_reply_terminate. The delegate stays installed. Safe when not installed.
ZS_API void zs_app_detach(void);
// Main, tests: pretend the current quit Apple Event carries this reason (a four-char code such as 'logo'); 0 = read the real one.
// Main, tests: drives the installed delegate's applicationShouldTerminate: with a system quit reason, as a logout would: the host
// receives ZS_QUIT_SYSTEM, the shim answers NSTerminateLater and zs_app_termination_pending() becomes 1. ZS_OK; ZS_UNAVAILABLE without
// a delegate or a detached host; ZS_FAILED when the delegate did not answer NSTerminateLater.
ZS_API int zs_app_test_system_quit(void);
// Main, tests: makes a genuine pending system obligation without an Apple Event (on != 0; ZS_INVALID if one is already pending) or
// clears it without replying (on == 0). ZS_UNAVAILABLE without a delegate.
ZS_API int zs_app_test_terminate_pending(int on);
// Main. Creates NSApplication if needed and installs the first NSApplicationDelegate. ZS_UNAVAILABLE if installed already.
ZS_API int zs_app_install(const zs_app_host *host);
// Main. Optional handler for file opens (application:openFiles: and file:// URLs in application:openURLs:).
// Delivers a v1 batch ({u32 version=1, u32 count, (u32 len, utf8 path)...}) or NULL/0 on overflow. Cleared by detach/uninstall.
ZS_API void zs_app_set_open_files_handler(void (*cb)(void *user, const uint8_t *bytes, uint32_t length), void *user);
// Main. Removes the delegate; no callback runs afterwards. Safe when not installed.
ZS_API void zs_app_uninstall(void);
// Main. Accessory (no Dock icon, no menu bar) <-> Regular. Returns ZS_FAILED if AppKit refuses.
ZS_API int zs_app_set_activation(uint32_t policy);
// Completion sink for panels, URL opens and popups. The core calls zs_services_start from on_ready and zs_services_stop when the
// loop stops (loop.m leave_loop calls it too, so stop is idempotent). All functions run on the main thread; `token` is the
// value given to the starting call.
typedef struct zs_completions {
    void *user;
    void (*panel)(void *user, uint64_t token, const zs_panel_result *result);
    void (*url)(void *user, uint64_t token, int32_t status);
    void (*popup)(void *user, uint64_t token, int32_t status, uint32_t command_id);
    // Optional (NULL = notification responses are not wanted). Main thread, a copied record: kind as zs_notifications_attach.
    void (*notification)(void *user, uint32_t kind, zs_span id, zs_span action);
} zs_completions;
// Main. Installs the sink and begins a new generation. ZS_UNAVAILABLE if already started.
ZS_API int zs_services_start(const zs_completions *sink);
// Main. Ends menu tracking, completes every open panel and popup with ZS_CANCELED (synchronously, through the sink), clears
// the menu command handler, then clears the sink and bumps the generation so later arrivals are dropped. Idempotent, a no-op
// while not started. Does not uninstall the app delegate (zs_app_uninstall) nor reset the command state table; it does clear the
// marked-composition key block (zs_menu_set_ime_block).
ZS_API void zs_services_stop(void);

// The Zig glue (platform/macos/services.zig) mirrors these structs by hand and asserts the same sizes.
_Static_assert(sizeof(zs_span) == 16, "zs_span size");
_Static_assert(sizeof(zs_rep) == 40, "zs_rep size");
_Static_assert(sizeof(zs_completions) == 40, "zs_completions size");
_Static_assert(sizeof(zs_command_state) == 8, "zs_command_state size");
_Static_assert(sizeof(zs_command_table) == 16, "zs_command_table size");
_Static_assert(sizeof(zs_accel) == 24, "zs_accel size");
_Static_assert(sizeof(zs_menu_item) == 72, "zs_menu_item size");
_Static_assert(sizeof(zs_app_host) == 40, "zs_app_host size");
_Static_assert(offsetof(zs_app_host, on_open_urls) == 32, "zs_app_host on_open_urls offset");

#endif
