// The window backend's records and values (LX8b, docs/decisions/linux-window.md decision 4): plain C, portable, included by every window
// backend's shim (macOS: platform/macos/window.h and key_trace.h) and by test/window_header_check.c, which compares every struct and value
// here with its Zig mirror in src/window/types.zig on every target. No function is declared here: a backend's functions live in its own
// header. Internal API (not the C ABI of zrowui.h).
#ifndef ZROWUI_WINDOW_ABI_H
#define ZROWUI_WINDOW_ABI_H
#include <stdint.h>
#include <stddef.h>

typedef uint64_t zw_id;  // {generation:32 (never 0), slot:32}; 0 is never a window
enum { ZW_MAX_WINDOWS = 64 };

// `style` beside 1 titled, 2 closable, 4 miniaturizable, 8 resizable.
enum { ZW_STYLE_VIBRANCY = 32, ZW_STYLE_PANEL = 64, ZW_STYLE_FOCUSABLE = 128, ZW_STYLE_SHADOW = 256, ZW_STYLE_TRANSPARENT = 512, ZW_STYLE_FADE = 1024, ZW_STYLE_INACTIVE = 2048, ZW_STYLE_ALWAYS_ON_TOP = 8192, ZW_STYLE_PASS_THROUGH = 16384 };

// What a window is: the window node's properties (core/windows.zig `Config`), all in points / the wire encodings. Sizes are the content area.
typedef struct zw_params {
    float width, height;     // content size
    float x, y;              // content area top left on the screen space (origin top left of the primary display); used when has_position
    uint32_t has_position;   // 0: centred
    float min_w, min_h;      // content size limits, 0 = none on that side; the least side is always ZW_MIN_SIDE
    float max_w, max_h;
    uint32_t style;          // wire.window_style_*: titled 1, closable 2, miniaturizable 4, resizable 8, full-size content 16 (0: borderless)
    uint32_t bg_rgb;         // r | g << 8 | b << 16: the window's background, the colour shown before the first frame
    uint32_t capture;        // nonzero: the layer stays readable (framebufferOnly = NO)
    uint32_t live_probe;     // nonzero: zw_request_resize runs inside a simulated live resize (tests; not a user drag)
    uint32_t test_input;     // nonzero: zw_request_synth may send NSEvents into the window (tests)
    uint32_t automation;     // AI0c: the local inspector's actions may drive this window (independent of test_input; no test-mode input rules)
    const char *title;       // UTF-8, NUL terminated; read during the call
    uint32_t has_traffic;    // ZW1: nonzero places the traffic lights: the close button's top-left corner at (traffic_x, traffic_y) from the window's top left
    float traffic_x, traffic_y;
    uint32_t appearance;     // ZT-2: the window's colour mode (NSWindow.appearance): 0 follows the system (nil), 1 light (Aqua), 2 dark (DarkAqua)
    uint32_t vibrancy_material; // 0 sidebar, 1 hudWindow, 2 popover, 3 underWindowBackground, 4 menu
    uint32_t initial_state;   // ZW_INITIAL_*; consumed only when opening
} zw_params;
enum { ZW_MIN_SIDE = 64 };
enum { ZW_INITIAL_NORMAL = 0, ZW_INITIAL_ZOOMED = 1, ZW_INITIAL_MINIMIZED = 2, ZW_INITIAL_FULLSCREEN = 3 };

// Which parts of a zw_params zw_apply applies to a window that exists (the rest of the struct is ignored). ZW_CHG_TRAFFIC: the traffic lights
// (has_traffic, traffic_x, traffic_y); a window without them keeps the place they were last put (AppKit's own until then). ZW_CHG_APPEARANCE:
// the colour mode (appearance; 0 returns the window to the system's).
enum { ZW_CHG_TITLE = 1, ZW_CHG_SIZE = 2, ZW_CHG_POSITION = 4, ZW_CHG_LIMITS = 8, ZW_CHG_STYLE = 16, ZW_CHG_BACKGROUND = 32, ZW_CHG_TRAFFIC = 64, ZW_CHG_APPEARANCE = 128, ZW_CHG_VIBRANCY_MATERIAL = 256 };

// A window's frame and state as the user sees it (zw_frame_state): the content area in screen points, origin top left of the primary
// display, the backing scale, and the flags (bits as wire.window_ev_*: key 1, main 2, fullscreen 4, minimized 8, zoomed 16). ZW1: the frame
// (the window's frame, title bar included) in the same space, the display id of the screen it is mostly on (CGDirectDisplayID, 0 none) and
// the title bar band height (points): with hidden title bar and traffic lights, the band the traffic lights set; else AppKit's.
typedef struct zw_state {
    float x, y, w, h;
    float scale;
    uint32_t flags;
    float fx, fy, fw, fh;
    uint32_t display;
    float titlebar;
    float safe_top, safe_right, safe_bottom, safe_left;
    float keyboard_height;
} zw_state;

