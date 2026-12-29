// Queue-backed macOS NSStatusItem tray bridge for Pure-Blood hosts (zero C callbacks from Blood).
// Wraps menu.m's zs_tray_* API with a bounded ring queue that wakes zl_wake() on click/menu/theme events.
// Main thread only.
#import <AppKit/AppKit.h>

#include <stdlib.h>
#include <string.h>

#include "loop.h"
#include "macos_bridge.h"
#include "services_internal.h"

ZS_API int zmb_sink_start(void); // panel_host.m

enum {
    TH_EV_NONE = 0,
    TH_EV_CLICK_LEFT = 1,
    TH_EV_CLICK_RIGHT = 2,
    TH_EV_THEME = 3,
    TH_EV_CLICK_DOUBLE_LEFT = 4,
    TH_EV_MENU_CMD = 5,
    TH_EV_CAP = 128,
    TH_MAX_TRAYS = 32,
};

typedef struct th_slot {
    uint64_t tray_id;
    zs_tray *raw;
    uint64_t popup_token;
    bool automation;
} th_slot;

typedef struct th_event {
    uint32_t kind;
    uint32_t command_id;
    uint64_t tray_id;
    float bounds[4];
    uint32_t dark_mode;
    uint32_t visible;
} th_event;

static th_slot g_slots[TH_MAX_TRAYS];
static uint64_t g_next_tray_id = 1;
static th_event g_q[TH_EV_CAP];
static uint32_t g_q_head;
static uint32_t g_q_count;

static th_slot *find_slot_by_raw(zs_tray *raw) {
    if (!raw) return NULL;
    for (uint32_t i = 0; i < TH_MAX_TRAYS; i++) {
        if (g_slots[i].raw == raw) return &g_slots[i];
    }
    return NULL;
}

static th_slot *find_slot_by_id(uint64_t tray_id) {
    if (!tray_id) return NULL;
    for (uint32_t i = 0; i < TH_MAX_TRAYS; i++) {
        if (g_slots[i].raw && g_slots[i].tray_id == tray_id) return &g_slots[i];
    }
    return NULL;
}

static th_slot *find_slot_by_popup_token(uint64_t token) {
    if (!token) return NULL;
    for (uint32_t i = 0; i < TH_MAX_TRAYS; i++) {
        if (!g_slots[i].raw) continue;
        if (g_slots[i].tray_id == token || (g_slots[i].popup_token != 0 && g_slots[i].popup_token == token)) {
            return &g_slots[i];
        }
    }
    return NULL;
}

static th_slot *alloc_slot(void) {
    for (uint32_t i = 0; i < TH_MAX_TRAYS; i++) {
        if (!g_slots[i].raw) return &g_slots[i];
    }
    return NULL;
}

static void push_event(th_event ev) {
    if (g_q_count == TH_EV_CAP) {
        g_q_head = (g_q_head + 1) % TH_EV_CAP;
        g_q_count--;
    }
    g_q[(g_q_head + g_q_count++) % TH_EV_CAP] = ev;
    zl_wake();
}

static void purge_tray_events(uint64_t tray_id) {
    if (g_q_count == 0 || !tray_id) return;
    th_event kept[TH_EV_CAP];
    uint32_t n = 0;
    for (uint32_t i = 0; i < g_q_count; i++) {
        th_event ev = g_q[(g_q_head + i) % TH_EV_CAP];
        if (ev.tray_id != tray_id) kept[n++] = ev;
    }
    for (uint32_t i = 0; i < n; i++) g_q[i] = kept[i];
    g_q_head = 0;
    g_q_count = n;
}

static void tray_on_event(void *user, uint64_t handle, uint32_t kind, uint32_t dark) {
    (void)user;
    th_slot *s = find_slot_by_id(handle);
    if (!s) return;
    th_event ev = {0};
    ev.tray_id = handle;
    ev.dark_mode = dark ? 1u : 0u;
    if (kind == 1 || kind == 2 || kind == 4) {
        float b[4] = {0, 0, 0, 0};
        uint32_t d = dark ? 1u : 0u;
        if (zs_tray_info(s->raw, b, &d) == ZS_OK) {
            memcpy(ev.bounds, b, sizeof b);
            ev.dark_mode = d ? 1u : 0u;
            ev.visible = (b[2] > 0.0f && b[3] > 0.0f) ? 1u : 0u;
        }
        ev.kind = kind;
        push_event(ev);
    } else if (kind == 3) {
        ev.kind = TH_EV_THEME;
        push_event(ev);
    }
}

// Hook called from panel_host.m's on_popup completion sink. Returns 1 if consumed by a tray_host tray.
ZS_API int zmb_tray_handle_popup(uint64_t token, int32_t status, uint32_t command_id) {
    th_slot *s = find_slot_by_popup_token(token);
    if (!s) return 0;
    if (s->popup_token == token) s->popup_token = 0;
    if (status == ZS_OK && command_id != 0) {
        th_event ev = {0};
        ev.kind = TH_EV_MENU_CMD;
        ev.tray_id = s->tray_id;
        ev.command_id = command_id;
        push_event(ev);
    }
    return 1;
}

