// Portable window backend records and callback ABI (copy of platform_macos/c/window_abi.h
// so pkg/platform_windows stays strictly self-contained with package-relative include_dirs).
#ifndef ZROWUI_WINDOW_ABI_H
#define ZROWUI_WINDOW_ABI_H
#include <stdint.h>
#include <stddef.h>

typedef uint64_t zw_id;  // {generation:32 (never 0), slot:32}; 0 is never a window
enum { ZW_MAX_WINDOWS = 64 };

typedef struct zw_params {
    float width, height;
    float x, y;
    uint32_t has_position;
    float min_w, min_h;
    float max_w, max_h;
    uint32_t style;          // titled 1, closable 2, miniaturizable 4, resizable 8, full-size content 16
    uint32_t bg_rgb;         // r | g << 8 | b << 16
    uint32_t capture;
    uint32_t live_probe;
    uint32_t test_input;
    uint32_t automation;
    const char *title;       // UTF-8, NUL terminated
    uint32_t has_traffic;
    float traffic_x, traffic_y;
    uint32_t appearance;     // 0 system, 1 light, 2 dark
    uint32_t vibrancy_material; // 0 sidebar, 1 hudWindow, 2 popover, 3 underWindowBackground, 4 menu
    uint32_t initial_state;  // ZW_INITIAL_*
} zw_params;
enum { ZW_MIN_SIDE = 64 };
enum { ZW_INITIAL_NORMAL = 0, ZW_INITIAL_ZOOMED = 1, ZW_INITIAL_MINIMIZED = 2, ZW_INITIAL_FULLSCREEN = 3 };

enum {
    ZW_CHG_TITLE = 1,
    ZW_CHG_SIZE = 2,
    ZW_CHG_POSITION = 4,
    ZW_CHG_LIMITS = 8,
    ZW_CHG_STYLE = 16,
    ZW_CHG_BACKGROUND = 32,
    ZW_CHG_TRAFFIC = 64,
    ZW_CHG_APPEARANCE = 128,
    ZW_CHG_VIBRANCY_MATERIAL = 256
};

typedef struct zw_state {
    float x, y, w, h;
    float scale;
    uint32_t flags;          // key 1, main 2, fullscreen 4, minimized 8, zoomed 16, occluded 32
    float fx, fy, fw, fh;
    uint32_t display;
    float titlebar;
    float safe_top, safe_right, safe_bottom, safe_left;
    float keyboard_height;
} zw_state;

typedef struct zw_chrome {
    float x, y, w, h;
    float titlebar;
    uint32_t flags;
} zw_chrome;
enum { ZW_CHROME_BUTTONS_VISIBLE = 1 };

typedef struct zw_display {
    uint32_t id;
    float x, y, w, h;
    float scale;
} zw_display;

enum {
    ZW_IN_DOWN = 1,
    ZW_IN_UP = 2,
    ZW_IN_MOVE = 3,
    ZW_IN_EXIT = 4,
    ZW_IN_KEY_DOWN = 5,
    ZW_IN_KEY_UP = 6,
    ZW_IN_CANCEL = 7,
    ZW_IN_POINTER_CANCEL = 8,
    ZW_IN_POINTER_INTERRUPT = 9,
    ZW_IN_POINTER_BUTTON_CANCEL = 10
};

typedef struct zw_input {
    uint32_t kind;
    uint32_t button;
    float x, y;
    uint32_t modifiers;      // shift 1, control 2, alt 4, meta/win 8
    uint32_t keycode;
    uint32_t repeat;
    uint32_t click_count;
    uint64_t timestamp_ns;
    char chars[16];
    char plain[16];
    uint32_t flags;
    uint32_t provenance;
    uint32_t move_kind;
    uint32_t pointer_type;
} zw_input;
enum { ZW_INPUT_UNKNOWN = 0, ZW_INPUT_SCRIPTED = 1 };
enum { ZW_MOVE_UNKNOWN = 0, ZW_MOVE_ORDINARY = 1, ZW_MOVE_PRIMARY_DRAG = 2, ZW_MOVE_OTHER_DRAG = 3 };
enum { ZW_POINTER_MOUSE = 0, ZW_POINTER_TOUCH = 1, ZW_POINTER_PEN = 2 };
_Static_assert(sizeof(zw_input) == 88 && offsetof(zw_input, provenance) == 76 && offsetof(zw_input, move_kind) == 80 && offsetof(zw_input, pointer_type) == 84, "zw_input layout");