// TL1: the window chrome as AppKit places it, in window points, the origin at the window's top left corner (the frame's). The cluster
// (x, y, w, h) is the union of the close, miniaturize and zoom buttons that are shown, all zero when none is shown (and in full screen, where
// the buttons are hidden); the band is zw_state.titlebar; flags: ZW_CHROME_BUTTONS_VISIBLE is set when the cluster is shown. Main thread.
typedef struct zw_chrome {
    float x, y, w, h;
    float titlebar;
    uint32_t flags;
} zw_chrome;
enum { ZW_CHROME_BUTTONS_VISIBLE = 1 };
void zw_chrome_state(zw_id id, zw_chrome *out);
// The corner radius of the window in points, 0 for one with square corners (borderless, full screen). on_state tells when it changed. Main thread.
float zw_corner_radius(zw_id id, uint32_t as_os);

// ZW1: one display, in NSScreen order (index 0 is the primary display, the one with the menu bar). x, y, w, h: its visible frame (the work area:
// menu bar and Dock excluded) in screen points, origin top left of the primary display, as the window coordinates of zw_params use.
typedef struct zw_display {
    uint32_t id;      // CGDirectDisplayID
    float x, y, w, h;
    float scale;      // backing scale factor
} zw_display;
// Main thread. Writes up to `cap` displays and returns how many there are (0 without a window server or off the main thread).
uint32_t zw_displays(zw_display *out, uint32_t cap);

// W2 input: one record per event, on the main thread. Positions are view points, origin top left.
// ZW_IN_CANCEL is loss of window focus. ZW_IN_POINTER_INTERRUPT ends the held pointer gesture, not keyboard focus or raw contacts.
// ZW_IN_POINTER_CANCEL ends only the buttons of pointer_type. ZW_IN_POINTER_BUTTON_CANCEL ends only the named button of that device.
enum { ZW_IN_DOWN = 1, ZW_IN_UP = 2, ZW_IN_MOVE = 3, ZW_IN_EXIT = 4, ZW_IN_KEY_DOWN = 5, ZW_IN_KEY_UP = 6, ZW_IN_CANCEL = 7 };
enum { ZW_IN_POINTER_CANCEL = 8, ZW_IN_POINTER_INTERRUPT = 9, ZW_IN_POINTER_BUTTON_CANCEL = 10 };
typedef struct zw_input {
    uint32_t kind;          // ZW_IN_*; a drag is ZW_IN_MOVE, entering the view too
    uint32_t button;        // 0 left, 1 right, 2 middle, 3+ other (down/up/button cancel)
    float x, y;
    uint32_t modifiers;     // shift 1, control 2, alt/option 4, command 8
    uint32_t keycode;       // virtual key code (keys)
    uint32_t repeat;
    uint32_t click_count;   // NSEvent.clickCount of a mouse event (1 single, 2 double, 3 triple), 0 for a key
    uint64_t timestamp_ns;  // NSEvent.timestamp (seconds of system uptime, mach_absolute_time based) x 1e9 = zrowui_clock_ns() base
    char chars[16];         // NSEvent.characters, UTF-8, NUL terminated ("" when unavailable or longer than 15 bytes)
    char plain[16];         // charactersIgnoringModifiers
    uint32_t flags;         // ZW_INF_*
    uint32_t provenance;    // ZW_INPUT_*; unknown includes physical and unverified events
    uint32_t move_kind;     // ZW_MOVE_*; actual move ingress only
    uint32_t pointer_type;  // ZW_POINTER_*; mouse (0), touch (1), pen (2)
} zw_input;
enum { ZW_INPUT_UNKNOWN = 0, ZW_INPUT_SCRIPTED = 1 };
enum { ZW_MOVE_UNKNOWN = 0, ZW_MOVE_ORDINARY = 1, ZW_MOVE_PRIMARY_DRAG = 2, ZW_MOVE_OTHER_DRAG = 3 };
enum { ZW_POINTER_MOUSE = 0, ZW_POINTER_TOUCH = 1, ZW_POINTER_PEN = 2 };
_Static_assert(sizeof(zw_input) == 88 && offsetof(zw_input, provenance) == 76 && offsetof(zw_input, move_kind) == 80 && offsetof(zw_input, pointer_type) == 84, "zw_input layout");
enum { ZW_INF_BEFORE_TEXT = 2 };  // host-internal (window.zig): the press was taken as a before-text command (Option chord); the shim never sets it
enum { ZW_INF_FROM_TEXT_FIELD = 1 };  // a key press that a focused text field left to the application (it reaches JS flagged as coming from a field)
// A synthesized key press of characters at no known key position (zw_synth.keycode ZW_SYNTH_NO_KEY): the NSEvent carries virtual key 0, which
// routes it as before, and the view marks the press so the host reports no key code and the Unidentified code (window.zig `inf_no_key`).
enum { ZW_INF_NO_KEY = 4 };

