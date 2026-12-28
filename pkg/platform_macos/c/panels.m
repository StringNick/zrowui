// See services.h (file panels). Objective-C with ARC; main thread only. Panels are always started with a begin...
// completionHandler: form and never runModal, so there is no nested modal session to unwind at stop.
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <time.h>

#include "services_internal.h"

static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

@implementation ZSPanel
@end
@implementation ZSAccess
@end

static NSMutableArray<ZSPanel *> *open_panels;  // begun, not finished; main thread
static bool hidden_mode;

@implementation ZSAlert
@end
static NSMutableArray<ZSAlert *> *open_alerts;

int zs_alerts_window_blocked(void *window) {
    if (!zs_is_main() || !window) return 0;
    NSWindow *parent = (__bridge NSWindow *)window;
    for (ZSAlert *h in open_alerts) if (h.parent == parent && !h.finished) return 1;
    return parent.attachedSheet != nil;
}
ZSAlert *zs_alert_for_token(uint64_t token) {
    if (!zs_is_main()) return nil;
    for (ZSAlert *h in open_alerts) if (h.token == token && !h.finished) return h;
    return nil;
}
static void alert_finish(ZSAlert *h, int32_t status, uint32_t index) {
    if (!h || h.finished) return;
    h.finished = YES;
    [open_alerts removeObject:h];
    zs_alert_done done = h.done;
    void *user = h.user;
    h.done = NULL;
    h.user = NULL;
    h.parent = nil;
    if (done && zs_generation() == h.generation) done(user, h.token, status, index);
}
void zs_alert_response(ZSAlert *h, NSModalResponse response) {
    if (!zs_is_main() || !h || h.finished) return;
    if (response >= NSAlertFirstButtonReturn && response < NSAlertFirstButtonReturn + h.count)
        alert_finish(h, ZS_OK, (uint32_t)(response - NSAlertFirstButtonReturn));
    else if (response == NSModalResponseCancel || response == NSModalResponseAbort)
        alert_finish(h, ZS_OK, UINT32_MAX);
    else alert_finish(h, ZS_FAILED, UINT32_MAX);
}
static void alert_end(ZSAlert *h, int32_t status, uint32_t index) {
    if (!h || h.finished) return;
    NSWindow *parent = h.parent;
    alert_finish(h, status, index);  // invalidate before AppKit can call its completion reentrantly
    if (!h.hidden && parent) [parent endSheet:h.alert.window returnCode:NSModalResponseAbort];
}
static NSString *alert_text(zs_span span, uint32_t limit, bool required) {
    if (span.len > limit || (required && !span.len) || (span.len && (!span.ptr || memchr(span.ptr, 0, span.len)))) return nil;
    return zs_string(span);
}
int zs_alert_begin(void *parent_window, uint64_t token, uint32_t style, zs_span message, zs_span informative,
                   const zs_span *labels, uint32_t count, uint32_t default_button, uint32_t cancel_button,
                   zs_alert_done done, void *user) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    // A10: in hidden mode an alert may have no NSWindow (a headless test window node); the caller then checks BUSY per window node.
    if ((!parent_window && !hidden_mode) || !token || !done || !labels || style > 1 || count < 1 || count > 3 || default_button >= count ||
        (cancel_button != UINT32_MAX && cancel_button >= count)) return ZS_INVALID;
    if (!zs_generation()) return ZS_UNAVAILABLE;
    NSWindow *parent = parent_window ? (__bridge NSWindow *)parent_window : nil;
    if (!hidden_mode && (!parent.isVisible || parent.isMiniaturized)) return ZS_UNAVAILABLE;
    if (parent && zs_alerts_window_blocked(parent_window)) return ZS_CHANGED;
    if (open_alerts.count >= 64) return ZS_LIMIT;
    NSString *msg = alert_text(message, 4096, true), *info = alert_text(informative, 4096, false);
    if (!msg || !info) return ZS_INVALID;
    NSMutableArray<NSString *> *titles = [NSMutableArray array];
    for (uint32_t i = 0; i < count; i++) {
        NSString *label = alert_text(labels[i], 256, true);
        if (!label) return ZS_INVALID;
        [titles addObject:label];
    }
    ZSAlert *h = [ZSAlert new];
    h.alert = [NSAlert new];
    h.alert.alertStyle = style ? NSAlertStyleCritical : NSAlertStyleInformational;
    h.alert.messageText = msg;
    h.alert.informativeText = info;
    for (NSString *title in titles) {
        NSButton *b = [h.alert addButtonWithTitle:title];
        b.keyEquivalent = @"";  // roles are explicit indices, never inferred from localized labels
    }
    h.alert.buttons[default_button].keyEquivalent = @"\r";
    if (cancel_button != UINT32_MAX) h.alert.buttons[cancel_button].keyEquivalent = @"\x1b";
    // A default button may also be the cancel button: the window default cell still handles Enter.
    h.alert.window.defaultButtonCell = (NSButtonCell *)h.alert.buttons[default_button].cell;
    h.parent = parent;
    h.token = token;
    h.generation = zs_generation();
    h.count = count;
    h.defaultButton = default_button;
    h.cancelButton = cancel_button;
    h.done = done;
    h.user = user;
    h.hidden = hidden_mode;
    h.style = style;
    h.messageText = msg;
    h.informativeText = info;
    h.labels = titles;
    h.beganNs = now_ns();
    if (!open_alerts) open_alerts = [NSMutableArray array];
    [open_alerts addObject:h];
    if (!h.hidden) [h.alert beginSheetModalForWindow:parent completionHandler:^(NSModalResponse response) {
        zs_alert_response(h, response);
    }];
    return ZS_OK;
}
int zs_alert_cancel_token(uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSAlert *h = zs_alert_for_token(token);
    if (!h) return ZS_INVALID;
    alert_end(h, ZS_CANCELED, UINT32_MAX);
    return ZS_OK;
}
void zs_alerts_cancel_all(void) {
    if (!zs_is_main()) return;
    for (ZSAlert *h in [open_alerts copy]) alert_end(h, ZS_CANCELED, UINT32_MAX);
}
void zs_alerts_window_closing(void *window) {
    if (!zs_is_main() || !window) return;
    for (ZSAlert *h in [open_alerts copy]) if (h.parent == (__bridge NSWindow *)window) alert_end(h, ZS_OK, UINT32_MAX);
}
uint64_t zs_alert_latest_token(void) {
    if (!zs_is_main()) return 0;
    return open_alerts.lastObject.token;
}
int zs_alert_test_choose(uint64_t token, uint32_t index) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSAlert *h = zs_alert_for_token(token);
    if (!h || (index != UINT32_MAX && index >= h.count)) return ZS_INVALID;
    alert_end(h, ZS_OK, index);
    return ZS_OK;
}
int zs_alert_test_key(uint64_t token, uint32_t key) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSAlert *h = zs_alert_for_token(token);
    if (!h || key > 1 || (key == 1 && h.cancelButton == UINT32_MAX)) return ZS_INVALID;
    return zs_alert_test_choose(token, key ? h.cancelButton : h.defaultButton);
}