enum { ZW_INF_FROM_TEXT_FIELD = 1, ZW_INF_BEFORE_TEXT = 2, ZW_INF_NO_KEY = 4 };

typedef struct zw_wheel {
    float x, y, dx, dy;
    uint32_t modifiers, flags;
    uint64_t timestamp_ns;
    uint32_t phase, momentum_phase;
} zw_wheel;
enum { ZW_WHEEL_PRECISE = 1 };

typedef struct zw_magnify {
    float x, y, magnification;
    uint32_t modifiers;
    uint64_t timestamp_ns;
    uint32_t phase, reserved;
} zw_magnify;
enum {
    ZW_WHEEL_BEGAN = 1,
    ZW_WHEEL_STATIONARY = 2,
    ZW_WHEEL_CHANGED = 4,
    ZW_WHEEL_ENDED = 8,
    ZW_WHEEL_CANCELLED = 16,
    ZW_WHEEL_MAY_BEGIN = 32
};
_Static_assert(sizeof(zw_wheel) == 40 && _Alignof(zw_wheel) == 8, "zw_wheel layout");
_Static_assert(sizeof(zw_magnify) == 32 && _Alignof(zw_magnify) == 8 && offsetof(zw_magnify, timestamp_ns) == 16 && offsetof(zw_magnify, phase) == 24, "zw_magnify layout");
_Static_assert(offsetof(zw_wheel, modifiers) == 16 && offsetof(zw_wheel, timestamp_ns) == 24 &&
               offsetof(zw_wheel, phase) == 32 && offsetof(zw_wheel, momentum_phase) == 36, "zw_wheel offsets");

typedef struct zw_rotate {
    float x, y, rotation, velocity;
    uint32_t modifiers, phase;
    uint64_t timestamp_ns;
} zw_rotate;
_Static_assert(sizeof(zw_rotate) == 32 && _Alignof(zw_rotate) == 8 && offsetof(zw_rotate, timestamp_ns) == 24, "zw_rotate layout");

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

enum {
    ZW_SYNTH_DOWN = 1,
    ZW_SYNTH_UP = 2,
    ZW_SYNTH_MOVE = 3,
    ZW_SYNTH_EXIT = 4,
    ZW_SYNTH_KEY_DOWN = 5,
    ZW_SYNTH_KEY_UP = 6,
    ZW_SYNTH_FLAGS = 7
};
enum { ZW_SYNTH_NO_KEY = 0xFFFF };
typedef struct zw_synth {
    uint32_t kind, button, modifiers, keycode;
    float x, y;
    uint32_t repeat;
    char chars[20];
} zw_synth;

enum { ZW_NO_RANGE = 0xFFFFFFFFu };
enum { ZW_TS_ACTIVE = 1, ZW_TS_COMPOSING = 2, ZW_TS_SECURE = 4, ZW_TS_SURFACE = 8 };
enum { ZW_TB_FIT = 0, ZW_TB_COVER = 1, ZW_TB_MAX_BYTES = 4000 };

typedef struct zw_text_bytes {
    uint32_t loc16, len16;
    uint32_t cursor_byte, anchor_byte;
    const char *utf8;
    uint32_t bytes;
} zw_text_bytes;
enum { ZW_TO_MULTILINE = 1 };

enum { ZW_ROUTE_NONE = 0, ZW_ROUTE_DONE = 1, ZW_ROUTE_FORWARD = 2, ZW_ROUTE_IME = 3 };
enum { ZW_KEY_PHASE_EQUIVALENT = 0, ZW_KEY_PHASE_DOWN = 1, ZW_KEY_PHASE_UP = 2, ZW_KEY_PHASE_FLAGS = 3, ZW_KEY_PHASE_PRESS = 4 };
#define ZW_KEY_CONSUMED(r) ((r) & 0xffu)
#define ZW_KEY_OUTCOME(r) (((r) >> 8) & 0xffu)
#define ZW_KEY_HANDLER(r) (((r) >> 16) & 0xffu)
#define ZW_KEY_MENU(r) (((r) >> 24) & 0xffu)