// Private wheel delivery: window points, normalized offset points (positive right/down).
typedef struct zw_wheel {
    float x, y, dx, dy;
    uint32_t modifiers, flags;
    uint64_t timestamp_ns;
    uint32_t phase, momentum_phase;
} zw_wheel;
enum { ZW_WHEEL_PRECISE = 1 };
// Private pinch delivery (input v13): NSEvent.magnification at a window point (origin top left, points). phase uses the ZW_WHEEL_* bits of NSEvent.phase.
typedef struct zw_magnify {
    float x, y, magnification;
    uint32_t modifiers;
    uint64_t timestamp_ns;
    uint32_t phase, reserved;
} zw_magnify;
enum { ZW_WHEEL_BEGAN = 1, ZW_WHEEL_STATIONARY = 2, ZW_WHEEL_CHANGED = 4,
       ZW_WHEEL_ENDED = 8, ZW_WHEEL_CANCELLED = 16, ZW_WHEEL_MAY_BEGIN = 32 };
_Static_assert(sizeof(zw_wheel) == 40 && _Alignof(zw_wheel) == 8, "zw_wheel layout");
_Static_assert(sizeof(zw_magnify) == 32 && _Alignof(zw_magnify) == 8 && offsetof(zw_magnify, timestamp_ns) == 16 && offsetof(zw_magnify, phase) == 24, "zw_magnify layout");
_Static_assert(offsetof(zw_wheel, modifiers) == 16 && offsetof(zw_wheel, timestamp_ns) == 24 &&
               offsetof(zw_wheel, phase) == 32 && offsetof(zw_wheel, momentum_phase) == 36, "zw_wheel offsets");
// W2-2: trackpad rotation delta (CW radians) at a window point (origin top left, points). phase uses ZW_WHEEL_* bits.
typedef struct zw_rotate {
    float x, y, rotation, velocity;
    uint32_t modifiers, phase;
    uint64_t timestamp_ns;
} zw_rotate;
_Static_assert(sizeof(zw_rotate) == 32 && _Alignof(zw_rotate) == 8 && offsetof(zw_rotate, timestamp_ns) == 24, "zw_rotate layout");
// W2-2: raw touch point action and state (indirect: trackpad vs direct touchscreen; synth_pointer: core should synthesize pointer).
enum { ZW_TOUCH_START = 0, ZW_TOUCH_MOVE = 1, ZW_TOUCH_END = 2, ZW_TOUCH_CANCEL = 3 };
typedef struct zw_touch {
    uint64_t os_id;
    uint64_t timestamp_ns;
    float x, y;
    float force;
    float radius_x, radius_y;
    uint32_t action;
    uint32_t modifiers;
    uint8_t indirect;
    uint8_t synth_pointer;
    uint8_t reserved0, reserved1;
} zw_touch;
_Static_assert(sizeof(zw_touch) == 48 && _Alignof(zw_touch) == 8 && offsetof(zw_touch, action) == 36, "zw_touch layout");

// Test-only input (same layout as wire.SynthEvent / zrowui_synth_event).
enum { ZW_SYNTH_DOWN = 1, ZW_SYNTH_UP = 2, ZW_SYNTH_MOVE = 3, ZW_SYNTH_EXIT = 4, ZW_SYNTH_KEY_DOWN = 5, ZW_SYNTH_KEY_UP = 6, ZW_SYNTH_FLAGS = 7 };
// modifiers: shift 1, control 2, alt 4, command 8, caps lock engaged 16 (the lock state after a flagsChanged event).
// keycode: the macOS virtual key code of a key event, or ZW_SYNTH_NO_KEY for a key press with no key position (window.zig `shimSynth`; never a
// flagsChanged).
enum { ZW_SYNTH_NO_KEY = 0xFFFF };
typedef struct zw_synth {
    uint32_t kind, button, modifiers, keycode;
    float x, y;
    uint32_t repeat;  // keys: auto-repeat; ZW_SYNTH_DOWN: the click count (0 is 1)
    char chars[20];
} zw_synth;