static ZSPanel *panel_of(zs_panel *p) { return p ? (__bridge ZSPanel *)p : nil; }

static NSArray<UTType *> *resolve_types(const zs_span *types, uint32_t count, bool *ok) {
    *ok = true;
    if (count == 0) return nil;
    if (count > ZS_PANEL_MAX_TYPES || !types) { *ok = false; return nil; }
    NSMutableArray<UTType *> *out = [NSMutableArray array];
    for (uint32_t i = 0; i < count; i++) {
        NSString *s = zs_string(types[i]);
        if (!s || s.length == 0) { *ok = false; return nil; }
        if ([s isEqualToString:@"*"]) {
            if (count != 1) *ok = false;  // "*" next to other entries has no meaning
            return nil;                   // every type
        }
        UTType *t = nil;
        if ([s hasPrefix:@"."]) {
            NSString *ext = [s substringFromIndex:1];
            if (ext.length == 0 || [ext containsString:@"."] || [ext containsString:@"/"]) { *ok = false; return nil; }
            t = [UTType typeWithFilenameExtension:ext];
        } else {
            t = [UTType typeWithIdentifier:s];
        }
        if (!t) { *ok = false; return nil; }
        [out addObject:t];
    }
    return out;
}

int zs_panel_new(const zs_panel_opts *o, zs_panel **out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!o || !out || (o->flags & ~(uint32_t)ZS_PANEL_ALL)) return ZS_INVALID;
    const bool open = o->kind == ZS_PANEL_OPEN;
    if (!open && o->kind != ZS_PANEL_SAVE) return ZS_INVALID;
    if (open && !(o->flags & (ZS_PANEL_FILES | ZS_PANEL_DIRECTORIES))) return ZS_INVALID;
    if (!open && (o->flags & (ZS_PANEL_MULTIPLE | ZS_PANEL_FILES | ZS_PANEL_DIRECTORIES | ZS_PANEL_PERSIST))) return ZS_INVALID;
    NSString *title = zs_string(o->title), *message = zs_string(o->message), *button = zs_string(o->button);
    NSString *name = zs_string(o->default_name), *dir = zs_string(o->default_dir);
    if (!title || !message || !button || !name || !dir) return ZS_INVALID;
    if (dir.length && ![dir hasPrefix:@"/"]) return ZS_INVALID;
    if ([name containsString:@"/"]) return ZS_INVALID;
    bool types_ok;
    NSArray<UTType *> *types = resolve_types(o->types, o->type_count, &types_ok);
    if (!types_ok) return ZS_INVALID;

    NSSavePanel *panel = open ? [NSOpenPanel openPanel] : [NSSavePanel savePanel];
    // Order matters: AppKit resets canChooseDirectories to NO when allowedContentTypes or
    // treatsFilePackagesAsDirectories is set afterwards (observed on this macOS), so the open-only flags come last.
    if (types) panel.allowedContentTypes = types;
    panel.treatsFilePackagesAsDirectories = (o->flags & ZS_PANEL_PACKAGES) != 0;
    if (title.length) panel.title = title;
    if (message.length) panel.message = message;
    if (button.length) panel.prompt = button;
    panel.showsHiddenFiles = (o->flags & ZS_PANEL_HIDDEN) != 0;
    panel.canCreateDirectories = (o->flags & ZS_PANEL_CREATE_DIRS) != 0;
    if (dir.length) {
        BOOL isDir = NO;
        if ([[NSFileManager defaultManager] fileExistsAtPath:dir isDirectory:&isDir] && isDir)
            panel.directoryURL = [NSURL fileURLWithPath:dir isDirectory:YES];
    }
    if (!open && name.length) panel.nameFieldStringValue = name;
    if (open) {
        NSOpenPanel *op = (NSOpenPanel *)panel;
        op.canChooseFiles = (o->flags & ZS_PANEL_FILES) != 0;
        op.canChooseDirectories = (o->flags & ZS_PANEL_DIRECTORIES) != 0;
        op.allowsMultipleSelection = (o->flags & ZS_PANEL_MULTIPLE) != 0;
    }

    ZSPanel *h = [ZSPanel new];
    h.panel = panel;
    h.kind = o->kind;
    h.flags = o->flags;
    h.titleText = title;
    h.messageText = message;
    h.promptText = button;
    h.defaultName = name;
    h.defaultDir = dir;
    h.types = types;
    NSMutableArray<NSString *> *specs = [NSMutableArray array];
    for (uint32_t i = 0; i < o->type_count; i++) [specs addObject:zs_string(o->types[i])];  // each resolved above, so valid UTF-8
    h.typeSpecs = specs;
    *out = (zs_panel *)CFBridgingRetain(h);
    return ZS_OK;
}