ZS_API int32_t zmb_tray_create(const uint8_t *id, size_t id_len,
                               const uint8_t *title, size_t title_len,
                               const uint8_t *tip, size_t tip_len,
                               uint64_t *out_raw, uint64_t *out_tray_id) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out_raw || !out_tray_id) return ZS_INVALID;
    *out_raw = 0;
    *out_tray_id = 0;
    const int up = zmb_sink_start();
    if (up != ZS_OK) return up;
    th_slot *slot = alloc_slot();
    if (!slot) return ZS_LIMIT;
    const uint64_t tray_id = g_next_tray_id++;
    if (g_next_tray_id == 0) g_next_tray_id = 1;
    const zs_span id_sp = {id_len ? id : NULL, (uint32_t)id_len};
    const zs_span title_sp = {title_len ? title : NULL, (uint32_t)title_len};
    const zs_span tip_sp = {tip_len ? tip : NULL, (uint32_t)tip_len};
    const zs_span empty_png = {NULL, 0};
    zs_tray *raw = NULL;
    const int rc = zs_tray_new(id_sp, title_sp, tip_sp, empty_png, 0, tray_on_event, NULL, tray_id, &raw);
    if (rc != ZS_OK || !raw) return rc != ZS_OK ? rc : ZS_FAILED;
    slot->tray_id = tray_id;
    slot->raw = raw;
    slot->popup_token = 0;
    slot->automation = false;
    *out_raw = (uint64_t)(uintptr_t)raw;
    *out_tray_id = tray_id;
    return ZS_OK;
}

ZS_API void zmb_tray_close(uint64_t tray) {
    if (!zs_is_main() || !tray) return;
    zs_tray *raw = (zs_tray *)(uintptr_t)tray;
    th_slot *slot = find_slot_by_raw(raw);
    if (slot) {
        const uint64_t tid = slot->tray_id;
        slot->raw = NULL;
        slot->tray_id = 0;
        slot->popup_token = 0;
        slot->automation = false;
        purge_tray_events(tid);
    }
    zs_tray_free(raw);
}

ZS_API int32_t zmb_tray_icon(uint64_t tray, const uint8_t *png, size_t png_len, uint32_t templ) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!tray) return ZS_INVALID;
    const zs_span sp = {png_len ? png : NULL, (uint32_t)png_len};
    return zs_tray_icon((zs_tray *)(uintptr_t)tray, sp, templ);
}

// Binary decoder for TrayMenuEntry trees:
// Each node: u32 kind (1=item, 2=sep, 3=submenu), u32 command_id, u32 flags, u32 child_count,
// u32 label_len, label_bytes, then child_count nested nodes.
typedef struct th_reader {
    const uint8_t *at, *end;
    zs_menu_item *pool;
    uint32_t used;
    int bad;
} th_reader;

static uint32_t th_take_u32(th_reader *r) {
    uint32_t v = 0;
    if (r->end - r->at < 4) { r->bad = 1; return 0; }
    memcpy(&v, r->at, 4);
    r->at += 4;
    return v;
}

static zs_span th_take_span(th_reader *r) {
    const uint32_t len = th_take_u32(r);
    if (r->bad || (size_t)(r->end - r->at) < len) { r->bad = 1; return (zs_span){NULL, 0}; }
    const zs_span s = {len ? r->at : NULL, len};
    r->at += len;
    return s;
}

static const zs_menu_item *th_take_items(th_reader *r, uint32_t n, uint32_t depth) {
    if (n == 0) return NULL;
    if (depth > ZS_MENU_MAX_DEPTH || n > ZS_MENU_MAX_ITEMS - r->used) { r->bad = 1; return NULL; }
    zs_menu_item *out = r->pool + r->used;
    r->used += n;
    for (uint32_t i = 0; i < n && !r->bad; i++) {
        zs_menu_item *it = &out[i];
        it->kind = th_take_u32(r);
        it->role = ZS_ROLE_NONE;
        it->command_id = th_take_u32(r);
        it->flags = th_take_u32(r);
        it->child_count = th_take_u32(r);
        it->label = th_take_span(r);
        it->accel.mods = 0;
        it->accel.key = (zs_span){NULL, 0};
        it->children = th_take_items(r, it->child_count, depth + 1);
    }
    return out;
}