// ---- text input (T1f). Everything here runs on the main thread. UTF-16 ranges are the ones NSTextInputClient uses; ZW_NO_RANGE stands for NSNotFound.
enum { ZW_NO_RANGE = 0xFFFFFFFFu };
// What the host answers about the keyboard focus (text_state): a text field has it, it is composing (marked text), it is a secure field.
enum { ZW_TS_ACTIVE = 1, ZW_TS_COMPOSING = 2, ZW_TS_SECURE = 4, ZW_TS_SURFACE = 8 };
// LX10a (text_bytes): the committed text around the selection in UTF-8 bytes, for an input method that speaks bytes (Wayland
// text-input-v3). The committed text is the text without the marked text and without what the marked text replaces; while composing the
// caret is the composition's anchor. Its UTF-16 offsets equal the document's (text_selected, text_insert) whenever nothing is marked.
// FIT: a window of at most before_bytes + after_bytes bytes, cut inward to code point boundaries: the whole selection with the rest of
// the budget split evenly before and after it (the side the text lacks gives to the other) when it fits, else before_bytes before the
// selection's focus and after_bytes after it, the anchor at the window's nearer end. COVER: the range covering before_bytes before the
// selection's start and after_bytes after its end, widened outward to code point boundaries and clamped to the text (no text).
enum { ZW_TB_FIT = 0, ZW_TB_COVER = 1, ZW_TB_MAX_BYTES = 4000 };
typedef struct zw_text_bytes {
    uint32_t loc16, len16;              // the UTF-16 range of the window (FIT) or the covered range (COVER) in the committed text
    uint32_t cursor_byte, anchor_byte;  // FIT: byte offsets of the selection's focus and anchor inside the window
    const char *utf8;                   // FIT: the window's text, borrowed until the next callback; COVER: NULL
    uint32_t bytes;                     // FIT: its length in bytes; COVER: 0
} zw_text_bytes;
// LX10b (text_owner): what an input method that is told about focus moves needs of the focused text owner (Wayland text-input-v3 enables
// per field). ZW_TO_MULTILINE: the owner takes line breaks (a multi-line field).
enum { ZW_TO_MULTILINE = 1 };
// What text_key decides for a key press while a field has the focus.
enum {
    ZW_ROUTE_NONE = 0,     // no field has the focus: the view delivers the key as it always did
    ZW_ROUTE_DONE = 1,     // the field performed it: nothing goes to the application and the key's release is dropped
    ZW_ROUTE_FORWARD = 2,  // the application's key (Enter in a single line, Tab, Escape ...): delivered flagged ZW_INF_FROM_TEXT_FIELD
    ZW_ROUTE_IME = 3       // let the input method take it first (typed text, a dead key, a composition)
};
// The key route's phases: the AppKit entry point the event came through. EQUIVALENT is `performKeyEquivalent:` (a key down offered to the
// responder chain's key equivalents before `keyDown:`), FLAGS is `flagsChanged:` (the record's kind says whether the modifier went down).
// PRESS is both steps of one key down in order, for an entry AppKit does not split (NSWindow drops Cmd+Tab before either).
enum { ZW_KEY_PHASE_EQUIVALENT = 0, ZW_KEY_PHASE_DOWN = 1, ZW_KEY_PHASE_UP = 2, ZW_KEY_PHASE_FLAGS = 3, ZW_KEY_PHASE_PRESS = 4 };
// The packed answer of key_route.
#define ZW_KEY_CONSUMED(r) ((r) & 0xffu)
#define ZW_KEY_OUTCOME(r) (((r) >> 8) & 0xffu)
#define ZW_KEY_HANDLER(r) (((r) >> 16) & 0xffu)
#define ZW_KEY_MENU(r) (((r) >> 24) & 0xffu)
// The steps of the route only AppKit can take; either may be NULL (a host without a menu bar or an input method). `menu`: the application
// menu's performKeyEquivalent:, 1 when a menu item took the key. `ime`: the input method (the view's inputContext handleEvent:) after the
// field declined to run the key itself, 1 when it used the key (typed text, a dead key, a command selector). `ime` answers ZW_IME_DORMANT for a
// synthesized press (provenance ZW_INPUT_SCRIPTED) that the system input method did not act on at all (the window is not the key window, so the
// context serves no client): the host then runs its own input method step, the headless one, on that press.
enum { ZW_IME_DORMANT = 2 };
typedef struct zw_key_platform {
    void *user;
    int (*menu)(void *user, const zw_input *input);
    int (*ime)(void *user, const zw_input *input);
} zw_key_platform;
// The Edit menu's commands (text_edit).
enum { ZW_EDIT_COPY = 1, ZW_EDIT_CUT = 2, ZW_EDIT_PASTE = 3, ZW_EDIT_SELECT_ALL = 4, ZW_EDIT_UNDO = 5, ZW_EDIT_REDO = 6 };
// What edit_chord answers: not an Edit chord of the focused field, or the field owns it (performed or unavailable) and the view
// consumes it (no menu, no keyDown, no keyUp).
enum { ZW_EDIT_CHORD_NONE = 0, ZW_EDIT_CHORD_OWNED = 1 };
// P0e: the accelerator a standard Edit selector arrived with (its NSMenuItem's key equivalent), for the application's command
// fallback when no native text field owns the selector. UTF-8, NUL terminated (at most one code point); empty = none.
typedef struct zw_edit_key {
    uint32_t mods;  // shift 1, control 2, alt 4, command 8
    char key[8];
} zw_edit_key;
// A rectangle in view points, origin top left of the view.
typedef struct zw_rect { float x, y, w, h; } zw_rect;
enum { ZW_TEXT_ROLE_LEGACY = 0, ZW_TEXT_ROLE_LINK = 1, ZW_TEXT_ROLE_BUTTON = 2, ZW_TEXT_ROLE_TEXT = 3 };