int zs_panel_destroy(zs_panel *panel) {
    if (!panel) return ZS_OK;
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (panel_of(panel).begun) return ZS_INVALID;  // the shim owns a begun panel until it completes
    ZSPanel *h = CFBridgingRelease(panel);
    (void)h;
    return ZS_OK;
}

void zs_panel_test_hidden(int on) { hidden_mode = on != 0; }

int zs_panel_begin(zs_panel *panel, void *parent_window, uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSPanel *h = panel_of(panel);  // not retained: ownership moves only once every check passed
    if (!h || h.begun) return ZS_INVALID;
    const uint64_t gen = zs_generation();
    if (!gen) return ZS_UNAVAILABLE;
    h = CFBridgingRelease(panel);
    h.begun = YES;
    h.token = token;
    h.generation = gen;
    h.beganNs = now_ns();
    h.hidden = hidden_mode;
    if (!open_panels) open_panels = [NSMutableArray array];
    [open_panels addObject:h];
    NSWindow *parent = parent_window ? (__bridge NSWindow *)parent_window : nil;
    h.sheet = parent && parent.isVisible;
    if (hidden_mode) return ZS_OK;
    if (h.sheet) {
        h.parent = parent;
        [h.panel beginSheetModalForWindow:parent completionHandler:^(NSModalResponse r) { zs_panel_finish(h, r, nil); }];
    } else {
        [NSApp activateIgnoringOtherApps:YES];
        [h.panel beginWithCompletionHandler:^(NSModalResponse r) { zs_panel_finish(h, r, nil); }];
    }
    return ZS_OK;
}

