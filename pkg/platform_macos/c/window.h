// macOS window shim (W1, W0a, W0b). Mechanism only: NSWindows whose layer-backed content views host CAMetalLayers, each with its
// own NSView CADisplayLink that is paused unless a frame is wanted, size/scale/close/state notifications. Policy (what a frame is, when
// one is wanted, what closing means, when a window is shown) lives in src/window.zig. Internal API (not the C ABI of zrowui.h).
// A window is created hidden (zw_open) and shown by zw_show once its first frame is on the layer: no flash of an empty window.
//
// Windows are addressed by a zw_id. Every window has its own record (host callbacks, live-resize / closing / paused /
// test-input state, display link tick, synthesizer state, frame log), so nothing is process-global except the table of at
// most ZW_MAX_WINDOWS records. The cap is 64: a document-style app with tens of windows is far beyond what one main-thread
// event loop and one display link per window serve well, and a fixed table keeps the id check lock-free; zw_open reports
// ZW_FULL beyond it.
//
// Threads: the main thread owns every record and all AppKit calls. Only zw_slot_live, zw_request_resize, zw_request_close and
// zw_request_synth may be called from another thread; each checks the id first (ZW_STALE for a window that is gone) and the
// main-queue block re-checks it, so a request queued for a window that closed (or whose slot was reused) is dropped without
// touching any other window. The loop is one per process.
#ifndef ZROWUI_WINDOW_H
#define ZROWUI_WINDOW_H
#include <stdint.h>
#include "window_abi.h"  // the records and values (zw_params, zw_host, ZW_*): portable, shared with every backend

#ifdef ZR_TEST_HOOKS
int zw_test_wheel_normalize(double x, double y, double dx, double dy, int precise, zw_wheel *out);
#endif

// The id table (exported for tests; zw_open and zw_destroy use it). Main thread, except zw_slot_live. zw_slot_acquire takes the
// lowest free slot with a fresh generation (ZW_FULL when all ZW_MAX_WINDOWS are taken); zw_slot_release frees it (a stale id
// frees nothing); zw_slot_live says whether `id` is the current occupant of its slot (0 for 0, an out-of-range slot or a stale generation).
int zw_slot_acquire(zw_id *out);
void zw_slot_release(zw_id id);
int zw_slot_live(zw_id id);