// One link child of a rich text element (text links slice 4b): which node and link it is, its text and href (UTF-8, not NUL-terminated), and its rectangles.
typedef struct zw_link {
    uint32_t node_index, node_generation, link_index;
    uint32_t table_generation; // the generation stamp of the node's link table the entry was read from (link_table.zig): a press carries it
    uint32_t child_index, child_generation, stable_id, role; // role: 0 legacy, 1 link, 2 button
    uint32_t enabled; // disabled fragments remain visible to accessibility but cannot be activated
    const char *label; uint32_t label_bytes;
    const char *href; uint32_t href_bytes;
    const char *description; uint32_t description_bytes;
    uint32_t rect_count;
    const zw_rect *rects; // rect_count rectangles, view points, origin top left
    uint32_t has_activation; float activation_x, activation_y; // verified point in all content clips
} zw_link;
typedef void (*zw_link_sink)(void *sink_user, const zw_link *link);

// One node element of the window's accessibility tree (R8d, core/ax_elements.zig maps the R8c record to it). `element` is the stable id of the node's element
// while the node is in the tree (never reused in a window); `parent` the element id of the nearest semantic ancestor (0: a top-level node, the view is its parent).
// `role`/`subrole` are NUL-terminated static NSAccessibility role strings ("" for no subrole); `label`/`value` UTF-8, not NUL-terminated, borrowed until the sink
// returns. `value_kind`: 0 none, 1 `value` is the AXValue string, 2 `number` is the AXValue number. `expanded`: 0 not expandable, 1 collapsed, 2 expanded.
// `frame` is in view points, origin top left, already projected through the node's transform chain and scroll offsets.
enum { ZW_AX_FOCUSED = 1, ZW_AX_FOCUSABLE = 2, ZW_AX_OFFSCREEN = 4, ZW_AX_ENABLED = 8, ZW_AX_SELECTED = 16 };
enum { ZW_AX_ACTION_PRESS = 1, ZW_AX_ACTION_FOCUS = 2 };
typedef struct zw_ax_node {
    uint32_t node_index, node_generation;
    uint32_t element, parent;
    const char *role, *subrole;
    const char *label; uint32_t label_bytes;
    const char *value; uint32_t value_bytes;
    uint32_t value_kind, flags, expanded;
    double number;
    zw_rect frame;
    uint32_t sel_loc, sel_len; // selectable text (input v22): the selected UTF-16 range of the element's text; sel_loc ZW_NO_RANGE: none
    // observe v35: AXIndex of a set member or table row (-1: none), a cell's 0-based row and column (-1: none), a table's AXRowCount / AXColumnCount (0: none),
    // and the element ids of the aria-controls targets (AXLinkedUIElements), `linked_count` of them, valid for the sink call only.
    int32_t index, row, col;
    uint32_t row_count, col_count, linked_count;
    const uint32_t *linked;
} zw_ax_node;
_Static_assert(sizeof(zw_ax_node) == 136, "zw_ax_node layout");

// LX13: extended per-node metadata and live admission for non-AppKit accessibility bridges (AT-SPI2). Strings borrow until the next call.
enum {
    ZW_AX_TEXT_SET_CARET = 1,
    ZW_AX_TEXT_SET_SELECTION = 2,
    ZW_AX_TEXT_REMOVE_SELECTION = 3,
    ZW_AX_TEXT_EXTENTS = 4,
    ZW_AX_TEXT_OFFSET_AT_POINT = 5,
};
typedef struct zw_ax_detail {
    const char *description;
    const char *test_id;
    const char *text;
    uint32_t description_bytes, test_id_bytes, text_bytes;
    uint32_t neutral_role, atspi_role, sem_role, states, ax_flags, tree_order;
    float range_min, range_max, range_now, range_step;
    uint32_t caret16, sel_anchor16, sel_focus16, has_selection;
    uint32_t labelled_by_count, described_by_count;
    uint32_t labelled_by[8], described_by[8];
    uint8_t live, pressed, checked, admit_press;
    uint8_t admit_focus, has_range, is_text, is_editable;
    uint8_t is_modal, visible, window_active, reserved0;
} zw_ax_detail;
typedef struct zw_ax_text_reply {
    zw_rect rect;
    uint32_t a, b, accepted, reserved;
} zw_ax_text_reply;
typedef void (*zw_ax_sink)(void *sink_user, const zw_ax_node *node);
// An element left the tree (its node was released, hidden by aria-hidden or lost its semantics): the shim invalidates it.
typedef void (*zw_ax_drop)(void *sink_user, uint32_t element);

