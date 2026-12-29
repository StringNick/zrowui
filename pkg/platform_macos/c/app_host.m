// The menu bar and the notifications of an app written in Blood, and pictures and files from a pasteboard. What the user chooses waits in a
// small queue until the app's loop polls it. Main thread only.
#import <AppKit/AppKit.h>

#include <stdlib.h>
#include <string.h>

#include "loop.h"
#include "notifications_internal.h"

ZS_API int zmb_sink_start(void);  // panel_host.m

enum { AH_EV_NONE = 0, AH_EV_MENU = 1, AH_EV_NOTIFIED = 2, AH_EV_OPENED = 3, AH_EV_CAP = 64, AH_FAILED = 3 };

typedef struct ah_event {
    uint32_t kind, a, b;
    NSData *destination;
} ah_event;

static ah_event queue[AH_EV_CAP];
static uint32_t head, count;

static void push(ah_event ev) {
    if (count < AH_EV_CAP) queue[(head + count++) % AH_EV_CAP] = ev;
    zl_wake();
}

// ---- Menus ----

typedef struct ah_reader {
    const uint8_t *at, *end;
    zs_menu_item *pool;
    uint32_t used;
    int bad;
} ah_reader;

static uint32_t take_u32(ah_reader *r) {
    uint32_t v = 0;
    if (r->end - r->at < 4) { r->bad = 1; return 0; }
    memcpy(&v, r->at, 4);
    r->at += 4;
    return v;
}

static zs_span take_span(ah_reader *r) {
    const uint32_t len = take_u32(r);
    if (r->bad || (size_t)(r->end - r->at) < len) { r->bad = 1; return (zs_span){NULL, 0}; }
    const zs_span s = {len ? r->at : NULL, len};
    r->at += len;
    return s;
}

// An item: kind, role, command, flags, modifiers and the number of children, each a u32; the label and the key, each a u32 length and its
// bytes; then the children.
static const zs_menu_item *take_items(ah_reader *r, uint32_t n, uint32_t depth) {
    if (n == 0) return NULL;
    if (depth > ZS_MENU_MAX_DEPTH || n > ZS_MENU_MAX_ITEMS - r->used) { r->bad = 1; return NULL; }
    zs_menu_item *out = r->pool + r->used;
    r->used += n;
    for (uint32_t i = 0; i < n && !r->bad; i++) {
        zs_menu_item *it = &out[i];
        it->kind = take_u32(r);
        it->role = take_u32(r);
        it->command_id = take_u32(r);
        it->flags = take_u32(r);
        it->accel.mods = take_u32(r);
        it->child_count = take_u32(r);
        it->label = take_span(r);
        it->accel.key = take_span(r);
        it->children = take_items(r, it->child_count, depth + 1);
    }
    return out;
}

ZS_API int32_t zmb_menu_update(uint64_t menu, const uint8_t *packed, size_t len, uint32_t top, uint32_t *changes) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ah_reader r = {.at = packed, .end = packed + len, .pool = calloc(ZS_MENU_MAX_ITEMS, sizeof(zs_menu_item))};
    if (!r.pool) return ZS_FAILED;
    const zs_menu_spec spec = {.items = take_items(&r, top, 1), .count = top};
    const int rc = r.bad || r.at != r.end ? ZS_INVALID : zs_menu_update((zs_menu *)(uintptr_t)menu, &spec, changes);
    free(r.pool);
    return rc;
}

static zs_command_state *states;
static zs_command_table table;

// `pairs`: command id and ZS_CMD_* flags, ids ascending. A command that is missing is disabled.
ZS_API int32_t zmb_menu_set_states(const uint32_t *pairs, size_t words) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    const uint32_t n = (uint32_t)(words / 2);
    zs_command_state *next = calloc(n ? n : 1, sizeof *next);
    if (!next) return ZS_FAILED;
    memcpy(next, pairs, n * sizeof *next);
    const zs_command_table fresh = {next, n};
    if (!zs_command_table_valid(&fresh)) { free(next); return ZS_INVALID; }
    zs_command_state *old = states;
    states = next;
    table = fresh;
    zs_menu_set_state_table(&table);
    free(old);
    return ZS_OK;
}

static void on_command(void *user, uint32_t command_id, uint32_t source) {
    (void)user; (void)source;
    push((ah_event){.kind = AH_EV_MENU, .a = command_id});
}
ZS_API void zmb_menu_listen(void) { zs_menu_set_handler(on_command, NULL); }

