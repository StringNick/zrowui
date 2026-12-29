#ifndef __wasm__
#include "ui_host_shim.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// Provided by pkg/platform_macos/c/loop.m, pkg/platform_windows/c/win_loop.c or linux_windows.c
// (no-op returning -1 when no loop is running).
#if defined(__APPLE__)
extern int zl_wake(void);
static inline int zui_platform_wake(void) { return zl_wake(); }
#elif defined(_WIN32)
extern int32_t zwb_loop_wake(void);
static inline int zui_platform_wake(void) { return (int)zwb_loop_wake(); }
#elif defined(__linux__) && !defined(__ANDROID__)
extern int32_t zui_lx_wake(void);
static inline int zui_platform_wake(void) { return (int)zui_lx_wake(); }
#else
static inline int zui_platform_wake(void) { return 0; }
#endif

// Exact mirror of `zw_input` (88 bytes) from `pkg/platform_macos/c/window_abi.h`.
typedef struct zui_zw_input {
    uint32_t kind;
    uint32_t button;
    float x, y;
    uint32_t modifiers;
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
} zui_zw_input;

// Exact mirror of `zw_wheel` (40 bytes) from `pkg/platform_macos/c/window_abi.h`.
typedef struct zui_zw_wheel {
    float x, y, dx, dy;
    uint32_t modifiers, flags;
    uint64_t timestamp_ns;
    uint32_t phase, momentum_phase;
} zui_zw_wheel;

// Exact mirror of `zw_magnify` (32 bytes) from `pkg/platform_macos/c/window_abi.h`.
typedef struct zui_zw_magnify {
    float x, y, magnification;
    uint32_t modifiers;
    uint64_t timestamp_ns;
    uint32_t phase, reserved;
} zui_zw_magnify;

typedef struct zui_zw_rect {
    float x, y, w, h;
} zui_zw_rect;

typedef struct zui_zw_key_platform {
    void *user;
    int (*menu)(void *user, const zui_zw_input *input);
    int (*ime)(void *user, const zui_zw_input *input);
} zui_zw_key_platform;

// Exact mirror of `zw_ax_node` (144 bytes) from `pkg/platform_macos/c/window_abi.h`.
typedef struct zui_zw_ax_node {
    uint32_t node_index, node_generation;
    uint32_t element, parent;
    const char *role, *subrole;
    const char *label; uint32_t label_bytes;
    const char *value; uint32_t value_bytes;
    uint32_t value_kind, flags, expanded;
    double number;
    zui_zw_rect frame;
    uint32_t sel_loc, sel_len;
    int32_t index, row, col;
    uint32_t row_count, col_count, linked_count;
    const uint32_t *linked;
} zui_zw_ax_node;

typedef void (*zui_zw_ax_sink)(void *sink_user, const zui_zw_ax_node *node);
typedef void (*zui_zw_ax_drop)(void *sink_user, uint32_t element);

_Static_assert(sizeof(zui_zw_input) == 88, "zui_zw_input must match zw_input");
_Static_assert(sizeof(zui_zw_wheel) == 40, "zui_zw_wheel must match zw_wheel");
_Static_assert(sizeof(zui_zw_ax_node) == 136, "zui_zw_ax_node must match zw_ax_node");

// Exact mirror of `zw_host` slots 0..45 from `pkg/platform_macos/c/window_abi.h`.
typedef struct zui_zw_host {
    void *user;                                                                                                          // 0
    void (*on_frame)(void *user);                                                                                        // 1
    void (*on_resize)(void *user, uint32_t w_px, uint32_t h_px, float scale, int live);                                  // 2
    void (*on_close)(void *user);                                                                                        // 3
    void (*on_visibility)(void *user);                                                                                   // 4
    void (*on_input)(void *user, const zui_zw_input *input);                                                             // 5
    void (*on_wheel)(void *user, const zui_zw_wheel *event);                                                             // 6
    void (*on_state)(void *user);                                                                                        // 7
    uint32_t (*text_state)(void *user);                                                                                  // 8
    uint32_t (*text_key)(void *user, const zui_zw_input *input, int after_ime);                                          // 9
    int (*text_command)(void *user, const char *selector);                                                               // 10
    int (*text_edit)(void *user, uint32_t cmd, int validate_only);                                                       // 11
    void (*text_selected)(void *user, uint32_t *loc, uint32_t *len);                                                     // 12
    int (*text_marked)(void *user, uint32_t *loc, uint32_t *len);                                                        // 13
    int (*text_substring)(void *user, uint32_t loc, uint32_t len, const char **utf8, uint32_t *bytes, uint32_t *al, uint32_t *an); // 14
    int (*text_insert)(void *user, const char *utf8, uint32_t bytes, uint32_t rloc, uint32_t rlen);                      // 15
    int (*text_mark)(void *user, const char *utf8, uint32_t bytes, uint32_t sloc, uint32_t slen, uint32_t rloc, uint32_t rlen); // 16
    void (*text_unmark)(void *user);                                                                                     // 17
    int (*text_rect)(void *user, uint32_t loc, uint32_t len, zui_zw_rect *rect, uint32_t *al, uint32_t *an);             // 18
    uint32_t (*text_index)(void *user, float x, float y);                                                                // 19
    uint32_t (*text_line)(void *user, uint32_t index);                                                                   // 20
    int (*edit_fallback)(void *user, uint32_t cmd, const void *key, uint32_t source, int validate_only);                  // 21
    void *edit_chord;                                                                                                    // 22
    void *window_drag;                                                                                                   // 23
    uint32_t (*drop_update)(void *user, float x, float y, uint32_t kinds);                                               // 24
    void (*drop_leave)(void *user);                                                                                      // 25
    uint32_t (*drop_perform)(void *user, float x, float y, uint32_t kinds, uint32_t count, const uint8_t *items, uint32_t len); // 26
    uint32_t (*key_route)(void *user, uint32_t phase, zui_zw_input *input, const zui_zw_key_platform *plat, const struct zui_zw_host *host); // 27
    void *links;                                                                                                         // 28
    void *link_press;                                                                                                    // 29
    void (*ax_nodes)(void *user, zui_zw_ax_sink sink, zui_zw_ax_drop drop, void *sink_user);                             // 30
    int (*ax_action)(void *user, uint32_t node_index, uint32_t node_generation, uint32_t action);                        // 31
    void (*on_magnify)(void *user, const zui_zw_magnify *event);                                                         // 32
    void *tail[27];                                                                                                      // 33..59
} zui_zw_host;