typedef struct zw_host {
    void *user;
    // Main thread: the display link fired. It only fires while unpaused.
    void (*on_frame)(void *user);  // (the link's timestamps are read with zw_tick_times; the callback itself takes none)
    // Main thread: the drawable size (pixels), backing scale or the content view changed; `live` is nonzero while the user
    // is dragging a window edge (presentsWithTransaction is on: draw synchronously and present with ZR_MTL_PRESENT_TRANSACTION).
    void (*on_resize)(void *user, uint32_t w_px, uint32_t h_px, float scale, int live);
    // Main thread: the user (or zw_request_close) asked to close the window. Nothing is hidden or destroyed: what closing means is the
    // host's policy (it may keep the window, or call zw_hide / zw_destroy).
    void (*on_close)(void *user);
    // Main thread: the window's visibility (occlusion state) or Space changed; query zw_window_state.
    void (*on_visibility)(void *user);
    // Main thread: a mouse or key NSEvent reached the content view.
    void (*on_input)(void *user, const zw_input *input);
    void (*on_wheel)(void *user, const zw_wheel *event);
    // Main thread: the window's frame (moved, resized), scale, key or main status, full screen, minimized or zoomed state may have changed;
    // query zw_frame_state. May be called without a change.
    void (*on_state)(void *user);
    // ---- text input (T1f); all main thread, all callable at any time (they answer "nothing" without a focused field).
    uint32_t (*text_state)(void *user);
    // A key press while a field has the focus. `after_ime` nonzero: the input method declined the key (or it was composing and handed it back).
    uint32_t (*text_key)(void *user, const zw_input *input, int after_ime);
    // doCommandBySelector: (the selector's name with its colon). 1: the field performed it; 0: the key is the application's.
    int (*text_command)(void *user, const char *selector);
    // The standard Edit commands as responder actions (copy: ...). validate_only nonzero asks whether the command is enabled now. 1 yes / done, 0 no.
    int (*text_edit)(void *user, uint32_t cmd, int validate_only);
    void (*text_selected)(void *user, uint32_t *loc, uint32_t *len);
    // 1 and the range while composing, else 0.
    int (*text_marked)(void *user, uint32_t *loc, uint32_t *len);
    // The text of [loc, loc + len) of the document the input method sees: *utf8 / *bytes are borrowed until the next callback. 0: no such range.
    int (*text_substring)(void *user, uint32_t loc, uint32_t len, const char **utf8, uint32_t *bytes, uint32_t *actual_loc, uint32_t *actual_len);
    // insertText:replacementRange: and setMarkedText:selectedRange:replacementRange:. rloc ZW_NO_RANGE: no replacement range. 1 applied, 0 refused.
    int (*text_insert)(void *user, const char *utf8, uint32_t bytes, uint32_t rloc, uint32_t rlen);
    int (*text_mark)(void *user, const char *utf8, uint32_t bytes, uint32_t sloc, uint32_t slen, uint32_t rloc, uint32_t rlen);
    void (*text_unmark)(void *user);
    // The first line's rectangle of the range in view points. 0: unknown (the field was not painted yet).
    int (*text_rect)(void *user, uint32_t loc, uint32_t len, zw_rect *rect, uint32_t *actual_loc, uint32_t *actual_len);
    // The offset nearest to a view point (origin top left), ZW_NO_RANGE for none.
    uint32_t (*text_index)(void *user, float x, float y);
    // Extension AX visual line for a UTF-16 position; ZW_NO_RANGE if unavailable.
    uint32_t (*text_line)(void *user, uint32_t index);
    // P0e. A standard Edit selector (copy: ...) reached the application with no focused native field: the application's command
    // registry may own it. `key` is the menu item's key equivalent (empty when it has none), `source` is 0 (bar) or 1 (key
    // equivalent). validate_only asks whether a registered command is enabled now. 1: the command owns it (delivered unless
    // validate_only); 0: nothing does (the menu item is disabled).
    int (*edit_fallback)(void *user, uint32_t cmd, const zw_edit_key *key, uint32_t source, int validate_only);
    // P0e. A Command chord reached the content view's key-equivalent stage while a native text field has the focus, BEFORE the
    // application menu is offered it. Narrow on purpose: only the standard Edit chords (C/X/V/A, Z, Shift+Z; resolved from the
    // typed character first and the ANSI position as fallback) are considered, never typing or navigation. 1: the field owns the
    // chord (it was performed, or owned but unavailable, e.g. an empty undo) and the view consumes it; 0: not the field's.
    uint32_t (*edit_chord)(void *user, const zw_input *input);
    // ZW1. Main thread: a left press (button 0) at view points (x, y), origin top left, is in a window-drag region of the window's tree (not an
    // interactive child of one). 1: the shim moves the window with the press (or, on a double click, performs the system action) and the press
    // is not delivered to on_input; 0: the press is the application's. NULL: no drag regions.
    uint32_t (*window_drag)(void *user, float x, float y);
    // OS drag and drop onto a view (docs/decisions/dnd.md). All main thread, view points (origin top left), both optional (NULL: the window
    // is no destination). drop_update: the drag carrying `kinds` (ZW_DROP_FILES 1 | ZW_DROP_IMAGE 2) is at (x, y); 1 when a drop target there
    // accepts every kind (the view answers Copy), 0 otherwise. drop_leave: the drag left, ended or was refused (idempotent). drop_perform:
    // the drop at (x, y) with `count` items {u32 kind, u32 length, bytes} (`len` bytes, borrowed for the call, complete and validated by
    // the shim: files are strict local file URL paths, images are PNG with a checked header); 1 when the host took (copied) the drop.
    uint32_t (*drop_update)(void *user, float x, float y, uint32_t kinds);
    void (*drop_leave)(void *user);
    uint32_t (*drop_perform)(void *user, float x, float y, uint32_t kinds, uint32_t count, const uint8_t *items, uint32_t len);
    // The key route. The view translates an NSEvent into a zw_input (key code, modifiers, characters, charactersIgnoringModifiers) and asks the
    // host which of the routing steps takes it; EVERY routing decision (composition guard, the field's Edit chords, text owner, consumed marks,
    // the command registry) is the host's, in one function the headless test window calls too (window.zig Window.routeKey). `input` may be
    // written (flags). The two steps only AppKit can take come in `platform`. The answer is a packed uint32: consumed (byte 0, 1: nothing
    // more happens with the event; for performKeyEquivalent: it is the return value), outcome (byte 1, ZW_KR_OUTCOME_*), handler (byte 2, ZW_KR_HANDLER_*), menu flag (byte 3), values the
    // view hands to the key trace ring unchanged.
    // `host` is this very table (the registered copy): the route calls its text_state, text_key, edit_chord and on_input.
    uint32_t (*key_route)(void *user, uint32_t phase, zw_input *input, const zw_key_platform *platform, const struct zw_host *host);
    // Text links slice 4b. Main thread. Calls `sink(sink_user, link)` once for every link child of rich text in the window's tree (the AXLink children of the view),
    // with the rectangles in view points (origin top left); the strings and rectangles are borrowed until the sink returns. NULL: no links.
    void (*links)(void *user, zw_link_sink sink, void *sink_user);
    // Text links slice 4b. Main thread. The AXPress of link `link_index` of the node (index, generation) made against link table generation `table_generation`: the
    // application activates it as it does Enter on that stop. 1: delivered, 0: the node or link is gone, or the table was replaced since the element was made. NULL: no links.
    int (*link_press)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t table_generation, uint32_t link_index);
    // R8d. Main thread. Calls `sink` once per node of the window's accessibility tree (parents before children, hidden subtrees left out) of the last committed
    // frame, then `drop` for every element that is no longer in it. The first call turns the per-frame change check on for this window. NULL: no node elements.
    void (*ax_nodes)(void *user, zw_ax_sink sink, zw_ax_drop drop, void *sink_user);
    // R8d. Main thread. ZW_AX_ACTION_PRESS: the AXPress of node (index, generation), delivered as a `press` event; ZW_AX_ACTION_FOCUS: AXFocused = true, a
    // `focus` request. 1: done, 0: the node is gone, hidden, not focusable or refuses it. NULL: no node elements.
    int (*ax_action)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t action);
    // Input v13. Main thread: a trackpad pinch step (magnifyWithEvent:) reached the content view. NULL: pinch is not delivered.
    void (*on_magnify)(void *user, const zw_magnify *event);
    // Main thread: ask whether the current selection owns the point, or copy it after revalidating. View points, origin top left. `owner`
    // (may be NULL) receives the window node's index and generation when it answers 1 (the selection menu's owner in the modal listing).
    int (*selection_menu)(void *user, float x, float y, int copy, uint32_t *owner);
    // Main thread: AXPress of an exact published interactive text identity. Returns 1 only when admitted to the critical event stream.
    int (*text_run_press)(void *user, uint32_t owner_index, uint32_t owner_generation, uint32_t child_index, uint32_t child_generation, uint32_t revision, uint32_t stable_id);
    // LX8f. Main thread: 1 when a touch pan at view points (x, y) by (dx, dy) would scroll a container there (a backend that emulates the
    // pointer with touch turns the press into a scroll). NULL: no touch pans. AppKit never asks.
    uint32_t (*touch_pans)(void *user, float x, float y, float dx, float dy);
    // LX10a. Main thread: the committed text around the selection in bytes (ZW_TB_FIT or ZW_TB_COVER, see zw_text_bytes). 1 and `*out`;
    // 0: no active text owner, a secure field, a composition shown (COVER), an unknown mode or before_bytes + after_bytes over
    // ZW_TB_MAX_BYTES. An attached surface is answered from its text_selected / text_marked / text_substring. NULL: not offered. AppKit never asks.
    int (*text_bytes)(void *user, uint32_t before_bytes, uint32_t after_bytes, uint32_t mode, zw_text_bytes *out);
    // LX10b. Main thread: the identity of the focused text owner that accepts input (a native field that is not read-only, or an attached
    // surface), nonzero and different for another owner or the same node made again; 0 when none has the focus. `*flags` (ZW_TO_*) is set
    // for a nonzero answer. NULL: not offered. AppKit never asks.
    uint64_t (*text_owner)(void *user, uint32_t *flags);
    // LX13. Main thread: extended per-node accessibility metadata and text operations for AT-SPI2. Optional: AppKit never asks.
    int (*ax_detail)(void *user, uint32_t node_index, uint32_t node_generation, zw_ax_detail *out);
    int (*ax_text_op)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t op, uint32_t a, uint32_t b, float x, float y, zw_ax_text_reply *out);
    // W2-1. Main thread: queries the drop target at view points (x, y) (accept bitmask and registered custom type C strings), while also
    // updating native dropAutoscroll hover tracking. Optional: 0 when no drop target accepts there.
    uint32_t (*drop_target_info)(void *user, float x, float y, const char *const **custom_types, uint32_t *custom_count);
    // W2-2. Main thread: trackpad rotation step and raw touch event delivery. Optional.
    void (*on_rotate)(void *user, const zw_rotate *event);
    void (*on_touch)(void *user, const zw_touch *event);
    // W2-5. Main thread: returns 1 iff topmost hit node at view points (x, y) is a live visible unfrozen `<WebView>`.
    uint32_t (*webview_hit)(void *user, float x, float y);
    // W2-5. Main thread: returns native `ZrWebView *` bridge for `(node_index, node_generation)`, or NULL.
    void *(*webview_ax_child)(void *user, uint32_t node_index, uint32_t node_generation);
    // AppKit only: delivers this secondary up instead of on_input. Returns 1 if logically admitted, 0 if refused.
    int (*on_secondary_up)(void *user, const zw_input *input);
} zw_host;