static bool encode_ok(NSArray<NSURL *> *urls, bool persist, NSMutableArray<NSString *> *paths, NSMutableArray<NSData *> *marks, int *status) {
    uint64_t total = 0;
    if (urls.count > ZS_PANEL_MAX_PATHS) { *status = ZS_LIMIT; return false; }
    for (NSURL *u in urls) {
        NSString *path = u.path;
        if (!u.isFileURL || !path) { *status = ZS_FAILED; return false; }
        [paths addObject:path];
        total += [path lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (persist) {
            NSData *b = [u bookmarkDataWithOptions:NSURLBookmarkCreationWithSecurityScope includingResourceValuesForKeys:nil relativeToURL:nil error:nil];
            if (!b) { *status = ZS_FAILED; return false; }
            [marks addObject:b];
            total += b.length;
        }
        if (total > ZS_MAX_RESULT_BYTES) { *status = ZS_LIMIT; return false; }
    }
    return true;
}

void zs_panel_finish(ZSPanel *h, NSModalResponse response, NSArray<NSURL *> *urls) {
    if (!h || h.finished) return;
    h.finished = YES;
    [open_panels removeObject:h];
    const uint64_t token = h.token, gen = h.generation;
    h.parent = nil;
    zs_panel_result res = {.status = ZS_CANCELED};
    NSMutableArray<NSString *> *paths = [NSMutableArray array];
    NSMutableArray<NSData *> *marks = [NSMutableArray array];
    if (response == NSModalResponseOK) {
        if (!urls) {
            if (h.kind == ZS_PANEL_OPEN) urls = ((NSOpenPanel *)h.panel).URLs;
            else urls = h.panel.URL ? @[ h.panel.URL ] : @[];
        }
        int st = ZS_OK;
        if (urls.count == 0) st = ZS_FAILED;  // OK without a selection is not a result
        else if (!encode_ok(urls, (h.flags & ZS_PANEL_PERSIST) != 0, paths, marks, &st)) {}
        res.status = st;
        if (st != ZS_OK) { [paths removeAllObjects]; [marks removeAllObjects]; }
    }
    const NSUInteger n = paths.count;
    zs_span *spans = calloc(n ? n * 2 : 1, sizeof(zs_span));
    res.count = (uint32_t)n;
    if (n && spans) {
        for (NSUInteger i = 0; i < n; i++) {
            spans[i] = (zs_span){paths[i].UTF8String, (uint32_t)[paths[i] lengthOfBytesUsingEncoding:NSUTF8StringEncoding]};
            if (marks.count) spans[n + i] = (zs_span){marks[i].bytes, (uint32_t)marks[i].length};
        }
        res.paths = spans;
        res.bookmarks = marks.count ? spans + n : NULL;
    } else if (n) {
        res.status = ZS_FAILED;
        res.count = 0;
    }
    const zs_completions *sink = zs_sink();
    if (sink && zs_generation() == gen) sink->panel(sink->user, token, &res);  // else dropped: services stopped meanwhile
    free(spans);
}

// Dismisses the panel in AppKit, then completes it ourselves: the AppKit completion handler runs on a later run loop turn (or
// never, if nothing spins), and the once flag in zs_panel_finish makes whichever comes second a no-op.
static void cancel_one(ZSPanel *h) {
    if (!hidden_mode) {
        if (h.parent) [h.parent endSheet:h.panel returnCode:NSModalResponseCancel];
        else [h.panel cancel:nil];
    }
    zs_panel_finish(h, NSModalResponseCancel, nil);
}

void zs_panel_cancel(zs_panel *panel) {
    if (!zs_is_main()) return;
    ZSPanel *h = panel_of(panel);
    if (!h || !h.begun || h.finished) return;
    cancel_one(h);
}

void zs_panels_cancel_all(void) {
    if (!zs_is_main()) return;
    for (ZSPanel *h in [open_panels copy]) cancel_one(h);
}

void zs_panels_window_closing(void *window) {
    if (!zs_is_main() || !window) return;
    NSWindow *w = (__bridge NSWindow *)window;
    for (ZSPanel *h in [open_panels copy])
        if (h.parent == w) cancel_one(h);
}

zs_panel *zs_panel_for_token(uint64_t token) {
    if (!zs_is_main()) return NULL;
    for (ZSPanel *h in open_panels)
        if (h.token == token && h.begun && !h.finished) return (__bridge zs_panel *)h;
    return NULL;
}

uint64_t zs_panel_latest_token(void) {
    if (!zs_is_main()) return 0;
    for (ZSPanel *h in [open_panels reverseObjectEnumerator])
        if (h.begun && !h.finished) return h.token;
    return 0;
}

int zs_panel_cancel_token(uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    zs_panel *p = zs_panel_for_token(token);
    if (!p) return ZS_INVALID;
    zs_panel_cancel(p);
    return ZS_OK;
}

int zs_panel_test_visible(zs_panel *panel) {
    ZSPanel *h = panel_of(panel);
    if (!zs_is_main() || !h || hidden_mode || !h.begun || h.finished) return 0;
    return h.panel.isVisible ? 1 : 0;
}

int zs_panel_test_action(zs_panel *panel, int ok, zs_span name) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSPanel *h = panel_of(panel);
    if (!h || !h.begun || h.finished || hidden_mode) return ZS_INVALID;
    if (!ok) { [h.panel cancel:nil]; return ZS_OK; }
    NSString *n = zs_string(name);
    if (!n) return ZS_INVALID;
    if (h.kind == ZS_PANEL_SAVE && n.length) h.panel.nameFieldStringValue = n;
    // A sheet ends OK through its parent. Observed in the GUI check (macOS 27, the sheet showing, the app activated and key): `ok:` on the
    // remote panel blocks the main thread and never answers, and a name set on the panel after it showed is not what its URL reports (the
    // default name comes back), so the typed-name path cannot be driven from here; only the OK end of the sheet is. A free panel is
    // answered by ok:.
    if (h.parent) [h.parent endSheet:h.panel returnCode:NSModalResponseOK];
    else [h.panel ok:nil];
    return ZS_OK;
}