_Static_assert(offsetof(zui_zw_host, text_state) == 8u * sizeof(void *), "text_state slot mismatch");
_Static_assert(offsetof(zui_zw_host, key_route) == 27u * sizeof(void *), "key_route slot mismatch");
_Static_assert(offsetof(zui_zw_host, ax_nodes) == 30u * sizeof(void *), "ax_nodes slot mismatch");
_Static_assert(offsetof(zui_zw_host, ax_action) == 31u * sizeof(void *), "ax_action slot mismatch");
_Static_assert(offsetof(zui_zw_host, on_magnify) == 32u * sizeof(void *), "on_magnify slot mismatch");
_Static_assert(sizeof(zui_zw_magnify) == 32, "zui_zw_magnify must match zw_magnify");

enum {
    ZUI_NO_RANGE = 0xFFFFFFFFu,
    ZUI_TS_ACTIVE = 1u,
    ZUI_TS_COMPOSING = 2u,
    ZUI_KEY_PHASE_EQUIVALENT = 0u,
    ZUI_KEY_PHASE_DOWN = 1u,
    ZUI_KEY_PHASE_UP = 2u,
    ZUI_KEY_PHASE_FLAGS = 3u,
    ZUI_KEY_PHASE_PRESS = 4u,
    ZUI_KR_OUTCOME_DONE = 1u,
    ZUI_KR_OUTCOME_FORWARD = 2u,
    ZUI_KR_HANDLER_APPLICATION = 1u,
    ZUI_KR_HANDLER_INPUT_METHOD = 4u,
    ZUI_KR_HANDLER_MENU = 5u,
    ZUI_IME_DORMANT = 2,
    ZUI_MOD_CONTROL = 2u,
    ZUI_MOD_COMMAND = 8u,
    ZUI_POINTER_MOVE = 3u,
    ZUI_KEY_DOWN = 5u,
    ZUI_DROP_ITEM_PROMISE = 9u  /* ZW_DROP_ITEM_PROMISE */,
    ZUI_QUEUE_CAP = 256,
    ZUI_IME_BUF_CAP = 256,
};

typedef struct zui_ev_slot {
    int32_t kind;
    uint32_t u32[8];
    float f32[4];
    uint64_t ts_ns;
    uint8_t chars[16];
    uint32_t chars_len;
    char *text;  // whole text of a text event, owned by the slot
    uint32_t text_len;
} zui_ev_slot;

typedef struct zui_macos_host {
    zui_zw_host vtable;
    zui_ev_slot queue[ZUI_QUEUE_CAP];
    uint64_t places[ZUI_QUEUE_CAP];  // of each slot among the events of all handles. Beside the slots, so that who writes one whole cannot lose it.
    uint32_t head;
    uint32_t tail;
    uint32_t ready;
    uint32_t wakes;
    uint32_t stop_reason;
    uint32_t frame_dirty;
    uint32_t text_active;
    uint32_t ime_composing;
    uint32_t menu_first;
    char ime_text[ZUI_IME_BUF_CAP];  // the end of what was typed since the field got the focus
    uint32_t ime_text_len;
    uint32_t ime_text_at;  // UTF-16 units typed before `ime_text`
    uint32_t ime_marked_units;
    zui_zw_rect caret;  // view points; no height: unknown
    uint32_t edits;     // bit n: the Edit menu's command n has something to do
    char *last_text;  // text of the event polled last
    uint32_t last_text_len;
    uint32_t in_key;  // the input method is looking at a key press
    uint32_t drop_kinds;  // what other applications may drop: 1 files, 2 pictures
    uint32_t window_changed;  // visibility/occlusion or state changed since last take
    // Published accessibility tree snapshot served synchronously to AppKit `ax_nodes`.
    zui_zw_ax_node *ax_nodes;
    uint32_t ax_count;
    char *ax_strings;
    uint32_t *ax_linked;
    uint32_t *ax_dropped;
    uint32_t ax_dropped_count;
    uint32_t ax_dropped_cap;
    uint32_t ax_queried;
} zui_macos_host;

static void zui_push(zui_macos_host *h, const zui_ev_slot *ev) {
    if (!h) return;
    uint32_t next = (h->tail + 1u) % ZUI_QUEUE_CAP;
    if (next == h->head) {
        // Drop oldest event rather than deadlocking the AppKit main thread.
        free(h->queue[h->head].text);
        h->queue[h->head].text = NULL;
        h->head = (h->head + 1u) % ZUI_QUEUE_CAP;
    }
    static _Atomic uint64_t places;
    h->queue[h->tail] = *ev;
    h->places[h->tail] = atomic_fetch_add_explicit(&places, 1u, memory_order_relaxed) + 1u;
    h->tail = next;
}

// The event polled last is gone from the queue, so what this returns nobody has seen yet.
static zui_ev_slot *zui_newest(zui_macos_host *h) {
    return h->head == h->tail ? NULL : &h->queue[(h->tail + ZUI_QUEUE_CAP - 1u) % ZUI_QUEUE_CAP];
}

static uint32_t zui_pack_key(uint8_t consumed, uint8_t outcome, uint8_t handler, uint8_t menu) {
    return (uint32_t)consumed | ((uint32_t)outcome << 8u) | ((uint32_t)handler << 16u) | ((uint32_t)menu << 24u);
}

static void zui_on_frame(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h) return;
    if (h->frame_dirty) return;
    h->frame_dirty = 1u;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_FRAME;
    zui_push(h, &ev);
    // The display link is no AppKit event: without this a host that sleeps in `loop_pump_step` sees the tick when its own timer ends, late.
    zui_platform_wake();
}

static void zui_on_resize(void *user, uint32_t w_px, uint32_t h_px, float scale, int live) {
    zui_macos_host *h = (zui_macos_host *)user;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_RESIZE;
    ev.u32[0] = w_px;
    ev.u32[1] = h_px;
    ev.u32[2] = (uint32_t)(live != 0 ? 1 : 0);
    ev.f32[0] = scale;
    zui_push(h, &ev);
}

static void zui_on_close(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_CLOSE;
    zui_push(h, &ev);
}

static void zui_on_visibility(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h) return;
    h->window_changed = 1u;
    zui_ev_slot *last = zui_newest(h);
    if (last && last->kind == ZUI_EV_STATE) {
        last->u32[0] |= 1u;
    } else {
        zui_ev_slot ev;
        memset(&ev, 0, sizeof(ev));
        ev.kind = ZUI_EV_STATE;
        ev.u32[0] = 1u; // bit 0: visibility / occlusion state changed
        zui_push(h, &ev);
    }
    zui_platform_wake();
}