enum { ZW_OK = 0, ZW_FAILED = -1, ZW_UNAVAILABLE = -2, ZW_FULL = -3, ZW_STALE = -4, ZW_TIMEOUT = -5 };

// Text-input synthesis and query kinds of the test hooks (zw_text_synth / zw_text_query of a backend; window.zig `TextSynth`, `TextQuery`).
enum { ZW_TXS_SET_MARKED = 1, ZW_TXS_INSERT = 2, ZW_TXS_UNMARK = 3, ZW_TXS_DO_COMMAND = 4, ZW_TXS_SECURE_API = 6, ZW_TXS_INPUT_SOURCE = 7, ZW_TXS_KEY_STATE = 8 };
enum { ZW_TXQ_SELECTED = 1, ZW_TXQ_MARKED = 2, ZW_TXQ_HAS_MARKED = 3, ZW_TXQ_SUBSTRING = 4, ZW_TXQ_FIRST_RECT = 5, ZW_TXQ_FIRST_RECT_VIEW = 6, ZW_TXQ_INDEX = 7, ZW_TXQ_SECURE = 8, ZW_TXQ_CURSOR = 9, ZW_TXQ_FIRST_RESPONDER = 10, ZW_TXQ_DISCARDS = 11, ZW_TXQ_INPUT_METHOD = 13 };

