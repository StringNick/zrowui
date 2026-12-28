// File panels for apps written in Blood: starts a panel (panels.m) as a sheet of an open window and keeps its result until it is polled.
// Main thread only. The services sink is shared: the results of the panels begun here stay here, everything else goes to the callbacks
// given to zmb_services_start, which may come before or after the first panel.
#import <AppKit/AppKit.h>

#include <stdlib.h>
#include <string.h>

#include "loop.h"
#include "services_internal.h"
#include "window.h"

#define PH_TOKEN_BIT (1ull << 63) // no wire request id has it

typedef struct ph_panel {
    uint64_t token;
    int32_t status;
    uint32_t count;
    bool done;
    uint8_t *packed; // each path: u32 length, bytes
    size_t len;
    struct ph_panel *next;
} ph_panel;

static ph_panel *panels;
static uint64_t next_token;
static zs_completions app_sink;
static bool sink_on, app_on, hidden;

static ph_panel *find(uint64_t token) {
    for (ph_panel *p = panels; p; p = p->next)
        if (p->token == token) return p;
    return NULL;
}

static void drop(uint64_t token) {
    for (ph_panel **at = &panels; *at; at = &(*at)->next) {
        if ((*at)->token != token) continue;
        ph_panel *p = *at;
        *at = p->next;
        free(p->packed);
        free(p);
        return;
    }
}

static void on_panel(void *user, uint64_t token, const zs_panel_result *r) {
    (void)user;
    ph_panel *p = find(token);
    if (!p) {
        if (app_on) app_sink.panel(app_sink.user, token, r);
        return;
    }
    p->done = true;
    p->status = r->status;
    if (r->status != ZS_OK) {
        zl_wake();
        return;
    }
    size_t len = 0;
    for (uint32_t i = 0; i < r->count; i++) len += 4 + r->paths[i].len;
    p->packed = malloc(len ? len : 1);
    if (!p->packed) {
        p->status = ZS_FAILED;
        zl_wake();
        return;
    }
    for (uint32_t i = 0; i < r->count; i++) {
        memcpy(p->packed + p->len, &r->paths[i].len, 4);
        memcpy(p->packed + p->len + 4, r->paths[i].ptr, r->paths[i].len);
        p->len += 4 + r->paths[i].len;
    }
    p->count = r->count;
    zl_wake();
}
static void on_url(void *user, uint64_t token, int32_t status) {
    (void)user;
    if (app_on) app_sink.url(app_sink.user, token, status);
}
ZS_API int zmb_tray_handle_popup(uint64_t token, int32_t status, uint32_t command_id); // tray_host.m

static void on_popup(void *user, uint64_t token, int32_t status, uint32_t command_id) {
    (void)user;
    if (zmb_tray_handle_popup(token, status, command_id)) return;
    if (app_on) app_sink.popup(app_sink.user, token, status, command_id);
}
static void on_notification(void *user, uint32_t kind, zs_span id, zs_span action) {
    (void)user;
    if (app_on && app_sink.notification) app_sink.notification(app_sink.user, kind, id, action);
}

// Starts the services with the sink above unless they run already.
ZS_API int zmb_sink_start(void);
int zmb_sink_start(void) {
    if (sink_on && zs_generation() != 0) return ZS_OK;
    sink_on = false;
    if (zs_generation() == 0) {
        app_on = false;
        memset(&app_sink, 0, sizeof app_sink);
    }
    const zs_completions c = {.panel = on_panel, .url = on_url, .popup = on_popup, .notification = on_notification};
    const int rc = zs_services_start(&c);
    sink_on = rc == ZS_OK;
    return rc;
}

ZS_API int32_t zmb_services_start(uint64_t user, uint64_t panel, uint64_t url, uint64_t popup, uint64_t notif) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!panel || !url || !popup) return ZS_INVALID;
    if (app_on) return ZS_UNAVAILABLE;
    const int rc = zmb_sink_start();
    if (rc != ZS_OK) return rc;
    app_sink = (zs_completions){
        .user = (void *)(uintptr_t)user,
        .panel = (void (*)(void *, uint64_t, const zs_panel_result *))(uintptr_t)panel,
        .url = (void (*)(void *, uint64_t, int32_t))(uintptr_t)url,
        .popup = (void (*)(void *, uint64_t, int32_t, uint32_t))(uintptr_t)popup,
        .notification = (void (*)(void *, uint32_t, zs_span, zs_span))(uintptr_t)notif,
    };
    app_on = true;
    return ZS_OK;
}
ZS_API void zmb_services_stop(void) {
    if (!zs_is_main()) return;
    zs_services_stop(); // completes what is open while the sink still stands
    sink_on = app_on = false;
    memset(&app_sink, 0, sizeof app_sink);
}

// `packed`: title, message, button, default name, default folder, then the types; each a u32 length and its bytes.
ZS_API int32_t zmb_panel_open(uint64_t win, uint32_t kind, uint32_t flags, const uint8_t *packed, size_t len, uint32_t type_count, uint64_t *out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out || type_count > ZS_PANEL_MAX_TYPES) return ZS_INVALID;
    // Always a sheet of a window on screen: a run without a window can never put a panel there.
    void *parent = zw_native_window(win);
    if (!hidden && (!parent || !((__bridge NSWindow *)parent).isVisible)) return ZS_UNAVAILABLE;
    zs_span s[5 + ZS_PANEL_MAX_TYPES];
    size_t at = 0;
    for (uint32_t i = 0; i < 5 + type_count; i++) {
        uint32_t n;
        if (len - at < 4) return ZS_INVALID;
        memcpy(&n, packed + at, 4);
        at += 4;
        if (len - at < n) return ZS_INVALID;
        s[i] = (zs_span){packed + at, n};
        at += n;
    }
    const int up = zmb_sink_start();
    if (up != ZS_OK) return up;
    const zs_panel_opts o = {.kind = kind, .flags = flags, .title = s[0], .message = s[1], .button = s[2], .default_name = s[3],
                             .default_dir = s[4], .types = type_count ? s + 5 : NULL, .type_count = type_count};
    zs_panel *panel = NULL;
    int rc = zs_panel_new(&o, &panel);
    if (rc != ZS_OK) return rc;
    ph_panel *p = calloc(1, sizeof *p);
    if (!p) { zs_panel_destroy(panel); return ZS_FAILED; }
    p->token = PH_TOKEN_BIT | ++next_token;
    p->next = panels;
    panels = p;
    rc = zs_panel_begin(panel, parent, p->token);
    if (rc != ZS_OK) {
        drop(p->token);
        zs_panel_destroy(panel);
        return rc;
    }
    *out = p->token;
    return ZS_OK;
}

// 0: still open. 1: finished, `status` and the packed paths are written and the record is gone. 2: `out` is shorter than `need`, nothing taken.
// -1: no such panel.
ZS_API int32_t zmb_panel_poll(uint64_t token, uint8_t *out, size_t cap, int32_t *status, uint32_t *count, uint64_t *need) {
    if (!zs_is_main()) return -1;
    ph_panel *p = find(token);
    if (!p) return -1;
    if (!p->done) return 0;
    *need = p->len;
    if (p->len > cap) return 2;
    if (p->len) memcpy(out, p->packed, p->len);
    *status = p->status;
    *count = p->count;
    drop(token);
    return 1;
}

ZS_API void zmb_panel_test_hidden(int32_t on) {
    if (!zs_is_main()) return;
    hidden = on != 0;
    zs_panel_test_hidden(on);
}