int zs_panel_test_complete(zs_panel *panel, int ok, const zs_span *paths, uint32_t count) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSPanel *h = panel_of(panel);
    if (!h || !h.begun || h.finished || (count && !paths)) return ZS_INVALID;
    NSMutableArray<NSURL *> *urls = [NSMutableArray array];
    for (uint32_t i = 0; i < count; i++) {
        NSString *p = zs_string(paths[i]);
        if (!p || ![p hasPrefix:@"/"]) return ZS_INVALID;
        [urls addObject:[NSURL fileURLWithPath:p]];
    }
    zs_panel_finish(h, ok ? NSModalResponseOK : NSModalResponseCancel, ok ? urls : nil);
    return ZS_OK;
}

static uint32_t open_accesses;  // handed out by zs_bookmark_access, not yet stopped; main thread

uint32_t zs_access_open_count(void) { return open_accesses; }

int zs_bookmark_access(zs_span bookmark, zs_access **out, char **out_path, uint32_t *out_path_len, uint32_t *out_stale,
                       uint8_t **out_fresh, uint32_t *out_fresh_len) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out || !out_path || !out_path_len || !out_stale || !out_fresh || !out_fresh_len || bookmark.len == 0 || !bookmark.ptr) return ZS_INVALID;
    if (bookmark.len > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
    *out_fresh = NULL;
    *out_fresh_len = 0;
    NSData *data = [NSData dataWithBytes:bookmark.ptr length:bookmark.len];
    BOOL stale = NO;
    NSURL *url = [NSURL URLByResolvingBookmarkData:data
                                           options:NSURLBookmarkResolutionWithSecurityScope | NSURLBookmarkResolutionWithoutUI
                                     relativeToURL:nil
                               bookmarkDataIsStale:&stale
                                             error:nil];
    if (!url) return ZS_FAILED;
    const char *utf8 = url.path.UTF8String;
    if (!utf8) return ZS_FAILED;
    const size_t n = strlen(utf8);
    char *copy = malloc(n + 1);
    if (!copy) return ZS_FAILED;
    memcpy(copy, utf8, n + 1);
    ZSAccess *a = [ZSAccess new];
    a.url = url;
    a.started = [url startAccessingSecurityScopedResource];  // false outside a sandbox; the stop below is then skipped
    if (stale) {
        // A replacement is made while access is on (a sandboxed process may only bookmark what it can read). Failing to make one
        // leaves the old bookmark in use: the caller still sees stale and no bytes.
        NSData *fresh = [url bookmarkDataWithOptions:NSURLBookmarkCreationWithSecurityScope includingResourceValuesForKeys:nil relativeToURL:nil error:nil];
        if (fresh && fresh.length && fresh.length <= ZS_MAX_RESULT_BYTES) {
            uint8_t *bytes = malloc(fresh.length);
            if (bytes) {
                memcpy(bytes, fresh.bytes, fresh.length);
                *out_fresh = bytes;
                *out_fresh_len = (uint32_t)fresh.length;
            }
        }
    }
    open_accesses++;
    *out = (zs_access *)CFBridgingRetain(a);
    *out_path = copy;
    *out_path_len = (uint32_t)n;
    *out_stale = stale ? 1 : 0;
    return ZS_OK;
}

void zs_access_stop(zs_access *access) {
    if (!access || !zs_is_main()) return;
    ZSAccess *a = CFBridgingRelease(access);
    if (open_accesses) open_accesses--;
    if (a.started) [a.url stopAccessingSecurityScopedResource];
}

// ------------------------------------------------------------------------------------------------ open modals (A10)
// The panels, alerts and popup menus begun through the services and not finished, described for the inspector and the test harness,
// and answered as a person would: the result goes through the completion the real button takes. Main thread only.

static id text_or_null(NSString *s) { return s.length ? s : [NSNull null]; }
static uint64_t pending_ms(uint64_t began, uint64_t now) { return began && now > began ? (now - began) / 1000000u : 0; }
static id window_number(NSWindow *w) { return w && w.windowNumber > 0 ? @(w.windowNumber) : [NSNull null]; }