// Creates a window, hidden; the display link starts paused. `mtl_device` is the id<MTLDevice> of the renderer (the layer must use the
// device that encodes into it). *id_out names the window, *layer_out is its CAMetalLayer (borrowed until zw_destroy). Main thread.
// ZW_FULL when ZW_MAX_WINDOWS windows are open.
int zw_open(const zw_params *params, const zw_host *host, void *mtl_device, zw_id *id_out, void **layer_out);
// Orders the window front, makes it key and activates the app (the window exists since zw_open and has its first frame on the layer).
// Main thread; a no-op for a stale id.
void zw_show(zw_id id);
#ifdef ZR_TEST_HOOKS
// ZW1 chrome as AppKit places it (zw_test_chrome): the close button's rectangle in window points, origin top left, the title bar band height
// (zw_state.titlebar), and the frame and display (zw_state) of the window.
typedef struct zw_chrome_probe {
    float close_x, close_y, close_w, close_h;
    float titlebar;
    float fx, fy, fw, fh;
    uint32_t display;
    float mini_x, mini_y, mini_w, mini_h;
    float zoom_x, zoom_y, zoom_w, zoom_h;
} zw_chrome_probe;
int zw_test_chrome(zw_id id, zw_chrome_probe *out);
// Any thread, test only: the live windows of this process (the g_live slots that hold an id).
int zw_test_live_windows(uint32_t *out);
// Any thread, test only: completed enter delegate count for the exact live id; stale ids do not write out.
int zw_test_fullscreen_enter_seq(zw_id id, uint32_t *out);
// Main-thread host test only: invoke the delegate's entry notification without toggling the window.
int zw_test_fullscreen_enter_notify(zw_id id);
// Test-only deterministic classifier for a release/reuse interleaving between the two live-id reads.
int zw_test_fullscreen_seq_validate(zw_id id, zw_id before, uint64_t tagged, zw_id after, uint32_t *out);
// Main thread, test only: set this window to Aqua (0), Dark Aqua (1), or inherit (2); report the view's actual effective appearance.
// ZT-1/ZT-2 (zw_test_glass): what AppKit shows of the window's vibrancy view and colour mode, read only. appearance: the mode set on the window
// (0 none, 1 light, 2 dark); window_dark, content_dark, vibrancy_dark, close_dark: whether that object's effectiveAppearance is dark (-1: there is no
// such object); vibrancy: an NSVisualEffectView sibling behind the content view exists (material: its NSVisualEffectMaterial, blending: its blending mode,
// below_content: it is ordered below the content view); window_opaque, layer_opaque: NSWindow.opaque and the content layer's opaque flag.
typedef struct zw_glass_probe {
    int32_t appearance, window_dark, content_dark, vibrancy_dark, close_dark;
    int32_t vibrancy, material, blending, below_content;
    int32_t window_opaque, layer_opaque;
    int32_t window_appearance_nil; // NSWindow.appearance == nil (the window follows the system)
} zw_glass_probe;
int zw_test_glass(zw_id id, zw_glass_probe *out);
// What a window server or tiling window manager reads about a window (zw_test_classification). Activation: NSApplicationActivationPolicy.
typedef struct zw_classification {
    int32_t activation_policy;
    int32_t level;
    uint64_t style_mask;
    uint64_t collection_behavior;
    int32_t is_panel, can_become_key, can_become_main, is_visible;
    char subrole[64];  // NSAccessibility subrole ("" when none), e.g. AXStandardWindow
    char role[64];     // NSAccessibility role, e.g. AXWindow
    int32_t is_key, app_active;  // the window is the key window; the application is active (NSApp.isActive)
} zw_classification;
int zw_test_classification(zw_id id, zw_classification *out);
#endif
// 1 while any window is shown (ordered in and not hidden by zw_hide), else 0. Main thread (0 elsewhere): the services use it to keep the app regular.
int zw_any_shown(void);
// Makes an already shown window key, orders it front and activates the app (a window-level focus, never a content node). Main thread.
// ZW_OK; ZW_STALE for an unknown/closed id; ZW_UNAVAILABLE while the window is hidden (not shown yet, or closed by its policy).
int zw_focus(zw_id id);
// FR-9: a window command (core/platform_wire.zig `WindowCommand`): 1 minimize (arg 1) / restore (arg 0), 2 zoom (arg 1) / unzoom (arg 0), 3 enter
// (arg 1) / leave (arg 0) full screen, 4 centre on its screen, 5 move to `rect` (the frame, title bar included, in top-left screen points: the caller
// computed it from the display list), 6 bring every window of the application front (id 0). A toggle already in its state does nothing.
// Main thread. ZW_OK; ZW_STALE for an unknown id; ZW_UNAVAILABLE while hidden (not shown yet, or closed by its policy); ZW_FAILED off the main
// thread or for an unknown command.
int zw_command(zw_id id, uint32_t command, uint32_t arg, const float rect[4]);
// Inspect v11 (`windowKey` without activation): makes an already shown window the key window of the application WITHOUT activating it or
// ordering it front (a focusable panel as zw_focus does; a regular window through -[NSWindow makeKeyWindow] and its content view as first
// responder). An inactive application has no key window: AppKit then keeps the request for when it becomes active and the window does not
// report key; the caller reads the outcome, it is never assumed. Main thread. ZW_OK; ZW_STALE; ZW_UNAVAILABLE while hidden or for a
// panel that cannot become key.
int zw_focus_in_app(zw_id id);
// Inspect v11: what AppKit says about key status, never a test stand-in (zw_frame_state's key bit follows ZW_TXS_KEY_STATE): bit 1 the window is
// AppKit's key window, bit 2 its main window. 0 for a stale id. Main thread (0 elsewhere).
uint32_t zw_inspect_key_flags(zw_id id);
// Inspect v11: whether the application is active (NSApp.isActive) and which window of this process AppKit reports as key: its id, or 0 when
// AppKit has no key window or the key window is not one of ours (a system panel, an alert). Main thread; ZW_FAILED elsewhere.
int zw_inspect_app_key(zw_id *key_window, int32_t *app_active);
// Orders the window out without destroying it; close requests, resizes and synthesized events are ignored until zw_show. Main thread.
void zw_hide(zw_id id);
// Applies the parts of `p` named by `mask` (ZW_CHG_*) to the window. Main thread; a no-op for a stale id.
void zw_apply(zw_id id, const zw_params *p, uint32_t mask);
// The window's frame and state now. Zeros for a stale id. Main thread.
void zw_frame_state(zw_id id, zw_state *out);
// The key bit of zw_frame_state alone (1: the window is key), without the frame, the zoom state and the display, which a frame does not need
// (-[NSWindow isZoomed] computes the standard frame each time). 0 for a stale id. Main thread.
int zw_is_key(zw_id id);
// Invalidates the display link, closes the window, releases everything; the id is stale from here on. No-op for a stale id.
void zw_destroy(zw_id id);
// Current drawable size in pixels and backing scale factor (1 x 1 at scale 1 for a stale id).
void zw_size(zw_id id, uint32_t *w_px, uint32_t *h_px, float *scale);
// Main-thread only; false for a missing window/screen or an incapable display.
int zw_wide_capable(zw_id id);
// AppKit's view of the window: *visible = occlusionState has Visible (not covered, not minimized, not hidden), *active_space = isOnActiveSpace.
void zw_window_state(zw_id id, int *visible, int *active_space);
// Orders the window front (tests: something else, such as a window manager, hid it). No-op while hidden by zw_hide.
void zw_order_front(zw_id id);
// Text links slice 4b. Main thread: the link children of the window changed; posts the accessibility layout-changed notification for the view.
void zw_links_changed(zw_id id);
// R8d. Main thread: the accessibility tree of the window changed. `layout` != 0: post layout-changed on the view; `focus_generation` != 0: the element of node
// (focus_index, focus_generation) took the keyboard focus (focused-element-changed on it, after the elements were refreshed). A stale id or another thread
// does nothing.
void zw_ax_changed(zw_id id, int layout, uint32_t focus_index, uint32_t focus_generation);
// a11y-announcements. Main thread: asks the screen reader to speak `len` bytes of UTF-8 `text` (NSAccessibilityAnnouncementRequestedNotification on the
// window, priority High when `assertive` != 0, else Medium; id 0: the key or main window). ZW_OK when posted, ZW_STALE for a stale id (or no window for
// id 0), ZW_FAILED off the main thread or for text that is not UTF-8. Posting needs no assistive client: AppKit drops it when none listens.
int zw_ax_announce(zw_id id, const char *text, uint32_t len, int assertive);
// The NSWindow and its content view (the ZrView whose points are the window coordinates of input events) of a live window, NULL for a
// stale id. Borrowed, MAIN THREAD ONLY, valid until the window is destroyed: for the platform services that show a sheet or a menu on it.
void *zw_native_window(zw_id id);
// OS drag and drop: 1 when this process may accept drops (main thread, not sandboxed; an unknown sandbox status fails closed). Windows are
// destinations only then. No public ABI export.
int zw_drop_available(void);
int zw_drop_set_custom_types(zw_id id, const char *const *custom_types, uint32_t custom_count);
void *zw_drag_event_for_window(zw_id id);
// Moves the window with the last left press it reported (once per press), as a title bar does, for a host that decides after it has read its events.
// The window server moves it from here on; the release belongs to the drag and is not reported. The second click of two does what the system says of a
// title bar (zoom, minimize, nothing). ZW_DRAG_CLICK: the button is up already or the window is full screen, nothing moves. Main thread.
enum { ZW_DRAG_NONE = 0, ZW_DRAG_MOVES = 1, ZW_DRAG_DOUBLE_CLICK = 2, ZW_DRAG_CLICK = 3 };
uint32_t zw_drag_start(zw_id id);
// The pointer now, also outside the windows and while the window server moves one: screen points from the top left of the primary display, the pressed
// buttons (bit 0 the left one) and the modifiers of zw_input. Main thread.
int zw_pointer_now(float *x, float *y, uint32_t *buttons, uint32_t *modifiers);
// The window of this process (no panel) that is on top at the point, 0 when nothing or another application's window is. `below` is not looked at, nor
// what lies over it: the window that is being moved. Main thread.
zw_id zw_window_under(float x, float y, zw_id below);
// How much of the whole window shows, 0 to 1, after `ms` milliseconds (at once with 0 or Reduce Motion). zw_show and zw_hide put it back to 1.
int zw_set_alpha(zw_id id, float alpha, uint32_t ms);
#ifdef ZR_TEST_HOOKS
// Windowless host regression calls the same destination methods with synthetic NSDraggingInfo and a recording host.
int zw_drop_test(void);
int zw_drop_image_test(void);  // TIFF-only image items; image-only pasteboard items, no file URL
int zw_drop_rich_test(void);   // text, URL, HTML, custom and promised drop coverage
#endif
void *zw_content_view(zw_id id);
// Main. Ends the window's pointer gesture where the pointer was: the captured node gets its pointer_up (no press), hover is re-evaluated
// (without cancelling the keyboard). Called when a popup menu starts: the menu's tracking eats the pointer-up.
void zw_pointer_cancel(zw_id id);
// The display link tick the window is handling (CADisplayLink timestamp, targetTimestamp, duration, seconds; all 0 outside a tick), for the frame log
// (platform/posix/framelog.zig, ZROWUI_FRAME_LOG: docs/CONTRACT.md "Window and frames"). Main thread.
void zw_tick_times(zw_id id, double *timestamp, double *target, double *duration);
// A0 frame clock: the target (presentation) time of the display link tick being handled, in ns of the zrowui_clock_ns() clock
// (CACurrentMediaTime and CLOCK_UPTIME_RAW share a base); 0 outside a tick (a frame drawn from a resize callback has no tick).
uint64_t zw_tick_target_ns(zw_id id);
// CACurrentMediaTime of the display callback that owns the frame being drawn, ns; 0 outside that callback. Main thread.
uint64_t zw_tick_enter_ns(zw_id id);
// The display period of the link (its tick duration, ns; always-on metrics): 0 outside a tick, when the link reported none and in a keep-drawing timer tick.
uint64_t zw_tick_period_ns(zw_id id);
// 1 while the tick being handled is the keep-drawing timer's (zw_set_keep_drawing: its timestamps are the timer's own, the target is now + 1/60 s, not a display
// presentation time), 0 for a display link tick and outside a tick. Main thread.
int zw_tick_is_timer(zw_id id);
// 1 when the window is on screen and AppKit does not report it occluded (NSWindowOcclusionStateVisible) and it is not hidden, else 0. Main thread.
int zw_window_visible(zw_id id);
// A0: NSWorkspace.accessibilityDisplayShouldReduceMotion (1 = the user asks for less motion); a system setting, no window. MAIN THREAD ONLY (called from a window's frame).
int zw_reduced_motion(void);
int zw_scrollbars_always(void); /* S0c: 1 when the system always shows scroll bars (legacy style), else 0 (overlay); main thread */
// Starts (0) or pauses (1) the display link.
void zw_set_paused(zw_id id, int paused);
// Records the most recent measured GPU frame execution time (ns) for adaptive frame pacing. Main thread.
void zw_note_gpu_ns(zw_id id, uint64_t gpu_ns);
// Main thread. On: while the link is unpaused and AppKit calls the window occluded, a ~60 Hz timer delivers the frame callback if the display link has
// not ticked for two frames (AppKit may pause the link of a covered window). Never changes the window level, z-order or key status.
void zw_set_keep_drawing(zw_id id, int on);
// Any thread: asynchronously (main queue) resizes the content area of window `id` to w x h points / asks it to close like the close
// button (-> on_close). ZW_OK once queued, ZW_STALE if the window is gone (nothing queued); a window that is gone, or hidden by zw_hide,
// when the block runs drops it.
int zw_request_resize(zw_id id, float w, float h);
int zw_request_close(zw_id id);
// Inspect v11 (`windowClose`): the close button's request NOW, on the main thread (on_close, the same path as -windowShouldClose:), so a
// checkpoint that follows is ordered after it. Nothing is hidden or destroyed here. ZW_OK; ZW_STALE; ZW_UNAVAILABLE for a window that is hidden
// (closed by its policy) or not ready, which a close button cannot reach either; ZW_FAILED off the main thread.
int zw_request_close_now(zw_id id);
// TL1: the main thread reports the window's state again (window_state and window_chrome go out when they changed). Any thread; ZW_STALE for a
// window that is gone (checked again when the main thread runs it).
int zw_request_state(zw_id id);
// ---- text input services of the shim (main thread, no-ops for a stale id)
// Enables (on) or disables secure event input for the window (EnableSecureEventInput, one balanced enable per window at most) and restricts the
// input method to Roman input sources while on; when the last restriction ends the keyboard input source that was current before it is selected again (if the
// current one is a Roman one). A destroyed window disables it. ZW_OK; ZW_UNAVAILABLE when Enable or Disable cannot be resolved (nothing is enabled, so nothing
// can be left unbalanced; reported on stderr and counted for tests); ZW_STALE for a window that is gone. Turning off always works: it uses the Disable the
// enable resolved.
int zw_text_secure(zw_id id, int on);
// The mouse cursor over the window's content: an ext/attachments.zig Cursor kind (0 default arrow, 1 text I-beam, 2 pointer, 3 crosshair, 4 not allowed,
// 5 grab, 6 grabbing, 7 resize left-right, 8 resize up-down, 9 resize left, 10 resize right, 11 resize up, 12 resize down); other values are ignored.
void zw_set_cursor(zw_id id, int kind);