enum { ZW_IME_DORMANT = 2 };
typedef struct zw_key_platform {
    void *user;
    int (*menu)(void *user, const zw_input *input);
    int (*ime)(void *user, const zw_input *input);
} zw_key_platform;

enum { ZW_EDIT_COPY = 1, ZW_EDIT_CUT = 2, ZW_EDIT_PASTE = 3, ZW_EDIT_SELECT_ALL = 4, ZW_EDIT_UNDO = 5, ZW_EDIT_REDO = 6 };
enum { ZW_EDIT_CHORD_NONE = 0, ZW_EDIT_CHORD_OWNED = 1 };

typedef struct zw_edit_key {
    uint32_t mods;
    char key[8];
} zw_edit_key;

typedef struct zw_rect { float x, y, w, h; } zw_rect;
enum { ZW_TEXT_ROLE_LEGACY = 0, ZW_TEXT_ROLE_LINK = 1, ZW_TEXT_ROLE_BUTTON = 2, ZW_TEXT_ROLE_TEXT = 3 };

typedef struct zw_link {
    uint32_t node_index, node_generation, link_index;
    uint32_t table_generation;
    uint32_t child_index, child_generation, stable_id, role;
    uint32_t enabled;
    const char *label; uint32_t label_bytes;
    const char *href; uint32_t href_bytes;
    const char *description; uint32_t description_bytes;
    uint32_t rect_count;
    const zw_rect *rects;
    uint32_t has_activation; float activation_x, activation_y;
} zw_link;
typedef void (*zw_link_sink)(void *sink_user, const zw_link *link);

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
    uint32_t sel_loc, sel_len;
    int32_t index, row, col;
    uint32_t row_count, col_count, linked_count;
    const uint32_t *linked;
} zw_ax_node;
_Static_assert(sizeof(zw_ax_node) == 136, "zw_ax_node layout");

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
typedef void (*zw_ax_drop)(void *sink_user, uint32_t element);

typedef struct zw_host {
    void *user;
    void (*on_frame)(void *user);
    void (*on_resize)(void *user, uint32_t w_px, uint32_t h_px, float scale, int live);
    void (*on_close)(void *user);
    void (*on_visibility)(void *user);
    void (*on_input)(void *user, const zw_input *input);
    void (*on_wheel)(void *user, const zw_wheel *event);
    void (*on_state)(void *user);
    uint32_t (*text_state)(void *user);
    uint32_t (*text_key)(void *user, const zw_input *input, int after_ime);
    int (*text_command)(void *user, const char *selector);
    int (*text_edit)(void *user, uint32_t cmd, int validate_only);
    void (*text_selected)(void *user, uint32_t *loc, uint32_t *len);
    int (*text_marked)(void *user, uint32_t *loc, uint32_t *len);
    int (*text_substring)(void *user, uint32_t loc, uint32_t len, const char **utf8, uint32_t *bytes, uint32_t *actual_loc, uint32_t *actual_len);
    int (*text_insert)(void *user, const char *utf8, uint32_t bytes, uint32_t rloc, uint32_t rlen);
    int (*text_mark)(void *user, const char *utf8, uint32_t bytes, uint32_t sloc, uint32_t slen, uint32_t rloc, uint32_t rlen);
    void (*text_unmark)(void *user);
    int (*text_rect)(void *user, uint32_t loc, uint32_t len, zw_rect *rect, uint32_t *actual_loc, uint32_t *actual_len);
    uint32_t (*text_index)(void *user, float x, float y);
    uint32_t (*text_line)(void *user, uint32_t index);
    int (*edit_fallback)(void *user, uint32_t cmd, const zw_edit_key *key, uint32_t source, int validate_only);
    uint32_t (*edit_chord)(void *user, const zw_input *input);
    uint32_t (*window_drag)(void *user, float x, float y);
    uint32_t (*drop_update)(void *user, float x, float y, uint32_t kinds);
    void (*drop_leave)(void *user);
    uint32_t (*drop_perform)(void *user, float x, float y, uint32_t kinds, uint32_t count, const uint8_t *items, uint32_t len);
    uint32_t (*key_route)(void *user, uint32_t phase, zw_input *input, const zw_key_platform *platform, const struct zw_host *host);
    void (*links)(void *user, zw_link_sink sink, void *sink_user);
    int (*link_press)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t table_generation, uint32_t link_index);
    void (*ax_nodes)(void *user, zw_ax_sink sink, zw_ax_drop drop, void *sink_user);
    int (*ax_action)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t action);
    void (*on_magnify)(void *user, const zw_magnify *event);
    int (*selection_menu)(void *user, float x, float y, int copy, uint32_t *owner);
    int (*text_run_press)(void *user, uint32_t owner_index, uint32_t owner_generation, uint32_t child_index, uint32_t child_generation, uint32_t revision, uint32_t stable_id);
    uint32_t (*touch_pans)(void *user, float x, float y, float dx, float dy);
    int (*text_bytes)(void *user, uint32_t before_bytes, uint32_t after_bytes, uint32_t mode, zw_text_bytes *out);
    uint64_t (*text_owner)(void *user, uint32_t *flags);
    int (*ax_detail)(void *user, uint32_t node_index, uint32_t node_generation, zw_ax_detail *out);
    int (*ax_text_op)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t op, uint32_t a, uint32_t b, float x, float y, zw_ax_text_reply *out);
    uint32_t (*drop_target_info)(void *user, float x, float y, const char *const **custom_types, uint32_t *custom_count);
    void (*on_rotate)(void *user, const zw_rotate *event);
    void (*on_touch)(void *user, const zw_touch *event);
    uint32_t (*webview_hit)(void *user, float x, float y);
    void *(*webview_ax_child)(void *user, uint32_t node_index, uint32_t node_generation);
    int (*on_secondary_up)(void *user, const zw_input *input);
} zw_host;