static NSDictionary *describe_panel(ZSPanel *h, uint64_t now) {
    const BOOL open = h.kind == ZS_PANEL_OPEN;
    const uint32_t f = h.flags;
    NSMutableDictionary *d = [@{
        @"id": [NSString stringWithFormat:@"%llu", (unsigned long long)h.token],
        @"kind": open ? @"open" : @"save",
        @"window": zs_owner_json(h.ownerIndex, h.ownerGeneration),
        @"presentation": h.sheet ? @"sheet" : @"free",
        @"pendingMs": @(pending_ms(h.beganNs, now)),
        @"shown": (!h.hidden && h.panel.isVisible ? @YES : @NO),
        @"windowNumber": h.hidden ? [NSNull null] : window_number(h.panel),
        @"title": text_or_null(h.titleText),
        @"message": text_or_null(h.messageText),
        @"prompt": text_or_null(h.promptText),
        @"directory": text_or_null(h.defaultDir),
        @"allowedTypes": h.typeSpecs ?: @[],
        @"showsHidden": ((f & ZS_PANEL_HIDDEN) ? @YES : @NO),
        @"createDirectories": ((f & ZS_PANEL_CREATE_DIRS) ? @YES : @NO),
        @"packages": ((f & ZS_PANEL_PACKAGES) ? @YES : @NO),
        @"answers": @[ @"choose", @"cancel" ],
    } mutableCopy];
    if (open) {
        d[@"files"] = ((f & ZS_PANEL_FILES) ? @YES : @NO);
        d[@"directories"] = ((f & ZS_PANEL_DIRECTORIES) ? @YES : @NO);
        d[@"multiple"] = ((f & ZS_PANEL_MULTIPLE) ? @YES : @NO);
        d[@"persist"] = ((f & ZS_PANEL_PERSIST) ? @YES : @NO);
    } else {
        d[@"name"] = text_or_null(h.defaultName);
    }
    return d;
}

static NSDictionary *describe_alert(ZSAlert *h, uint64_t now) {
    return @{
        @"id": [NSString stringWithFormat:@"%llu", (unsigned long long)h.token],
        @"kind": @"alert",
        @"window": zs_owner_json(h.ownerIndex, h.ownerGeneration),
        @"presentation": @"sheet",
        @"pendingMs": @(pending_ms(h.beganNs, now)),
        @"shown": (!h.hidden && h.alert.window.isVisible ? @YES : @NO),
        @"windowNumber": h.hidden ? [NSNull null] : window_number(h.alert.window),
        @"style": h.style ? @"critical" : @"informational",
        @"message": h.messageText ?: @"",
        @"informativeText": text_or_null(h.informativeText),
        @"buttons": h.labels ?: @[],
        @"defaultButton": @(h.defaultButton),
        @"cancelButton": h.cancelButton == UINT32_MAX ? (id)[NSNull null] : @(h.cancelButton),
        @"answers": h.cancelButton == UINT32_MAX ? @[ @"button" ] : @[ @"button", @"cancel" ],
    };
}

// Hidden mode, a window node without a native window: whether an alert of that node is still open (one alert per window, as for a sheet).
int zs_alerts_owner_busy(uint32_t index, uint32_t generation) {
    if (!zs_is_main() || generation == 0) return 0;
    for (ZSAlert *h in open_alerts)
        if (!h.finished && h.ownerIndex == index && h.ownerGeneration == generation) return 1;
    return 0;
}

int zs_modal_set_owner(uint64_t token, uint32_t index, uint32_t generation) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    for (ZSPanel *h in open_panels)
        if (h.token == token && !h.finished) {
            h.ownerIndex = index;
            h.ownerGeneration = generation;
            return ZS_OK;
        }
    ZSAlert *a = zs_alert_for_token(token);
    if (a) {
        a.ownerIndex = index;
        a.ownerGeneration = generation;
        return ZS_OK;
    }
    return zs_popup_set_owner(token, index, generation) ? ZS_OK : ZS_INVALID;
}

int zs_modals_json(uint8_t **out, uint32_t *out_len) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out || !out_len) return ZS_INVALID;
    *out = NULL;
    *out_len = 0;
    const uint64_t now = now_ns();
    NSMutableArray<NSDictionary *> *all = [NSMutableArray array];
    for (ZSPanel *h in open_panels)
        if (h.begun && !h.finished) [all addObject:describe_panel(h, now)];
    for (ZSAlert *h in open_alerts)
        if (!h.finished) [all addObject:describe_alert(h, now)];
    zs_popups_describe(all, now);
    // Request ids rise in the order the requests were made: oldest first.
    [all sortUsingComparator:^NSComparisonResult(NSDictionary *a, NSDictionary *b) {
        const unsigned long long x = strtoull([a[@"id"] UTF8String], NULL, 10), y = strtoull([b[@"id"] UTF8String], NULL, 10);
        return x < y ? NSOrderedAscending : x > y ? NSOrderedDescending : NSOrderedSame;
    }];
    NSData *json = [NSJSONSerialization dataWithJSONObject:all options:NSJSONWritingSortedKeys | NSJSONWritingWithoutEscapingSlashes error:nil];
    if (!json) return ZS_FAILED;
    if (json.length > ZS_MAX_RESULT_BYTES) return ZS_LIMIT;
    uint8_t *bytes = malloc(json.length ? json.length : 1);
    if (!bytes) return ZS_FAILED;
    memcpy(bytes, json.bytes, json.length);
    *out = bytes;
    *out_len = (uint32_t)json.length;
    return ZS_OK;
}