static void zui_on_input(void *user, const zui_zw_input *in) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !in) return;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_INPUT;
    ev.u32[0] = in->kind;
    ev.u32[1] = in->button;
    ev.u32[2] = in->modifiers;
    ev.u32[3] = in->keycode;
    ev.u32[4] = in->repeat;
    ev.u32[5] = in->click_count;
    ev.u32[6] = in->flags;
    ev.u32[7] = in->provenance;
    ev.f32[0] = in->x;
    ev.f32[1] = in->y;
    ev.ts_ns = in->timestamp_ns;
    size_t clen = strnlen(in->chars, 16);
    if (clen > 0) {
        memcpy(ev.chars, in->chars, clen);
        ev.chars_len = (uint32_t)clen;
    }
    // A mouse reports up to a thousand times a second: only where it is now counts.
    zui_ev_slot *last = in->kind == ZUI_POINTER_MOVE ? zui_newest(h) : NULL;
    if (last && last->kind == ZUI_EV_INPUT && last->u32[0] == ZUI_POINTER_MOVE && last->u32[1] == ev.u32[1] && last->u32[2] == ev.u32[2]) {
        *last = ev;
        return;
    }
    zui_push(h, &ev);
}

static void zui_on_wheel(void *user, const zui_zw_wheel *w) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !w) return;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_WHEEL;
    ev.u32[0] = w->modifiers;
    ev.u32[1] = w->flags;
    ev.u32[2] = w->phase;
    ev.u32[3] = w->momentum_phase;
    ev.f32[0] = w->x;
    ev.f32[1] = w->y;
    ev.f32[2] = w->dx;
    ev.f32[3] = w->dy;
    ev.ts_ns = w->timestamp_ns;
    zui_push(h, &ev);
}

static void zui_on_magnify(void *user, const zui_zw_magnify *m) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !m) return;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_MAGNIFY;
    ev.u32[0] = m->modifiers;
    ev.u32[2] = m->phase;
    ev.f32[0] = m->x;
    ev.f32[1] = m->y;
    ev.f32[2] = m->magnification;
    ev.ts_ns = m->timestamp_ns;
    zui_push(h, &ev);
}

static void zui_on_state(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h) return;
    h->window_changed = 1u;
    zui_ev_slot *last = zui_newest(h);
    if (!last || last->kind != ZUI_EV_STATE) {
        zui_ev_slot ev;
        memset(&ev, 0, sizeof(ev));
        ev.kind = ZUI_EV_STATE;
        zui_push(h, &ev);
    }
    zui_platform_wake();
}

// ---- NSAccessibility / VoiceOver bridge ----

static void zui_ax_nodes(void *user, zui_zw_ax_sink sink, zui_zw_ax_drop drop, void *sink_user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h) return;
    if (!h->ax_queried) {
        h->ax_queried = 1u;
        zui_platform_wake();
    }
    if (sink && h->ax_nodes) {
        for (uint32_t i = 0; i < h->ax_count; i++) {
            sink(sink_user, &h->ax_nodes[i]);
        }
    }
    if (drop && h->ax_dropped && h->ax_dropped_count > 0) {
        for (uint32_t i = 0; i < h->ax_dropped_count; i++) {
            drop(sink_user, h->ax_dropped[i]);
        }
        h->ax_dropped_count = 0;
    }
}

static int zui_ax_action(void *user, uint32_t node_index, uint32_t node_generation, uint32_t action) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || (action != 1u && action != 2u)) return 0;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_AX_ACTION;
    ev.u32[0] = node_index;
    ev.u32[1] = node_generation;
    ev.u32[2] = action;
    zui_push(h, &ev);
    zui_platform_wake();
    return 1;
}

// ---- NSTextInputClient IME callbacks ----

static uint32_t zui_units(const char *utf8, uint32_t bytes) {
    uint32_t n = 0u;
    for (uint32_t i = 0; i < bytes; i++) {
        unsigned char c = (unsigned char)utf8[i];
        n += (c & 0xC0u) == 0x80u ? 0u : c >= 0xF0u ? 2u : 1u;
    }
    return n;
}

// The byte where UTF-16 unit `unit` starts.
static uint32_t zui_byte_of(const char *utf8, uint32_t bytes, uint32_t unit) {
    uint32_t i = 0u;
    while (i < bytes && unit > 0u) {
        unsigned char c = (unsigned char)utf8[i];
        uint32_t size = c < 0x80u ? 1u : c < 0xE0u ? 2u : c < 0xF0u ? 3u : 4u;
        uint32_t units = size == 4u ? 2u : 1u;
        if (units > unit) break;
        unit -= units;
        i += size;
    }
    return i < bytes ? i : bytes;
}

static uint32_t zui_text_end(const zui_macos_host *h) { return h->ime_text_at + zui_units(h->ime_text, h->ime_text_len); }

static void zui_forget_text(zui_macos_host *h) {
    h->ime_text_len = 0u;
    h->ime_text[0] = '\0';
    h->ime_text_at = 0u;
}

static uint32_t zui_text_state(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !h->text_active) return 0u;
    return ZUI_TS_ACTIVE | (h->ime_composing ? ZUI_TS_COMPOSING : 0u);
}

static uint32_t zui_text_key(void *user, const zui_zw_input *in, int after_ime) {
    (void)user; (void)in; (void)after_ime;
    return 0u;
}

static int zui_text_command(void *user, const char *selector) {
    (void)user; (void)selector;
    return 0;
}

static int zui_text_edit(void *user, uint32_t cmd, int validate_only) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || cmd >= 32u || !(h->edits & (1u << cmd))) return 0;
    if (validate_only) return 1;
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = ZUI_EV_EDIT;
    ev.u32[0] = cmd;
    zui_push(h, &ev);
    return 1;
}

static int zui_edit_fallback(void *user, uint32_t cmd, const void *key, uint32_t source, int validate_only) {
    (void)key; (void)source;
    return zui_text_edit(user, cmd, validate_only);
}

static void zui_text_selected(void *user, uint32_t *loc, uint32_t *len) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (loc) *loc = h ? zui_text_end(h) : ZUI_NO_RANGE;
    if (len) *len = 0u;
}

static int zui_text_marked(void *user, uint32_t *loc, uint32_t *len) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !h->ime_composing) return 0;
    if (loc) *loc = zui_text_end(h);
    if (len) *len = h->ime_marked_units;
    return 1;
}

static int zui_text_substring(void *user, uint32_t loc, uint32_t len,
                              const char **utf8, uint32_t *bytes, uint32_t *al, uint32_t *an) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || loc < h->ime_text_at || loc >= zui_text_end(h)) return 0;
    uint32_t from = zui_byte_of(h->ime_text, h->ime_text_len, loc - h->ime_text_at);
    uint32_t take = zui_byte_of(h->ime_text + from, h->ime_text_len - from, len);
    if (utf8) *utf8 = h->ime_text + from;
    if (bytes) *bytes = take;
    if (al) *al = h->ime_text_at + zui_units(h->ime_text, from);
    if (an) *an = zui_units(h->ime_text + from, take);
    return 1;
}