// The inspector's batch automation records (zw_inspect_drag_now, zw_inspect_scroll_now; inspect_actions.zig `Point`, `ScrollEvent`).
typedef struct zw_inspect_point { float x, y; } zw_inspect_point;
typedef struct zw_inspect_scroll { float delta_x, delta_y; uint32_t precise, phase, momentum_phase; } zw_inspect_scroll;
_Static_assert(sizeof(zw_inspect_point) == 8 && _Alignof(zw_inspect_point) == 4, "zw_inspect_point layout");
_Static_assert(sizeof(zw_inspect_scroll) == 20 && _Alignof(zw_inspect_scroll) == 4, "zw_inspect_scroll layout");

// The inspector's key-routing ring: its capacity, values and record (inspect_keys.zig `KeyRecord`).
#define ZW_KR_CAP 64
// Event kinds (what AppKit delivered).
#define ZW_KR_EVENT_KEY_DOWN 1
#define ZW_KR_EVENT_KEY_UP 2
#define ZW_KR_EVENT_FLAGS_CHANGED 3
#define ZW_KR_EVENT_PERFORM_KEY_EQUIVALENT 4
// Outcomes: done = consumed by the window's handlers, forward = delivered to the application (or left to AppKit), refused = not accepted
// (window not ready), ignored = a physical event the test-input window does not take.
#define ZW_KR_OUTCOME_DONE 1
#define ZW_KR_OUTCOME_FORWARD 2
#define ZW_KR_OUTCOME_REFUSED 3
#define ZW_KR_OUTCOME_IGNORED 4
// Handlers: who consumed the event (none when nothing did).
#define ZW_KR_HANDLER_NONE 0
#define ZW_KR_HANDLER_APPLICATION 1
#define ZW_KR_HANDLER_FIELD 2
#define ZW_KR_HANDLER_SURFACE 3
#define ZW_KR_HANDLER_INPUT_METHOD 4
#define ZW_KR_HANDLER_MENU 5
#define ZW_KR_HANDLER_EDIT_CHORD 6
#define ZW_KR_HANDLER_COMPOSITION 7
// Flags.
#define ZW_KR_FLAG_SYNTHETIC 1
#define ZW_KR_FLAG_MENU_EQUIVALENT 2

// One ring record, mirrored by `KeyRecord` in inspect_keys.zig (48 bytes). `chars` is the UTF-8 characters of the event, cut to 16 bytes
// on a character boundary; `chars_len` is its length. `window` (inspect v11) is the zw_id of the window whose view routed the event (0: none).
typedef struct zw_key_rec {
    uint64_t seq;
    uint32_t modifiers;
    uint16_t key_code;
    uint8_t event;
    uint8_t outcome;
    uint8_t handler;
    uint8_t flags;
    uint8_t chars_len;
    char chars[16];
    uint64_t window;
} zw_key_rec;

#endif