ZS_API int32_t zmb_tray_set_menu(uint64_t tray, const uint8_t *packed, size_t len, uint32_t top) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!tray) return ZS_INVALID;
    th_reader r = {.at = packed, .end = packed + len, .pool = calloc(ZS_MENU_MAX_ITEMS, sizeof(zs_menu_item))};
    if (!r.pool) return ZS_FAILED;
    const zs_menu_spec spec = {
        .items = th_take_items(&r, top, 1),
        .count = top,
        .flags = ZS_SPEC_STATIC,
    };
    const int rc = r.bad || r.at != r.end ? ZS_INVALID : zs_tray_menu((zs_tray *)(uintptr_t)tray, &spec);
    free(r.pool);
    return rc;
}

ZS_API int32_t zmb_tray_set_manual_click(uint64_t tray, int32_t manual) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!tray) return ZS_INVALID;
    return zs_tray_set_manual_click((zs_tray *)(uintptr_t)tray, manual);
}

ZS_API int32_t zmb_tray_popup_owned(uint64_t tray, uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!tray) return ZS_INVALID;
    zs_tray *raw = (zs_tray *)(uintptr_t)tray;
    th_slot *slot = find_slot_by_raw(raw);
    const uint64_t eff_token = token != 0 ? token : (slot ? slot->tray_id : 0);
    if (!eff_token) return ZS_INVALID;
    if (slot) slot->popup_token = eff_token;
    return zs_tray_popup(raw, eff_token);
}

ZS_API int32_t zmb_tray_info(uint64_t tray, float *out_bounds, size_t bounds_len, uint32_t *out_dark, uint32_t *out_visible) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!tray || !out_bounds || bounds_len < 4 || !out_dark || !out_visible) return ZS_INVALID;
    float b[4] = {0, 0, 0, 0};
    uint32_t dark = 0;
    const int rc = zs_tray_info((zs_tray *)(uintptr_t)tray, b, &dark);
    if (rc != ZS_OK) return rc;
    memcpy(out_bounds, b, sizeof b);
    *out_dark = dark ? 1u : 0u;
    *out_visible = (b[2] > 0.0f && b[3] > 0.0f) ? 1u : 0u;
    return ZS_OK;
}

ZS_API int32_t zmb_tray_poll_event(uint32_t *out_u32, size_t u32_len, uint64_t *out_tray_id, float *out_bounds, size_t bounds_len) {
    if (!zs_is_main()) return 0;
    if (g_q_count == 0 || !out_u32 || u32_len < 4 || !out_tray_id || !out_bounds || bounds_len < 4) return 0;
    const th_event ev = g_q[g_q_head];
    g_q_head = (g_q_head + 1) % TH_EV_CAP;
    g_q_count--;
    out_u32[0] = ev.kind;
    out_u32[1] = ev.command_id;
    out_u32[2] = ev.dark_mode;
    out_u32[3] = ev.visible;
    *out_tray_id = ev.tray_id;
    memcpy(out_bounds, ev.bounds, sizeof ev.bounds);
    return 1;
}

// 0: the first one there is, for a test that did not make the tray itself.
static th_slot *test_slot(uint64_t tray) {
    if (tray) return find_slot_by_raw((zs_tray *)(uintptr_t)tray);
    for (uint32_t i = 0; i < TH_MAX_TRAYS; i++) if (g_slots[i].raw) return &g_slots[i];
    return NULL;
}

ZS_API int32_t zmb_tray_set_automation(uint64_t tray, int32_t on) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    th_slot *slot = test_slot(tray);
    if (!slot) return ZS_INVALID;
    slot->automation = on != 0;
    return ZS_OK;
}

ZS_API int32_t zmb_tray_test_click(uint64_t tray, uint32_t kind) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    if (!zs_is_main()) return ZS_NOT_MAIN;
    th_slot *slot = test_slot(tray);
    if (!slot || !slot->automation) return ZS_UNAVAILABLE;
    return zs_tray_test_click(slot->raw, kind);
#else
    (void)tray; (void)kind;
    return ZS_UNAVAILABLE;
#endif
}

ZS_API int32_t zmb_tray_test_theme(uint64_t tray, uint32_t mode) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    if (!zs_is_main()) return ZS_NOT_MAIN;
    th_slot *slot = test_slot(tray);
    if (!slot || !slot->automation) return ZS_UNAVAILABLE;
    return zs_tray_test_appearance(slot->raw, mode);
#else
    (void)tray; (void)mode;
    return ZS_UNAVAILABLE;
#endif
}

ZS_API int32_t zmb_tray_test_menu(uint64_t tray, uint32_t command_id) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    if (!zs_is_main()) return ZS_NOT_MAIN;
    th_slot *slot = test_slot(tray);
    if (!slot || !slot->automation) return ZS_UNAVAILABLE;
    return zs_tray_test_choose_menu(slot->raw, command_id);
#else
    (void)tray; (void)command_id;
    return ZS_UNAVAILABLE;
#endif
}

ZS_API int32_t zmb_tray_test_hide(int32_t on) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    return zs_tray_test_hide(on);
#else
    (void)on;
    return ZS_UNAVAILABLE;
#endif
}