static void zui_push_text_ev(zui_macos_host *h, int32_t kind, const char *utf8, uint32_t bytes, uint32_t sloc, uint32_t slen,
                             uint32_t rloc, uint32_t rlen) {
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.u32[0] = bytes;
    ev.u32[1] = sloc;
    ev.u32[2] = slen;
    ev.u32[3] = rloc;
    ev.u32[4] = rlen;
    ev.u32[5] = h->in_key;
    if (utf8 && bytes > 0) {
        uint32_t n = bytes < 16u ? bytes : 16u;
        memcpy(ev.chars, utf8, n);
        ev.chars_len = n;
        ev.text = (char *)malloc(bytes);
        if (ev.text) {
            memcpy(ev.text, utf8, bytes);
            ev.text_len = bytes;
        }
    }
    zui_push(h, &ev);
}

static int zui_text_insert(void *user, const char *utf8, uint32_t bytes, uint32_t rloc, uint32_t rlen) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !h->text_active) return 0;
    // The accent list of a held key puts its letter in the place of the one typed last. Text further back is not ours to name.
    uint32_t end = zui_text_end(h), gone = 0u;
    if (!h->ime_composing && rloc != ZUI_NO_RANGE && rlen > 0u && rloc >= h->ime_text_at && rloc + rlen == end) {
        gone = rlen;
        h->ime_text_len = zui_byte_of(h->ime_text, h->ime_text_len, rloc - h->ime_text_at);
    }
    h->ime_composing = 0u;
    h->ime_marked_units = 0u;
    if (utf8 && bytes >= ZUI_IME_BUF_CAP) {
        h->ime_text_at = zui_text_end(h) + zui_units(utf8, bytes);
        h->ime_text_len = 0u;
    } else if (utf8 && bytes > 0u) {
        if (h->ime_text_len + bytes >= ZUI_IME_BUF_CAP) {
            uint32_t drop = h->ime_text_len + bytes - ZUI_IME_BUF_CAP / 2u;
            if (drop > h->ime_text_len) drop = h->ime_text_len;
            while (drop < h->ime_text_len && ((unsigned char)h->ime_text[drop] & 0xC0u) == 0x80u) drop++;
            h->ime_text_at += zui_units(h->ime_text, drop);
            h->ime_text_len -= drop;
            memmove(h->ime_text, h->ime_text + drop, h->ime_text_len);
        }
        memcpy(h->ime_text + h->ime_text_len, utf8, bytes);
        h->ime_text_len += bytes;
    }
    h->ime_text[h->ime_text_len] = '\0';
    zui_push_text_ev(h, ZUI_EV_TEXT_INSERT, utf8, bytes, 0u, 0u, 0u, gone);
    return 1;
}

static int zui_text_mark(void *user, const char *utf8, uint32_t bytes,
                         uint32_t sloc, uint32_t slen, uint32_t rloc, uint32_t rlen) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !h->text_active) return 0;
    h->ime_marked_units = utf8 ? zui_units(utf8, bytes) : 0u;
    h->ime_composing = h->ime_marked_units > 0u ? 1u : 0u;
    zui_push_text_ev(h, ZUI_EV_TEXT_MARK, utf8, bytes, sloc, slen, rloc, rlen);
    return 1;
}

static void zui_text_unmark(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h) return;
    h->ime_composing = 0u;
    h->ime_marked_units = 0u;
    zui_push_text_ev(h, ZUI_EV_TEXT_UNMARK, NULL, 0u, 0u, 0u, ZUI_NO_RANGE, 0u);
}

// The candidate list opens below this. The app draws the composition, so the caret stands for every range of it.
static int zui_text_rect(void *user, uint32_t loc, uint32_t len, zui_zw_rect *rect, uint32_t *al, uint32_t *an) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || h->caret.h <= 0.0f || !rect) return 0;
    *rect = h->caret;
    if (al) *al = loc;
    if (an) *an = len;
    return 1;
}

// ---- Drags from other applications ----

static void zui_push_drag(zui_macos_host *h, int32_t kind, float x, float y, uint32_t kinds, uint32_t count) {
    zui_ev_slot ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.u32[0] = kinds;
    ev.u32[1] = count;
    ev.f32[0] = x;
    ev.f32[1] = y;
    zui_ev_slot *last = kind == ZUI_EV_DROP_OVER ? zui_newest(h) : NULL;
    if (last && last->kind == ZUI_EV_DROP_OVER) *last = ev;
    else zui_push(h, &ev);
}

static uint32_t zui_drop_update(void *user, float x, float y, uint32_t kinds) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || kinds == 0u || (kinds & ~h->drop_kinds)) return 0u;
    zui_push_drag(h, ZUI_EV_DROP_OVER, x, y, kinds, 0u);
    return 1u;
}

static void zui_drop_leave(void *user) {
    if (user) zui_push_drag((zui_macos_host *)user, ZUI_EV_DROP_LEAVE, 0.0f, 0.0f, 0u, 0u);
}

// `items`: per item a u32 kind, a u32 length and its bytes; the whole goes to the app as the event's text.
static uint32_t zui_drop_perform(void *user, float x, float y, uint32_t kinds, uint32_t count, const uint8_t *items, uint32_t len) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || (kinds & ~h->drop_kinds)) return 0u;
    if (len > 0u && !items) { zui_drop_leave(user); return 0u; }
    for (uint32_t at = 0u; at + 8u <= len;) {
        uint32_t head[2];
        memcpy(head, items + at, 8u);
        // Reject malformed/overflowing item lengths instead of wrapping `at`.
        if (head[1] > len - at - 8u) { zui_drop_leave(user); return 0u; }
        // A file its application has still to write.
        if (head[0] == ZUI_DROP_ITEM_PROMISE) { zui_drop_leave(user); return 0u; }
        at += 8u + head[1];
    }
    char *copy = (char *)malloc(len ? len : 1u);
    if (!copy) { zui_drop_leave(user); return 0u; }
    if (len > 0u) memcpy(copy, items, len);
    zui_push_drag(h, ZUI_EV_DROP, x, y, kinds, count);
    zui_ev_slot *ev = zui_newest(h);
    if (!ev) { free(copy); return 0u; }
    ev->text = copy;
    ev->text_len = len;
    return 1u;
}

static uint32_t zui_text_index(void *user, float x, float y) {
    (void)user; (void)x; (void)y;
    return ZUI_NO_RANGE;
}

static uint32_t zui_text_line(void *user, uint32_t index) {
    (void)user; (void)index;
    return ZUI_NO_RANGE;
}