uint64_t zs_modal_only_token(void) {
    if (!zs_is_main()) return 0;
    uint64_t last = 0, n = 0;
    for (ZSPanel *h in open_panels)
        if (h.begun && !h.finished) {
            n++;
            last = h.token;
        }
    for (ZSAlert *h in open_alerts)
        if (!h.finished) {
            n++;
            last = h.token;
        }
    uint64_t popup = 0;
    const uint32_t popups_open = zs_popups_open(&popup);
    if (popups_open) {
        n += popups_open;
        last = popup;
    }
    return n == 0 ? 0 : n == 1 ? last : UINT64_MAX;
}

// A path a real panel can hand back: absolute, valid UTF-8 without NUL, no empty, "." or ".." component and no trailing slash.
static NSString *path_refusal(zs_span span, NSString **path) {
    NSString *p = span.len && span.ptr && !memchr(span.ptr, 0, span.len) ? zs_string(span) : nil;
    *path = p;
    if (!p) return @"not-absolute: a path is empty, has a NUL byte or is not UTF-8";
    if (![p hasPrefix:@"/"]) return [NSString stringWithFormat:@"not-absolute: %@ is not an absolute path", p];
    if (p.length == 1) return nil;  // the root folder
    NSArray<NSString *> *parts = [[p substringFromIndex:1] componentsSeparatedByString:@"/"];
    for (NSString *c in parts)
        if (c.length == 0 || [c isEqualToString:@"."] || [c isEqualToString:@".."])
            return [NSString stringWithFormat:@"not-canonical: %@ has an empty, \".\" or \"..\" component or a trailing slash", p];
    return nil;
}

static BOOL conforms_any(UTType *t, NSArray<UTType *> *types) {
    if (!types) return YES;
    if (!t) return NO;
    for (UTType *a in types)
        if ([t conformsToType:a]) return YES;
    return NO;
}

// nil when the paths are an answer this panel can give (`urls` then holds them, in order); else "<refusal>: <text>".
static NSString *panel_refusal(ZSPanel *h, const zs_span *paths, uint32_t count, NSMutableArray<NSURL *> *urls) {
    const BOOL open = h.kind == ZS_PANEL_OPEN;
    if (count == 0 || !paths) return @"empty: choose needs at least one path (to answer without one, cancel)";
    if (count > ZS_PANEL_MAX_PATHS) return [NSString stringWithFormat:@"too-many: %u paths, a panel answers at most %u", count, ZS_PANEL_MAX_PATHS];
    if (count > 1 && (!open || !(h.flags & ZS_PANEL_MULTIPLE)))
        return [NSString stringWithFormat:@"multiple: this %@ panel chooses one path, %u were given", open ? @"open" : @"save", count];
    NSFileManager *fm = NSFileManager.defaultManager;
    NSMutableSet<NSString *> *seen = [NSMutableSet set];
    NSString *allowed = h.typeSpecs.count ? [h.typeSpecs componentsJoinedByString:@", "] : @"any";
    for (uint32_t i = 0; i < count; i++) {
        NSString *p = nil;
        NSString *bad = path_refusal(paths[i], &p);
        if (bad) return bad;
        if ([seen containsObject:p]) return [NSString stringWithFormat:@"duplicate: %@ is given twice", p];
        [seen addObject:p];
        BOOL dir = NO;
        const BOOL exists = [fm fileExistsAtPath:p isDirectory:&dir];
        NSURL *url = [NSURL fileURLWithPath:p isDirectory:exists && dir];
        if (!open) {
            NSString *parent = p.stringByDeletingLastPathComponent;
            BOOL parentDir = NO;
            if (p.length == 1 || ![fm fileExistsAtPath:parent isDirectory:&parentDir] || !parentDir)
                return [NSString stringWithFormat:@"parent-missing: the folder of %@ does not exist", p];
            const BOOL package = exists && dir && [NSWorkspace.sharedWorkspace isFilePackageAtPath:p];
            if (exists && dir && !package) return [NSString stringWithFormat:@"is-directory: %@ is a folder; a save panel answers a file path", p];
            if (h.types && !conforms_any([UTType typeWithFilenameExtension:p.pathExtension], h.types))
                return [NSString stringWithFormat:@"type-not-allowed: the name of %@ has no allowed type (%@)", p, allowed];
            [urls addObject:url];
            continue;
        }
        if (!exists) return [NSString stringWithFormat:@"missing: %@ does not exist", p];
        // A package (an .app, an .rtfd) is a folder that the panel shows as a file unless it browses packages.
        const BOOL package = dir && !(h.flags & ZS_PANEL_PACKAGES) && [NSWorkspace.sharedWorkspace isFilePackageAtPath:p];
        const BOOL asDir = dir && !package, files = (h.flags & ZS_PANEL_FILES) != 0, dirs = (h.flags & ZS_PANEL_DIRECTORIES) != 0;
        if (asDir) {
            if (!dirs) return [NSString stringWithFormat:@"directory-not-allowed: %@ is a folder; this panel chooses files", p];
        } else if (!(package && dirs)) {
            if (!files) return [NSString stringWithFormat:@"file-not-allowed: %@ is a file; this panel chooses folders", p];
            UTType *type = nil;
            [url getResourceValue:&type forKey:NSURLContentTypeKey error:nil];
            if (!conforms_any(type, h.types)) return [NSString stringWithFormat:@"type-not-allowed: %@ is not of an allowed type (%@)", p, allowed];
        }
        [urls addObject:url];
    }
    return nil;
}