static NSMenuItem *find(NSMenu *menu, uint32_t command_id) {
    for (NSMenuItem *it in menu.itemArray) {
        if (it.tag == (NSInteger)command_id && !it.hasSubmenu) return it;
        NSMenuItem *in = it.submenu ? find(it.submenu, command_id) : nil;
        if (in) return in;
    }
    return nil;
}

// Tests: chooses a command of the installed bar as a click does. 1 chosen, 0 disabled, -1 not there.
ZS_API int32_t zmb_menu_test_choose(uint32_t command_id) {
    NSMenuItem *it = zs_is_main() && command_id ? find(NSApp.mainMenu, command_id) : nil;
    if (!it) return -1;
    [it.menu update];
    if (!it.enabled) return 0;
    [it.menu performActionForItemAtIndex:[it.menu indexOfItem:it]];
    return 1;
}

// ---- Notifications ----

static void on_notified(void *user, uint64_t token, int32_t status, uint32_t value) {
    (void)user;
    push((ah_event){.kind = AH_EV_NOTIFIED, .a = (uint32_t)token, .b = status == ZS_OK ? value : AH_FAILED});
}

void zmb_notification_opened(NSData *destination) {
    push((ah_event){.kind = AH_EV_OPENED, .a = (uint32_t)destination.length, .destination = destination});
}

ZS_API int32_t zmb_notify_listen(void) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    const int up = zmb_sink_start();
    return up == ZS_OK ? zs_notifications_attach() : up;
}

// Asks the system for the permission (once; it remembers the answer) or posts. The answer is an event with `token`.
ZS_API int32_t zmb_notify(uint32_t op, const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len, uint32_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (title_len > UINT32_MAX || body_len > UINT32_MAX) return ZS_INVALID;
    const zs_span t = {title_len ? title : NULL, (uint32_t)title_len}, b = {body_len ? body : NULL, (uint32_t)body_len};
    const int up = zmb_sink_start();
    if (up != ZS_OK) return up;
    return zs_notifications_begin(op, t, b, token, on_notified, NULL);
}

ZS_API int32_t zmb_notify_post_to(const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len,
                                  const uint8_t *destination, size_t destination_len, uint32_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (title_len > UINT32_MAX || body_len > UINT32_MAX || destination_len > UINT32_MAX) return ZS_INVALID;
    const int up = zmb_sink_start();
    if (up != ZS_OK) return up;
    return zs_notifications_post_to((zs_span){title, (uint32_t)title_len}, (zs_span){body, (uint32_t)body_len},
                                    (zs_span){destination, (uint32_t)destination_len}, token, on_notified);
}

// 1: [kind, command id or token or destination byte length, answer]. Take the bytes before polling again.
static NSData *polled_destination;
ZS_API int32_t zmb_app_event_poll(uint32_t *out, size_t words) {
    if (!zs_is_main() || count == 0 || !out || words < 3) return 0;
    const ah_event ev = queue[head];
    polled_destination = ev.destination;
    queue[head].destination = nil;
    head = (head + 1) % AH_EV_CAP;
    count--;
    out[0] = ev.kind;
    out[1] = ev.a;
    out[2] = ev.b;
    return 1;
}

ZS_API int32_t zmb_app_event_destination(uint8_t *out, size_t cap) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!polled_destination || !out || cap < polled_destination.length) return ZS_INVALID;
    memcpy(out, polled_destination.bytes, polled_destination.length);
    polled_destination = nil;
    return ZS_OK;
}

// ---- Pictures and files from a pasteboard ----

static NSData *held;

static NSData *png_of(NSData *tiff) {
    NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:tiff];
    if (!rep || (uint64_t)rep.pixelsWide * (uint64_t)rep.pixelsHigh > ZS_IMAGE_MAX_PIXELS) return nil;
    return [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
}

// Reads one kind (ZS_REP_*) and holds it for `zmb_held_take`; a picture is always PNG. The status, and its size in `*need`.
ZS_API int32_t zmb_pb_hold(uint64_t pb, uint32_t kind, uint64_t *need) {
    held = nil;
    *need = 0;
    const zs_rep order = {.kind = kind};
    uint32_t index = 0, len = 0;
    uint8_t *data = NULL;
    int64_t change = 0;
    const int rc = zs_pb_read((zs_pb *)(uintptr_t)pb, &order, 1, &index, &data, &len, &change);
    if (rc != ZS_OK && rc != ZS_PENDING) { zs_free(data); return rc; }
    @autoreleasepool {
        NSData *bytes = [NSData dataWithBytes:data length:len];
        held = rc == ZS_PENDING ? png_of(bytes) : bytes;
    }
    zs_free(data);
    if (!held) return ZS_FORMAT_UNAVAILABLE;
    *need = held.length;
    return ZS_OK;
}