// The key comes before the text it gave, so that the app can take the key and drop the text.
static void zui_push_key_before(zui_macos_host *h, uint32_t mark, const zui_zw_input *in) {
    if (!h || mark >= ZUI_QUEUE_CAP || mark == h->tail) {
        zui_on_input(h, in);
        return;
    }
    uint32_t queued = (h->tail + ZUI_QUEUE_CAP - h->head) % ZUI_QUEUE_CAP;
    uint32_t dist_from_head = (mark + ZUI_QUEUE_CAP - h->head) % ZUI_QUEUE_CAP;
    if (dist_from_head > queued) {
        // Queue wrapped past `mark` during IME dispatch; append safely without corrupting ring pointers.
        zui_on_input(h, in);
        return;
    }
    uint32_t n = (h->tail + ZUI_QUEUE_CAP - mark) % ZUI_QUEUE_CAP;
    zui_ev_slot later[ZUI_QUEUE_CAP];
    for (uint32_t i = 0u; i < n; i++) {
        uint32_t at = (mark + i) % ZUI_QUEUE_CAP;
        later[i] = h->queue[at];
        h->queue[at].text = NULL;
    }
    h->tail = mark;
    zui_on_input(h, in);
    for (uint32_t i = 0u; i < n; i++) zui_push(h, &later[i]);
}

static int zui_types_text(const zui_zw_input *in) {
    unsigned char c = (unsigned char)in->chars[0];
    if (c < 0x20u || c == 0x7Fu || (in->modifiers & (2u | 8u))) return 0;
    // AppKit's function keys sit at U+F700..U+F8FF.
    return !(c == 0xEFu && (unsigned char)in->chars[1] >= 0x9Cu && (unsigned char)in->chars[1] <= 0xA3u);
}

// Hide, Hide Others, full screen and the next window are the application menu's own; every other Command chord is the app's, whose key map
// also gives the menu its key equivalents.
static int zui_menu_owns(const zui_zw_input *in) {
    enum { KEY_F = 3u, KEY_H = 4u, KEY_GRAVE = 50u };
    return in->keycode == KEY_H || in->keycode == KEY_GRAVE || (in->keycode == KEY_F && (in->modifiers & ZUI_MOD_CONTROL));
}

static uint32_t zui_key_route(
    void *user,
    uint32_t phase,
    zui_zw_input *in,
    const zui_zw_key_platform *plat,
    const struct zui_zw_host *host
) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (!h || !in) return 0u;
    if (phase == ZUI_KEY_PHASE_EQUIVALENT) {
        // Only a press comes here with Command; the menu would take it before the window sees it.
        if (in->kind != ZUI_KEY_DOWN || !(in->modifiers & ZUI_MOD_COMMAND) || h->ime_composing || zui_menu_owns(in)) return 0u;
        if (h->menu_first && plat && plat->menu && plat->menu(plat->user, in)) return zui_pack_key(1u, ZUI_KR_OUTCOME_DONE, ZUI_KR_HANDLER_MENU, 1u);
        zui_on_input(user, in);
        return zui_pack_key(1u, ZUI_KR_OUTCOME_DONE, ZUI_KR_HANDLER_APPLICATION, 0u);
    }
    if (phase == ZUI_KEY_PHASE_DOWN || phase == ZUI_KEY_PHASE_PRESS) {
        if (host && host->text_state && (host->text_state(user) & ZUI_TS_ACTIVE) && plat && plat->ime) {
            uint32_t was_composing = h->ime_composing;
            uint32_t mark = h->tail;
            h->in_key = 1u;
            int ime_rc = plat->ime(plat->user, in);
            h->in_key = 0u;
            if (ime_rc == 1) {
                // A key of a composition is the input method's own; any other one is the app's too.
                if (!was_composing && !h->ime_composing) zui_push_key_before(h, mark, in);
                return zui_pack_key(1u, ZUI_KR_OUTCOME_DONE, ZUI_KR_HANDLER_INPUT_METHOD, 0u);
            }
            if (ime_rc == ZUI_IME_DORMANT && zui_types_text(in)) {
                size_t clen = strnlen(in->chars, 16);
                zui_on_input(user, in);
                h->in_key = 1u;
                zui_text_insert(user, in->chars, (uint32_t)clen, ZUI_NO_RANGE, 0u);
                h->in_key = 0u;
                return zui_pack_key(1u, ZUI_KR_OUTCOME_DONE, ZUI_KR_HANDLER_INPUT_METHOD, 0u);
            }
        }
        zui_on_input(user, in);
        return zui_pack_key(1u, ZUI_KR_OUTCOME_DONE, ZUI_KR_HANDLER_APPLICATION, 0u);
    }
    // KeyUp / FlagsChanged
    zui_on_input(user, in);
    return zui_pack_key(1u, ZUI_KR_OUTCOME_DONE, ZUI_KR_HANDLER_APPLICATION, 0u);
}

static int zui_loop_on_ready(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (h) h->ready = 1u;
    return 0;
}

static void zui_loop_on_stopped(void *user) {
    (void)user;
}

static void zui_loop_on_wake(void *user) {
    zui_macos_host *h = (zui_macos_host *)user;
    if (h) h->wakes += 1u;
}

static int zui_loop_on_trigger(void *user, uint32_t reason, uint32_t arg) {
    (void)arg;
    zui_macos_host *h = (zui_macos_host *)user;
    if (h) h->stop_reason = reason;
    return 1;
}

// Stand-in for the system input method in tests: 0 leaves the key alone, 1 types it, 2 is dormant, 3 starts a composition
// with it, 4 ends the composition with it.
typedef struct zui_test_ime {
    zui_macos_host *h;
    uint32_t mode;
} zui_test_ime;

static int zui_test_ime_key(void *user, const zui_zw_input *in) {
    zui_test_ime *t = (zui_test_ime *)user;
    uint32_t n = (uint32_t)strnlen(in->chars, 16);
    if (t->mode == 1u || t->mode == 4u) return zui_text_insert(t->h, in->chars, n, ZUI_NO_RANGE, 0u);
    if (t->mode == 3u) return zui_text_mark(t->h, in->chars, n, n, 0u, ZUI_NO_RANGE, 0u);
    return t->mode == 2u ? ZUI_IME_DORMANT : 0;
}

uint64_t zui_macos_host_create(void) {
    zui_macos_host *h = (zui_macos_host *)calloc(1, sizeof(zui_macos_host));
    if (!h) return 0u;
    h->vtable.user = h;
    h->vtable.on_frame = zui_on_frame;
    h->vtable.on_resize = zui_on_resize;
    h->vtable.on_close = zui_on_close;
    h->vtable.on_visibility = zui_on_visibility;
    h->vtable.on_input = zui_on_input;
    h->vtable.on_wheel = zui_on_wheel;
    h->vtable.on_magnify = zui_on_magnify;
    h->vtable.on_state = zui_on_state;
    h->vtable.text_state = zui_text_state;
    h->vtable.text_key = zui_text_key;
    h->vtable.text_command = zui_text_command;
    h->vtable.text_edit = zui_text_edit;
    h->vtable.text_selected = zui_text_selected;
    h->vtable.text_marked = zui_text_marked;
    h->vtable.text_substring = zui_text_substring;
    h->vtable.text_insert = zui_text_insert;
    h->vtable.text_mark = zui_text_mark;
    h->vtable.text_unmark = zui_text_unmark;
    h->vtable.text_rect = zui_text_rect;
    h->vtable.text_index = zui_text_index;
    h->vtable.text_line = zui_text_line;
    h->vtable.edit_fallback = zui_edit_fallback;
    h->vtable.key_route = zui_key_route;
    h->vtable.ax_nodes = zui_ax_nodes;
    h->vtable.ax_action = zui_ax_action;
    return (uint64_t)(uintptr_t)h;
}