static int panel_answer(ZSPanel *h, uint32_t action, const zs_span *paths, uint32_t count, NSString **why) {
    if (action == ZS_MODAL_CANCEL) {
        if (h.hidden) zs_panel_finish(h, NSModalResponseCancel, nil);
        else cancel_one(h);
        return ZS_OK;
    }
    if (action != ZS_MODAL_CHOOSE) {
        *why = @"kind: a panel is answered with choose or cancel";
        return ZS_INVALID;
    }
    NSMutableArray<NSURL *> *urls = [NSMutableArray array];
    NSString *bad = panel_refusal(h, paths, count, urls);
    if (bad) {
        *why = bad;
        return ZS_INVALID;
    }
    NSWindow *parent = h.parent;
    const BOOL shown = !h.hidden;
    // Complete first (the once flag then makes the AppKit completion of the dismissal below a no-op), with the URLs the real OK takes
    // and the same encoding (bookmarks with persist); then end the UI. Cancel ends it: OK on a remote panel is not driven from here.
    zs_panel_finish(h, NSModalResponseOK, urls);
    if (shown) {
        if (parent) [parent endSheet:h.panel returnCode:NSModalResponseCancel];
        else [h.panel cancel:nil];
    }
    return ZS_OK;
}

static int alert_answer(ZSAlert *h, uint32_t action, uint32_t value, NSString **why) {
    if (action == ZS_MODAL_CANCEL) {
        if (h.cancelButton == UINT32_MAX) {
            *why = @"no-cancel-button: this alert has no cancel button (Escape does nothing); press one of its buttons";
            return ZS_INVALID;
        }
        alert_end(h, ZS_OK, h.cancelButton);
        return ZS_OK;
    }
    if (action != ZS_MODAL_BUTTON) {
        *why = @"kind: an alert is answered with button (or cancel when it has a cancel button)";
        return ZS_INVALID;
    }
    if (value >= h.count) {
        *why = [NSString stringWithFormat:@"button: index %u, the alert has %u button%@ (0..%u)", value, h.count, h.count == 1 ? @"" : @"s", h.count - 1];
        return ZS_INVALID;
    }
    alert_end(h, ZS_OK, value);
    return ZS_OK;
}

int zs_modal_answer(uint64_t token, uint32_t action, uint32_t value, const zs_span *paths, uint32_t count, char *why, uint32_t why_cap) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    NSString *reason = nil;
    int rc = ZS_INVALID;
    if (action < ZS_MODAL_CHOOSE || action > ZS_MODAL_ITEM) {
        reason = @"kind: unknown answer";
    } else {
        ZSPanel *panel = nil;
        for (ZSPanel *h in open_panels)
            if (h.token == token && h.begun && !h.finished) panel = h;
        ZSAlert *alert = panel ? nil : zs_alert_for_token(token);
        if (panel) rc = panel_answer(panel, action, paths, count, &reason);
        else if (alert) rc = alert_answer(alert, action, value, &reason);
        else {
            rc = zs_popup_answer(token, action, value, &reason);
            if (rc == ZS_FORMAT_UNAVAILABLE) {
                rc = ZS_INVALID;
                reason = [NSString stringWithFormat:@"not-open: no open modal has id %llu (answered, canceled, or not begun through zrowui)", (unsigned long long)token];
            }
        }
    }
    if (rc != ZS_OK && why && why_cap) {
        const char *s = (reason ?: @"kind: refused").UTF8String;
        size_t n = strlen(s);
        if (n >= why_cap) n = why_cap - 1;
        memcpy(why, s, n);
        why[n] = 0;
    }
    return rc;
}