enum { ZW_OK = 0, ZW_FAILED = -1, ZW_UNAVAILABLE = -2, ZW_FULL = -3, ZW_STALE = -4, ZW_TIMEOUT = -5 };
enum { ZW_TXS_SET_MARKED = 1, ZW_TXS_INSERT = 2, ZW_TXS_UNMARK = 3, ZW_TXS_DO_COMMAND = 4, ZW_TXS_SECURE_API = 6, ZW_TXS_INPUT_SOURCE = 7, ZW_TXS_KEY_STATE = 8 };
enum { ZW_TXQ_SELECTED = 1, ZW_TXQ_MARKED = 2, ZW_TXQ_HAS_MARKED = 3, ZW_TXQ_SUBSTRING = 4, ZW_TXQ_FIRST_RECT = 5, ZW_TXQ_FIRST_RECT_VIEW = 6, ZW_TXQ_INDEX = 7, ZW_TXQ_SECURE = 8, ZW_TXQ_CURSOR = 9, ZW_TXQ_FIRST_RESPONDER = 10, ZW_TXQ_DISCARDS = 11, ZW_TXQ_INPUT_METHOD = 13 };

typedef struct zw_inspect_point { float x, y; } zw_inspect_point;
typedef struct zw_inspect_scroll { float delta_x, delta_y; uint32_t precise, phase, momentum_phase; } zw_inspect_scroll;
_Static_assert(sizeof(zw_inspect_point) == 8 && _Alignof(zw_inspect_point) == 4, "zw_inspect_point layout");
_Static_assert(sizeof(zw_inspect_scroll) == 20 && _Alignof(zw_inspect_scroll) == 4, "zw_inspect_scroll layout");

#define ZW_KR_CAP 64
#define ZW_KR_EVENT_KEY_DOWN 1
#define ZW_KR_EVENT_KEY_UP 2
#define ZW_KR_EVENT_FLAGS_CHANGED 3
#define ZW_KR_EVENT_PERFORM_KEY_EQUIVALENT 4
#define ZW_KR_OUTCOME_DONE 1
#define ZW_KR_OUTCOME_FORWARD 2
#define ZW_KR_OUTCOME_REFUSED 3
#define ZW_KR_OUTCOME_IGNORED 4
#define ZW_KR_HANDLER_NONE 0
#define ZW_KR_HANDLER_APPLICATION 1
#define ZW_KR_HANDLER_FIELD 2
#define ZW_KR_HANDLER_SURFACE 3
#define ZW_KR_HANDLER_INPUT_METHOD 4
#define ZW_KR_HANDLER_MENU 5
#define ZW_KR_HANDLER_EDIT_CHORD 6
#define ZW_KR_HANDLER_COMPOSITION 7
#define ZW_KR_FLAG_SYNTHETIC 1
#define ZW_KR_FLAG_MENU_EQUIVALENT 2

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