ZS_API int32_t zmb_tiff_hold(const uint8_t *tiff, size_t len, uint64_t *need) {
    *need = 0;
    @autoreleasepool { held = png_of([NSData dataWithBytes:tiff length:len]); }
    if (!held) return ZS_FORMAT_UNAVAILABLE;
    *need = held.length;
    return ZS_OK;
}

ZS_API int32_t zmb_held_take(uint8_t *out, size_t cap) {
    if (!held || cap < held.length) return ZS_INVALID;
    memcpy(out, held.bytes, held.length);
    held = nil;
    return ZS_OK;
}

// ---- App delegate lifecycle queue (app.m) for Pure-Blood hosts ----

enum {
    AH_LIFE_NONE = 0,
    AH_LIFE_QUIT = 1,
    AH_LIFE_ACTIVE = 2,
    AH_LIFE_REOPEN = 3,
    AH_LIFE_OPEN_URLS = 4,
    AH_LIFE_OPEN_FILES = 5,
    AH_LIFE_CAP = 64,
};

typedef struct ah_life_ev {
    uint32_t kind, a, b, c;
    uint8_t *bytes;
    uint32_t len;
} ah_life_ev;

static ah_life_ev life_q[AH_LIFE_CAP];
static uint32_t life_head, life_count;
static bool life_installed;

static void life_clear(void) {
    for (uint32_t i = 0; i < life_count; i++) {
        uint32_t idx = (life_head + i) % AH_LIFE_CAP;
        free(life_q[idx].bytes);
        life_q[idx].bytes = NULL;
    }
    life_head = 0;
    life_count = 0;
}

static void life_push(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, const uint8_t *bytes, uint32_t len) {
    if (life_count == AH_LIFE_CAP) {
        free(life_q[life_head].bytes);
        life_q[life_head].bytes = NULL;
        life_head = (life_head + 1) % AH_LIFE_CAP;
        life_count--;
    }
    uint32_t slot = (life_head + life_count++) % AH_LIFE_CAP;
    uint8_t *copy = NULL;
    if (bytes && len > 0) {
        copy = (uint8_t *)malloc(len);
        if (copy) memcpy(copy, bytes, len);
        else len = 0;
    }
    life_q[slot] = (ah_life_ev){ .kind = kind, .a = a, .b = b, .c = c, .bytes = copy, .len = len };
    zl_wake();
}

static void life_on_quit(void *user, uint32_t token, uint32_t kind) {
    (void)user;
    life_push(AH_LIFE_QUIT, token, kind, (uint32_t)(zs_app_quit_is_repeat() ? 1 : 0), NULL, 0);
}

static void life_on_active(void *user, uint32_t active) {
    (void)user;
    life_push(AH_LIFE_ACTIVE, active, 0, 0, NULL, 0);
}

static void life_on_reopen(void *user, uint32_t has_visible_windows) {
    (void)user;
    if (!has_visible_windows) zs_app_activate_front();
    life_push(AH_LIFE_REOPEN, has_visible_windows, 0, 0, NULL, 0);
}

static void life_on_open_urls(void *user, const uint8_t *bytes, uint32_t len) {
    (void)user;
    life_push(AH_LIFE_OPEN_URLS, 0, 0, 0, bytes, len);
}

static void life_on_open_files(void *user, const uint8_t *bytes, uint32_t len) {
    (void)user;
    life_push(AH_LIFE_OPEN_FILES, 0, 0, 0, bytes, len);
}

ZS_API int32_t zmb_app_delegate_install(void) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (life_installed) return ZS_OK;
    life_clear();
    zs_app_host h = {
        .user = NULL,
        .on_quit_request = life_on_quit,
        .on_active = life_on_active,
        .on_reopen = life_on_reopen,
        .on_open_urls = life_on_open_urls,
    };
    int rc = zs_app_install(&h);
    if (rc != ZS_OK) return rc;
    zs_app_set_open_files_handler(life_on_open_files, NULL);
    life_installed = true;
    return ZS_OK;
}

ZS_API void zmb_app_delegate_uninstall(void) {
    if (!zs_is_main()) return;
    life_installed = false;
    zs_app_uninstall();
    life_clear();
}