void zui_macos_host_destroy(uint64_t handle) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return;
    for (uint32_t i = 0; i < ZUI_QUEUE_CAP; i++) free(h->queue[i].text);
    free(h->last_text);
    free(h->ax_nodes);
    free(h->ax_strings);
    free(h->ax_linked);
    free(h->ax_dropped);
    free(h);
}

int32_t zui_macos_host_take_window_changed(uint64_t handle) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return 0;
    int32_t v = h->window_changed ? 1 : 0;
    h->window_changed = 0u;
    return v;
}

uint32_t zui_macos_host_ax_count(uint64_t handle) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    return h ? h->ax_count : 0u;
}

int32_t zui_macos_host_ax_queried(uint64_t handle) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    return (h && h->ax_queried) ? 1 : 0;
}

static int zui_rd_u32(const uint8_t *p, size_t len, size_t *at, uint32_t *out) {
    if (*at + 4u > len) return 0;
    memcpy(out, p + *at, 4u);
    *at += 4u;
    return 1;
}

static int zui_rd_f32(const uint8_t *p, size_t len, size_t *at, float *out) {
    if (*at + 4u > len) return 0;
    memcpy(out, p + *at, 4u);
    *at += 4u;
    return 1;
}

static int zui_rd_f64(const uint8_t *p, size_t len, size_t *at, double *out) {
    if (*at + 8u > len) return 0;
    memcpy(out, p + *at, 8u);
    *at += 8u;
    return 1;
}

void zui_macos_host_set_ax_tree(
    uint64_t handle,
    const uint8_t *packed,
    size_t packed_len,
    const uint32_t *dropped,
    size_t dropped_count
) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return;

    // Accumulate dropped element IDs until AppKit drains them via `zui_ax_nodes`.
    if (dropped && dropped_count > 0) {
        uint32_t cap_limit = 16384u;
        size_t take = dropped_count;
        if (h->ax_dropped_count + take > cap_limit) {
            take = h->ax_dropped_count < cap_limit ? (cap_limit - h->ax_dropped_count) : 0u;
        }
        if (take > 0) {
            uint32_t need = h->ax_dropped_count + (uint32_t)take;
            if (need > h->ax_dropped_cap) {
                uint32_t ncap = h->ax_dropped_cap ? h->ax_dropped_cap * 2u : 64u;
                while (ncap < need) ncap *= 2u;
                uint32_t *nd = (uint32_t *)realloc(h->ax_dropped, (size_t)ncap * sizeof(uint32_t));
                if (nd) {
                    h->ax_dropped = nd;
                    h->ax_dropped_cap = ncap;
                }
            }
            if (h->ax_dropped && need <= h->ax_dropped_cap) {
                memcpy(h->ax_dropped + h->ax_dropped_count, dropped, take * sizeof(uint32_t));
                h->ax_dropped_count = need;
            }
        }
    }

    free(h->ax_nodes); h->ax_nodes = NULL; h->ax_count = 0;
    free(h->ax_strings); h->ax_strings = NULL;
    free(h->ax_linked); h->ax_linked = NULL;

    if (!packed || packed_len < 4u) return;
    size_t at = 0;
    uint32_t count = 0;
    if (!zui_rd_u32(packed, packed_len, &at, &count) || count == 0 || count > 65536u) return;

    // Pass 1: validate and compute exact string & linked pool sizes.
    size_t scan = at;
    size_t str_bytes = 1u; // byte 0 is empty NUL string ""
    size_t linked_total = 0u;
    for (uint32_t i = 0; i < count; i++) {
        if (scan + 80u > packed_len) return; // fixed header per node: 7*u32 + f64 + 4*f32 + 2*u32 + 3*i32 + 2*u32 = 80 bytes
        scan += 80u;
        uint32_t rlen = 0, slen = 0, llen = 0, vlen = 0, lcnt = 0;
        if (!zui_rd_u32(packed, packed_len, &scan, &rlen) || scan + rlen > packed_len) return;
        scan += rlen;
        if (!zui_rd_u32(packed, packed_len, &scan, &slen) || scan + slen > packed_len) return;
        scan += slen;
        if (!zui_rd_u32(packed, packed_len, &scan, &llen) || scan + llen > packed_len) return;
        scan += llen;
        if (!zui_rd_u32(packed, packed_len, &scan, &vlen) || scan + vlen > packed_len) return;
        scan += vlen;
        if (!zui_rd_u32(packed, packed_len, &scan, &lcnt) || lcnt > 1024u || scan + (size_t)lcnt * 4u > packed_len) return;
        scan += (size_t)lcnt * 4u;
        str_bytes += (size_t)rlen + 1u + (size_t)slen + 1u + (size_t)llen + 1u + (size_t)vlen + 1u;
        linked_total += lcnt;
    }

    zui_zw_ax_node *nodes = (zui_zw_ax_node *)calloc(count, sizeof(zui_zw_ax_node));
    char *strings = (char *)malloc(str_bytes);
    uint32_t *linked = linked_total ? (uint32_t *)malloc(linked_total * sizeof(uint32_t)) : NULL;
    if (!nodes || !strings || (linked_total && !linked)) {
        free(nodes); free(strings); free(linked);
        return;
    }
    strings[0] = '\0';
    size_t s_at = 1u;
    size_t l_at = 0u;

    // Pass 2: unpack into owned structures.
    for (uint32_t i = 0; i < count; i++) {
        zui_zw_ax_node *n = &nodes[i];
        uint32_t idx_u = 0, row_u = 0, col_u = 0;
        (void)zui_rd_u32(packed, packed_len, &at, &n->node_index);
        (void)zui_rd_u32(packed, packed_len, &at, &n->node_generation);
        (void)zui_rd_u32(packed, packed_len, &at, &n->element);
        (void)zui_rd_u32(packed, packed_len, &at, &n->parent);
        (void)zui_rd_u32(packed, packed_len, &at, &n->value_kind);
        (void)zui_rd_u32(packed, packed_len, &at, &n->flags);
        (void)zui_rd_u32(packed, packed_len, &at, &n->expanded);
        (void)zui_rd_f64(packed, packed_len, &at, &n->number);
        (void)zui_rd_f32(packed, packed_len, &at, &n->frame.x);
        (void)zui_rd_f32(packed, packed_len, &at, &n->frame.y);
        (void)zui_rd_f32(packed, packed_len, &at, &n->frame.w);
        (void)zui_rd_f32(packed, packed_len, &at, &n->frame.h);
        (void)zui_rd_u32(packed, packed_len, &at, &n->sel_loc);
        (void)zui_rd_u32(packed, packed_len, &at, &n->sel_len);
        (void)zui_rd_u32(packed, packed_len, &at, &idx_u); n->index = (int32_t)idx_u;
        (void)zui_rd_u32(packed, packed_len, &at, &row_u); n->row = (int32_t)row_u;
        (void)zui_rd_u32(packed, packed_len, &at, &col_u); n->col = (int32_t)col_u;
        (void)zui_rd_u32(packed, packed_len, &at, &n->row_count);
        (void)zui_rd_u32(packed, packed_len, &at, &n->col_count);

        uint32_t rlen = 0, slen = 0, llen = 0, vlen = 0, lcnt = 0;
        (void)zui_rd_u32(packed, packed_len, &at, &rlen);
        n->role = rlen ? (strings + s_at) : "AXGroup";
        if (rlen) { memcpy(strings + s_at, packed + at, rlen); strings[s_at + rlen] = '\0'; s_at += rlen + 1u; at += rlen; }

        (void)zui_rd_u32(packed, packed_len, &at, &slen);
        n->subrole = slen ? (strings + s_at) : strings;
        if (slen) { memcpy(strings + s_at, packed + at, slen); strings[s_at + slen] = '\0'; s_at += slen + 1u; at += slen; }

        (void)zui_rd_u32(packed, packed_len, &at, &llen);
        n->label = llen ? (strings + s_at) : strings;
        n->label_bytes = llen;
        if (llen) { memcpy(strings + s_at, packed + at, llen); strings[s_at + llen] = '\0'; s_at += llen + 1u; at += llen; }

        (void)zui_rd_u32(packed, packed_len, &at, &vlen);
        n->value = vlen ? (strings + s_at) : strings;
        n->value_bytes = vlen;
        if (vlen) { memcpy(strings + s_at, packed + at, vlen); strings[s_at + vlen] = '\0'; s_at += vlen + 1u; at += vlen; }

        (void)zui_rd_u32(packed, packed_len, &at, &lcnt);
        n->linked_count = lcnt;
        n->linked = lcnt ? (linked + l_at) : NULL;
        if (lcnt) {
            memcpy(linked + l_at, packed + at, (size_t)lcnt * 4u);
            l_at += lcnt;
            at += (size_t)lcnt * 4u;
        }
    }

    h->ax_nodes = nodes;
    h->ax_count = count;
    h->ax_strings = strings;
    h->ax_linked = linked;
}