// AI0c: the visible, native-controlled indicator that local inspector actions are enabled (a red "AUTOMATED" strip over the content). Main
// thread; 0 removes it. Never driven by the application or by TypeScript.
void zw_set_automation(zw_id id, int on);
// Discards the input method's marked text without telling the host (the field ended the composition itself) and refreshes its idea of the caret.
void zw_text_discard_marked(zw_id id);
// Owner-thread internal surface seam, not the public zrowui C ABI.
int zw_input_responder(zw_id id, int focused);
void zw_input_ax_changed(zw_id id, int focus_changed);
// Tests only (needs zw_params.test_input; a window without it answers ZW_UNAVAILABLE). Any thread: the call runs on the main thread (directly when already
// there) and returns when it is done, but waits at most 5 s for the main thread to take it up (nothing serves the main queue once the loop ended): never call it
// while holding anything the main thread may need. ZW_OK, ZW_STALE, ZW_FAILED (bad kind) or ZW_TIMEOUT (the work was not started and never will be).
// zw_text_synth drives the NSTextInputClient methods of the content view as the input method does: kind ZW_TXS_*; see window.zig `TextSynth` for a..d.
// SECURE_API: `a` are the symbols the next secure-input lookups pretend not to find (1 EnableSecureEventInput, 2 DisableSecureEventInput, 4
// IsSecureEventInputEnabled, 8 the input source functions; 0: all found). INPUT_SOURCE: the text is a keyboard input source identifier, selected.
// KEY_STATE: `a` 0 AppKit decides whether the window is key, 1 it reports itself key, 2 not key (a process that cannot be made active has no key window).
int zw_text_synth(zw_id id, uint32_t kind, const char *utf8, uint32_t bytes, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
// zw_text_query answers from the client methods (ZW_TXQ_*, window_abi.h): out[0..7] and text (at most text_cap bytes, *text_len set); see window.zig `TextQuery`.
int zw_text_query(zw_id id, uint32_t kind, uint32_t a, uint32_t b, uint32_t out[8], char *text, uint32_t text_cap, uint32_t *text_len);
// Runs fn(arg) on the main thread and waits for it (directly on the main thread), at most 5 s for it to start: ZW_TIMEOUT when it did not (then fn never runs).
// For the tests' pasteboard access, which belongs to it.
int zw_run_on_main(void (*fn)(void *arg), void *arg);
// Tests: the wait of zw_run_on_main, zw_text_synth and zw_text_query for the main thread to take the work up, in ms (default and 0: 5000).
void zw_main_wait_ms(uint32_t ms);
// Any thread, tests only (needs zw_params.test_input): creates the NSEvent on the main thread and sends it to the window
// (-[NSWindow sendEvent:], so the view's real handlers run; mouse exit goes straight to the view).
// Bounded main-thread admission/delivery, like zw_text_synth. Refuses sheet-blocked parents before input side effects.
// Returns ZW_OK, ZW_FAILED (bad kind), ZW_STALE (no such window), ZW_UNAVAILABLE (not allowed/blocked), or ZW_TIMEOUT.
int zw_request_synth(zw_id id, const zw_synth *ev);
// AI0c: main thread only (ZW_FAILED elsewhere). Sends the event now and returns after the view's handlers ran, so the inspector can order a
// checkpoint after an action. Same permissions and statuses as zw_request_synth.
int zw_synth_now(zw_id id, const zw_synth *ev);
// Inspect v11 (`key` via app): a synthesized ZW_SYNTH_KEY_DOWN or ZW_SYNTH_KEY_UP through -[NSApplication sendEvent:], the route a physical key
// takes, to the window AppKit reports as key: AppKit chooses the receiver (key equivalents, the menu, the key window's first responder). Never
// makes a window key and never falls back to another one. `*window` receives the id of the key window the event was addressed to (0 when none).
// Main thread only (ZW_FAILED elsewhere or for another kind). ZW_STALE when the application has no key window of ours (inactive, or a window
// of another kind is key); ZW_UNAVAILABLE when that window does not allow synthesized input (zw_params.test_input or automation) or a sheet
// blocks it.
int zw_inspect_key_app(const zw_synth *ev, zw_id *window);
// ---- AI0c private batch automation (S0e): one call is one whole gesture, delivered in one owner turn (no event loop pumping, no
// lock, no Zig context). The permissions are the existing ones (zw_params.test_input or zw_params.automation) on a live, ready,
// shown window that no sheet blocks; at most one batch at a time per window and (for a press) only when the synthesizer holds no
// primary button. At most 64 points / 64 scroll events, all admitted before the first event; a value the platform cannot carry
// exactly is refused, never truncated or relabelled. A batch that cannot finish cancels its own press (the captured node gets its
// pointer_up, never a press) and drops the primary bit it set; other buttons, windows and the application focus are untouched.
// Statuses: ZW_OK after the batch ran; ZW_FAILED for a bad argument (pointer, count, modifiers > 15, non-finite value, unknown
// precision, unknown phase code); ZW_STALE for a window that is gone; ZW_UNAVAILABLE when the window cannot take input now, another
// batch or a held primary owns it, a sheet blocks it, or the platform cannot express the value (a fractional line delta, a precise
// delta outside ±32767 points, or a phase the CGEvent scroll fields have no code for). Those three are refusals: they
// are decided before the first event is delivered and nothing happened. Once the first event has been handed over the batch cannot
// be taken back: a failure after that point (including a callback that hides or closes the window) answers -5, interrupted with
// possible effects (the number of ZW_TIMEOUT, but here never "nothing ran"; no rollback, no retry).
// A drag is the primary button only: the first point is the press, every remaining point (the last one included) is a drag, and the
// release repeats the last point, so N points are N + 1 native events, all checked for an exact coordinate round-trip before the
// press; a Control press is AppKit's secondary click, exactly as a physical one. Scrolling takes AppKit raw signed deltas (the value
// NSEvent.scrollingDeltaX/Y reports) before the view's wheel_normalize: precise f32 deltas travel alongside the event, line deltas must be whole lines. Phases are ZW_WHEEL_* codes 0-6.
int zw_inspect_drag_now(zw_id id, const zw_inspect_point *points, uint32_t count, uint32_t modifiers);
int zw_inspect_scroll_now(zw_id id, float x, float y, const zw_inspect_scroll *events, uint32_t count, uint32_t modifiers);
// A hover is the drag's point list with no button: N points (2..64) are N pointer moves (NSEventTypeMouseMoved), delivered through the same route as a
// physical move, so enter and leave happen as they do for the mouse. The same admission and statuses as zw_inspect_drag_now; a window with any held
// synthesized button is ZW_UNAVAILABLE (its moves would be drags).
int zw_inspect_hover_now(zw_id id, const zw_inspect_point *points, uint32_t count, uint32_t modifiers);
// Main thread: refreshes all live windows and their CAMetalLayers after system/screen wake and wakes the run loop.
void zw_handle_system_wake(void);
// Main thread: 1 while NSWorkspace wake observers are active (at least one live window), else 0.
int zw_wake_observers_active(void);
#endif