ZS_API int32_t zmb_app_lifecycle_poll(uint32_t *out_words, size_t words, uint8_t *out_bytes, size_t bytes_cap, uint32_t *out_bytes_len) {
    if (out_bytes_len) *out_bytes_len = 0;
    if (life_count == 0 || !out_words || words < 4) return 0;
    ah_life_ev *ev = &life_q[life_head];
    if (out_bytes_len) *out_bytes_len = ev->len;
    if (ev->len > bytes_cap || (ev->bytes && ev->len > 0 && !out_bytes)) return 2;
    out_words[0] = ev->kind;
    out_words[1] = ev->a;
    out_words[2] = ev->b;
    out_words[3] = ev->c;
    if (ev->bytes && ev->len > 0) {
        memcpy(out_bytes, ev->bytes, ev->len);
    }
    free(ev->bytes);
    ev->bytes = NULL;
    ev->len = 0;
    life_head = (life_head + 1) % AH_LIFE_CAP;
    life_count--;
    return 1;
}

// Test helper: drives the installed ZSAppDelegate directly on the main thread without spawning external apps or windows.
// op: 1 user quit, 2 system quit, 3 reopen(arg), 4 active(arg), 5 openFiles(path), 6 openURLs(file url path), 7 the quit event of a logout,
// 8 what the last of those was told: 1 accepted, 2 refused
ZS_API int32_t zmb_app_test_drive(uint32_t op, uint32_t arg, const uint8_t *bytes, size_t len) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (op == 7) return zs_app_test_quit_event();
    if (op == 8) return (int32_t)zs_app_test_quit_answer();
    ZSAppDelegate *del = zs_app_delegate_for_test();
    if (!del) return ZS_UNAVAILABLE;
    @autoreleasepool {
        if (op == 1) {
            NSApplicationTerminateReply r = [del applicationShouldTerminate:NSApp];
            return r == NSTerminateCancel ? 0 : (int32_t)r;
        }
        if (op == 2) {
            int rc = zs_app_test_system_quit();
            return rc;
        }
        if (op == 3) {
            BOOL ok = [del applicationShouldHandleReopen:NSApp hasVisibleWindows:(arg != 0)];
            return ok ? 1 : 0;
        }
        if (op == 4) {
            NSNotification *n = [NSNotification notificationWithName:(arg ? NSApplicationDidBecomeActiveNotification : NSApplicationDidResignActiveNotification) object:NSApp];
            if (arg) [del applicationDidBecomeActive:n];
            else [del applicationDidResignActive:n];
            return ZS_OK;
        }
        if (op == 5) {
            NSString *p = len ? [[NSString alloc] initWithBytes:bytes length:len encoding:NSUTF8StringEncoding] : nil;
            if (!p) return ZS_INVALID;
            [del application:NSApp openFiles:@[p]];
            return ZS_OK;
        }
        if (op == 6) {
            NSString *p = len ? [[NSString alloc] initWithBytes:bytes length:len encoding:NSUTF8StringEncoding] : nil;
            if (!p) return ZS_INVALID;
            NSURL *u = [NSURL fileURLWithPath:p];
            if (!u) return ZS_INVALID;
            [del application:NSApp openURLs:@[u]];
            return ZS_OK;
        }
        return ZS_INVALID;
    }
}

// ---- Standalone critical NSAlert error dialog (for boot / fatal errors before a window exists) ----

static bool alert_error_hidden;
static uint32_t alert_error_hidden_count;

ZS_API void zmb_alert_error_test_hidden(int32_t on) {
    if (!zs_is_main()) return;
    alert_error_hidden = on != 0;
    if (on) alert_error_hidden_count = 0;
}

ZS_API uint32_t zmb_alert_error_test_count(void) {
    return zs_is_main() ? alert_error_hidden_count : 0u;
}

ZS_API int32_t zmb_alert_error(const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        NSString *t = (title && title_len > 0)
            ? [[NSString alloc] initWithBytes:title length:title_len encoding:NSUTF8StringEncoding]
            : @"Error";
        NSString *b = (body && body_len > 0)
            ? [[NSString alloc] initWithBytes:body length:body_len encoding:NSUTF8StringEncoding]
            : @"";
        if (!t) t = @"Error";
        if (!b) b = @"";
        if (alert_error_hidden) {
            alert_error_hidden_count++;
            return ZS_OK;
        }
        CFDictionaryRef session = CGSessionCopyCurrentDictionary();
        if (!session) return ZS_UNAVAILABLE;
        CFRelease(session);
        [NSApplication sharedApplication];
        if (NSApp.activationPolicy != NSApplicationActivationPolicyRegular) {
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        }
        if (@available(macOS 14.0, *)) {
            [NSApp activate];
        } else {
            [NSApp activateIgnoringOtherApps:YES];
        }
        NSAlert *alert = [NSAlert new];
        alert.alertStyle = NSAlertStyleCritical;
        alert.messageText = t;
        alert.informativeText = b;
        [alert addButtonWithTitle:@"OK"];
        [alert runModal];
        return ZS_OK;
    }
}