uint64_t zui_macos_host_ptr(uint64_t handle) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return 0u;
    return (uint64_t)(uintptr_t)&h->vtable;
}

void zui_macos_host_set_menu_first(uint64_t handle, int32_t on) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (h) h->menu_first = on != 0 ? 1u : 0u;
}

void zui_macos_host_set_text_active(uint64_t handle, int32_t active) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return;
    if (h->text_active == (active != 0 ? 1u : 0u)) return;
    h->text_active = (active != 0) ? 1u : 0u;
    h->ime_composing = 0u;
    h->ime_marked_units = 0u;
    zui_forget_text(h);
}

void zui_macos_host_set_caret(uint64_t handle, float x, float y, float w, float height) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (h) h->caret = (zui_zw_rect){ x, y, w, height };
}

void zui_macos_host_set_edits(uint64_t handle, uint32_t mask) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (h) h->edits = mask;
}

// Before the window opens: it registers for drags only when there is somebody to take them.
void zui_macos_host_take_drops(uint64_t handle, uint32_t kinds) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return;
    h->drop_kinds = kinds;
    h->vtable.drop_update = zui_drop_update;
    h->vtable.drop_leave = zui_drop_leave;
    h->vtable.drop_perform = zui_drop_perform;
}

int32_t zui_macos_host_ime_text(uint64_t handle, uint8_t *out, size_t cap, uint32_t *out_len) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return -1;
    if (out_len) *out_len = h->ime_text_len;
    if (out && cap > 0 && h->ime_text_len > 0) {
        size_t n = h->ime_text_len < cap ? h->ime_text_len : cap;
        memcpy(out, h->ime_text, n);
    }
    return 0;
}

int32_t zui_macos_host_event_text(uint64_t handle, uint8_t *out, size_t cap, uint32_t *out_len) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return -1;
    if (out_len) *out_len = h->last_text_len;
    size_t n = h->last_text_len < cap ? h->last_text_len : cap;
    if (out && n > 0) memcpy(out, h->last_text, n);
    return 0;
}

typedef struct zui_ax_probe_rec {
    uint32_t nodes;
    uint32_t drops;
    char summary[2048];
    size_t summary_len;
} zui_ax_probe_rec;

static void zui_test_ax_sink(void *u, const zui_zw_ax_node *n) {
    zui_ax_probe_rec *r = (zui_ax_probe_rec *)u;
    r->nodes++;
    if (r->summary_len < sizeof(r->summary) - 1u) {
        size_t rem = sizeof(r->summary) - 1u - r->summary_len;
        char *dst = r->summary + r->summary_len;
        // Append "role|label|value\n" for inspection in tests.
        const char *role = n->role ? n->role : "";
        size_t rl = strlen(role);
        if (rl + n->label_bytes + n->value_bytes + 4u < rem) {
            memcpy(dst, role, rl); dst += rl;
            *dst++ = '|';
            if (n->label && n->label_bytes) { memcpy(dst, n->label, n->label_bytes); dst += n->label_bytes; }
            *dst++ = '|';
            if (n->value && n->value_bytes) { memcpy(dst, n->value, n->value_bytes); dst += n->value_bytes; }
            *dst++ = '\n';
            *dst = '\0';
            r->summary_len = (size_t)(dst - r->summary);
        }
    }
}

static void zui_test_ax_drop(void *u, uint32_t element) {
    (void)element;
    ((zui_ax_probe_rec *)u)->drops++;
}

// Tests: what the window calls. Kinds of `call`: 0 a chord at the key equivalent stage (`a` key code, `b` modifiers), 1 an Edit command
// (`a`; `b` 1 only asks), 2 a drag over x, y (`a` kinds), 3 it leaves, 4 it drops `bytes` (`a` kinds, `b` items), 5 text with a place of its own
// (`a`, `b` range), 6 the pointer moves (`a` button, `b` modifiers), 7 the caret (`a` 1: its bottom, 0: its left edge, in whole points),
// 8 on_visibility, 9 ax_nodes probe (`a` 0 returns node count, 1 returns drop count; stores summary in event_text), 10 ax_action (`a` idx, `b` gen, `x`>0.5 focus else press).
int32_t zui_macos_host_test_call(uint64_t handle, uint32_t call, uint32_t a, uint32_t b, float x, float y, const uint8_t *bytes, size_t len) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return -1;
    zui_zw_input in;
    memset(&in, 0, sizeof in);
    in.x = x;
    in.y = y;
    in.modifiers = b;
    switch (call) {
    case 0:
        in.kind = ZUI_KEY_DOWN;
        in.keycode = a;
        return (int32_t)zui_key_route(h, ZUI_KEY_PHASE_EQUIVALENT, &in, NULL, &h->vtable);
    case 1: return zui_edit_fallback(h, a, NULL, 0u, (int)b);
    case 2: return (int32_t)zui_drop_update(h, x, y, a);
    case 3: zui_drop_leave(h); return 0;
    case 4: return (int32_t)zui_drop_perform(h, x, y, a, b, bytes, (uint32_t)len);
    case 5: return zui_text_insert(h, (const char *)bytes, (uint32_t)len, a, b);
    case 6:
        in.kind = ZUI_POINTER_MOVE;
        in.button = a;
        zui_on_input(h, &in);
        return 0;
    case 7: {
        zui_zw_rect r;
        if (!zui_text_rect(h, 0u, 0u, &r, NULL, NULL)) return -1;
        return (int32_t)(a ? r.y + r.h : r.x);
    }
    case 8:
        h->vtable.on_visibility(h->vtable.user);
        return 0;
    case 9: {
        zui_ax_probe_rec rec;
        memset(&rec, 0, sizeof rec);
        h->vtable.ax_nodes(h->vtable.user, zui_test_ax_sink, zui_test_ax_drop, &rec);
        free(h->last_text);
        h->last_text = rec.summary_len ? (char *)malloc(rec.summary_len) : NULL;
        if (h->last_text) {
            memcpy(h->last_text, rec.summary, rec.summary_len);
            h->last_text_len = (uint32_t)rec.summary_len;
        } else {
            h->last_text_len = 0u;
        }
        return (int32_t)(a == 1u ? rec.drops : rec.nodes);
    }
    case 10:
        return h->vtable.ax_action(h->vtable.user, a, b, x > 0.5f ? 2u : 1u);
    default: return -1;
    }
}

int32_t zui_macos_host_test_insert(uint64_t handle, const uint8_t *utf8, size_t len) {
    return zui_text_insert((void *)(uintptr_t)handle, (const char *)utf8, (uint32_t)len, ZUI_NO_RANGE, 0u);
}

int32_t zui_macos_host_test_key(uint64_t handle, uint32_t mode, uint32_t keycode, uint32_t modifiers, const uint8_t *chars, size_t len) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return -1;
    zui_zw_input in;
    memset(&in, 0, sizeof in);
    in.kind = 5u;
    in.keycode = keycode;
    in.modifiers = modifiers;
    memcpy(in.chars, chars, len < 15u ? len : 15u);
    zui_test_ime ime = { h, mode };
    zui_zw_key_platform plat = { &ime, NULL, zui_test_ime_key };
    return (int32_t)zui_key_route(h, ZUI_KEY_PHASE_DOWN, &in, &plat, &h->vtable);
}

int32_t zui_macos_host_poll(
    uint64_t handle,
    uint32_t *out_u32,
    size_t u32_len,
    float *out_f32,
    size_t f32_len,
    uint64_t *out_ts_ns,
    uint8_t *out_chars,
    size_t chars_len,
    uint32_t *out_chars_len
) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h || h->head == h->tail) return ZUI_EV_NONE;
    zui_ev_slot ev = h->queue[h->head];
    h->queue[h->head].text = NULL;
    free(h->last_text);
    h->last_text = ev.text;
    h->last_text_len = ev.text_len;
    h->head = (h->head + 1u) % ZUI_QUEUE_CAP;
    if (ev.kind == ZUI_EV_FRAME) {
        h->frame_dirty = 0u;
    }
    if (out_u32 && u32_len >= 8) {
        memcpy(out_u32, ev.u32, sizeof(ev.u32));
    }
    if (out_f32 && f32_len >= 4) {
        memcpy(out_f32, ev.f32, sizeof(ev.f32));
    }
    if (out_ts_ns) {
        *out_ts_ns = ev.ts_ns;
    }
    if (out_chars && chars_len > 0) {
        size_t n = ev.chars_len < chars_len ? ev.chars_len : chars_len;
        if (n > 0) memcpy(out_chars, ev.chars, n);
    }
    if (out_chars_len) {
        *out_chars_len = ev.chars_len;
    }
    return ev.kind;
}

int32_t zui_macos_host_waits(uint64_t handle, uint64_t *place) {
    const zui_macos_host *h = (const zui_macos_host *)(uintptr_t)handle;
    if (!h || h->head == h->tail) return 0;
    *place = h->places[h->head];
    return 1;
}

uint64_t zui_loop_cb_ready(void) { return (uint64_t)(uintptr_t)&zui_loop_on_ready; }
uint64_t zui_loop_cb_stopped(void) { return (uint64_t)(uintptr_t)&zui_loop_on_stopped; }
uint64_t zui_loop_cb_wake(void) { return (uint64_t)(uintptr_t)&zui_loop_on_wake; }
uint64_t zui_loop_cb_trigger(void) { return (uint64_t)(uintptr_t)&zui_loop_on_trigger; }

int32_t zui_loop_state_poll(uint64_t handle, uint32_t *out_ready, uint32_t *out_wakes, uint32_t *out_stop_reason) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return -1;
    if (out_ready) *out_ready = h->ready;
    if (out_wakes) *out_wakes = h->wakes;
    if (out_stop_reason) *out_stop_reason = h->stop_reason;
    return 0;
}

void zui_loop_state_reset(uint64_t handle) {
    zui_macos_host *h = (zui_macos_host *)(uintptr_t)handle;
    if (!h) return;
    h->ready = 0u;
    h->wakes = 0u;
    h->stop_reason = 0u;
}

uint32_t zui_dl_call_u32_void(uint64_t fn_ptr) {
    if (!fn_ptr) return 0u;
    typedef uint32_t (*fn_t)(void);
    return ((fn_t)(uintptr_t)fn_ptr)();
}

int64_t zui_dl_call_view_render(
    uint64_t fn_ptr,
    const uint8_t *state_ptr,
    size_t state_len,
    uint8_t *out_ptr,
    size_t out_cap
) {
    if (!fn_ptr) return -1;
    typedef int64_t (*fn_t)(const uint8_t *, size_t, uint8_t *, size_t);
    return ((fn_t)(uintptr_t)fn_ptr)(state_ptr, state_len, out_ptr, out_cap);
}
#endif
