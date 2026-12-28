// Immediate local notifications. ARC; all mutable state is main-thread-owned. OS callbacks only queue copied blocks.
#import <AppKit/AppKit.h>
#import <Security/Security.h>
#import <CoreGraphics/CoreGraphics.h>
#include <dlfcn.h>
#include <string.h>
#include "notifications_internal.h"

static NSString *const destination_key = @"dev.zrowui.destination";

static struct {
    Class center, action, category, content, sound, request;
    NSString *default_action, *dismiss_action, *err_domain;
    bool ready;
} g_zs_un;

static bool zs_ensure_un(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *h = dlopen("/System/Library/Frameworks/UserNotifications.framework/UserNotifications", RTLD_LAZY | RTLD_LOCAL);
        if (!h) return;
        g_zs_un.center = NSClassFromString(@"UNUserNotificationCenter");
        g_zs_un.action = NSClassFromString(@"UNNotificationAction");
        g_zs_un.category = NSClassFromString(@"UNNotificationCategory");
        g_zs_un.content = NSClassFromString(@"UNMutableNotificationContent");
        g_zs_un.sound = NSClassFromString(@"UNNotificationSound");
        g_zs_un.request = NSClassFromString(@"UNNotificationRequest");
        NSString *__unsafe_unretained *sp;
        sp = (NSString *__unsafe_unretained *)dlsym(h, "UNNotificationDefaultActionIdentifier");
        g_zs_un.default_action = (sp && *sp) ? *sp : @"com.apple.UNNotificationDefaultActionIdentifier";
        sp = (NSString *__unsafe_unretained *)dlsym(h, "UNNotificationDismissActionIdentifier");
        g_zs_un.dismiss_action = (sp && *sp) ? *sp : @"com.apple.UNNotificationDismissActionIdentifier";
        sp = (NSString *__unsafe_unretained *)dlsym(h, "UNErrorDomain");
        g_zs_un.err_domain = (sp && *sp) ? *sp : @"UNErrorDomain";
        g_zs_un.ready = g_zs_un.center && g_zs_un.action && g_zs_un.category && g_zs_un.content && g_zs_un.sound && g_zs_un.request;
    });
    return g_zs_un.ready;
}

@interface ZSNotificationOperation : NSObject
@property(nonatomic) uint64_t generation, token;
@property(nonatomic) uint32_t op, stage;
@property(nonatomic) BOOL finished;
@property(nonatomic, copy) NSString *title, *body, *subtitle, *identifier, *thread;
@property(nonatomic, copy) NSData *destination;
@property(nonatomic) uint32_t flags;
@property(nonatomic, copy) NSArray<NSDictionary *> *actions;
@property(nonatomic) void *user;
@property(nonatomic) zs_notification_done done;
@end
@implementation ZSNotificationOperation
@end

static ZSNotificationOperation *operations[64];
// Cancellation cannot recall an OS authorization request. Keep this guard until its callback, even across service restart.
static ZSNotificationOperation *authorization;
static id<ZSNotificationCenter> center;
static id<UNUserNotificationCenterDelegate> presentation_delegate, previous_delegate;
static NSMutableDictionary<NSString *, UNNotificationCategory *> *categories;
// Every cap is a generated platform word (zrowui.h, from native/core/notifications_wire.zig `caps`); only the category registry is local.
enum { kMaxId = ZROWUI_NOTIFICATIONS_CAP_ID, kMaxTitle = ZROWUI_NOTIFICATIONS_CAP_TITLE, kMaxSubtitle = ZROWUI_NOTIFICATIONS_CAP_SUBTITLE,
       kMaxBody = ZROWUI_NOTIFICATIONS_CAP_BODY, kMaxThread = ZROWUI_NOTIFICATIONS_CAP_THREAD, kMaxActions = ZROWUI_NOTIFICATIONS_CAP_ACTIONS,
       kMaxActionId = ZROWUI_NOTIFICATIONS_CAP_ACTION_ID, kMaxActionTitle = ZROWUI_NOTIFICATIONS_CAP_ACTION_TITLE,
       kMaxRemoveIds = ZROWUI_NOTIFICATIONS_CAP_REMOVE_IDS, kMaxCategories = 32 };
#ifdef ZR_TEST_HOOKS
static id<ZSNotificationCenter> fake_center;
static BOOL fake_available;
int zs_notifications_test_center(id<ZSNotificationCenter> value, BOOL available) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    for (unsigned i = 0; i < 64; i++) if (operations[i]) return ZS_LIMIT;
    if (authorization || center) return ZS_LIMIT;
    fake_center = value;
    fake_available = available;
    return ZS_OK;
}
#endif

static BOOL identity_available(void) {
    NSBundle *bundle = NSBundle.mainBundle;
    NSString *identifier = bundle.bundleIdentifier;
    if (![bundle.bundleURL.pathExtension isEqualToString:@"app"] || !identifier.length ||
        ![identifier isEqual:bundle.infoDictionary[@"CFBundleIdentifier"]] || !bundle.executableURL) return NO;
    // No synthetic bundle ID, registration, ad-hoc signing or legacy NSUserNotification fallback.
    SecCodeRef code = NULL;
    if (SecCodeCopySelf(kSecCSDefaultFlags, &code) != errSecSuccess) return NO;
    CFDictionaryRef info = NULL;
    OSStatus status = SecCodeCheckValidity(code, kSecCSDefaultFlags, NULL);
    if (status == errSecSuccess) status = SecCodeCopySigningInformation(code, kSecCSSigningInformation, &info);
    CFRelease(code);
    NSDictionary *signing = CFBridgingRelease(info);
    if (status != errSecSuccess || ![identifier isEqual:signing[(__bridge NSString *)kSecCodeInfoIdentifier]]) return NO;
    NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    return [session[(__bridge NSString *)kCGSessionOnConsoleKey] boolValue] &&
           [session[(__bridge NSString *)kCGSessionLoginDoneKey] boolValue];
}

static BOOL valid_destination(NSData *data) {
    return [data isKindOfClass:NSData.class] && data.length && data.length <= kMaxBody &&
           zs_string((zs_span){data.bytes, (uint32_t)data.length}) != nil;
}

@interface ZSNotificationDelegate : NSObject
@property(nonatomic) uint64_t generation;
@end
@implementation ZSNotificationDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter *)unused willPresentNotification:(UNNotification *)notification
        withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completion {
    (void)unused; (void)notification;
    const uint64_t gen = self.generation;
    // Copy the completion before returning; even a teardown/late delivery must answer the OS exactly once.
    void (^reply)(UNNotificationPresentationOptions) = [completion copy];
    zs_perform_main(^{
        const BOOL live = zs_generation() == gen && gen != 0 && presentation_delegate == self;
        UNNotificationPresentationOptions options = 0;
        if (@available(macOS 11.0, *)) {
            if (live) options = UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList;
        }
        reply(options);
    });
}
- (void)userNotificationCenter:(UNUserNotificationCenter *)unused didReceiveNotificationResponse:(UNNotificationResponse *)response
        withCompletionHandler:(void (^)(void))completion {
    (void)unused;
    const uint64_t gen = self.generation;
    // Copy everything off the OS object now; the completion handler is answered exactly once on every path.
    NSString *identifier = [response.notification.request.identifier copy];
    NSString *action = [response.actionIdentifier copy];
    NSData *data = response.notification.request.content.userInfo[destination_key];
    NSData *destination = valid_destination(data) ? [data copy] : nil;
    void (^reply)(void) = [completion copy];
    zs_perform_main(^{
        // The sink is armed by zs_services_start, so a response is queued even when the delegate was installed by a show or
        // permission call and no listener polls yet. An empty id or action is still handed over: the core counts it as a loss.
        const zs_completions *sink = zs_sink();
        if (zs_generation() == gen && gen != 0 && presentation_delegate == self && sink) {
            uint32_t kind = 2;
            if (g_zs_un.default_action && [action isEqualToString:g_zs_un.default_action]) kind = 0;
            else if (g_zs_un.dismiss_action && [action isEqualToString:g_zs_un.dismiss_action]) kind = 1;
            if (kind == 0 && destination) zmb_notification_opened(destination);
            if (!sink->notification) { reply(); return; }
            const char *id_bytes = identifier.UTF8String ?: "", *action_bytes = action.UTF8String ?: "";
            // An over-cap id/action is still delivered: the sink refuses it as a counted drop (never a silent one).
            const size_t id_len = strlen(id_bytes), action_len = kind == 2 ? strlen(action_bytes) : 0;
            sink->notification(sink->user, kind, (zs_span){id_bytes, (uint32_t)MIN(id_len, UINT32_MAX)},
                               (zs_span){action_bytes, (uint32_t)MIN(action_len, UINT32_MAX)});
        }
        reply();
    });
}
@end

static BOOL host_available(void) {
#ifdef ZR_TEST_HOOKS
    if (fake_center) return fake_available;
#endif
    if (@available(macOS 11.0, *)) return identity_available();
    return NO;
}
static int ensure_center(void) {
    if (!host_available()) return ZS_UNAVAILABLE;
    if (center) return center.delegate == presentation_delegate ? ZS_OK : ZS_UNAVAILABLE;
    if (!zs_ensure_un()) return ZS_UNAVAILABLE;
#ifdef ZR_TEST_HOOKS
    if (fake_center) center = fake_center;
    else
#endif
        center = (id<ZSNotificationCenter>)[g_zs_un.center currentNotificationCenter];
    if (!center) return ZS_UNAVAILABLE;
    // Do not steal another embedding application's delegate.
    if (center.delegate) { center = nil; return ZS_UNAVAILABLE; }
    previous_delegate = center.delegate;
    ZSNotificationDelegate *delegate = [ZSNotificationDelegate new];
    delegate.generation = zs_generation();
    presentation_delegate = (id<UNUserNotificationCenterDelegate>)delegate;
    center.delegate = presentation_delegate;
    return ZS_OK;
}
static void release_operation(ZSNotificationOperation *operation) {
    for (unsigned i = 0; i < 64; i++) if (operations[i] == operation) { operations[i] = nil; break; }
    if (authorization == operation) authorization = nil;
}
static BOOL live(ZSNotificationOperation *operation) {
    return !operation.finished && operation.generation != 0 && zs_generation() == operation.generation;
}
static void finish(ZSNotificationOperation *operation, int32_t status, uint32_t value) {
    if (!live(operation)) { release_operation(operation); return; }
    operation.finished = YES;
    zs_notification_done done = operation.done;
    void *user = operation.user;
    operation.done = NULL;
    operation.user = NULL;
    release_operation(operation);
    if (done) done(user, operation.token, status, value);
}
static BOOL denied_error(NSError *error) {
    return error && g_zs_un.err_domain && [error.domain isEqualToString:g_zs_un.err_domain] && error.code == UNErrorCodeNotificationsNotAllowed;
}
static void fail_exception(ZSNotificationOperation *operation) {
    if (live(operation) && authorization == operation && operation.stage == 2) {
        // A throwing prompt call may already have reached the OS. Fail the waiter, but do not permit another prompt.
        operation.finished = YES;
        zs_notification_done done = operation.done; void *user = operation.user;
        operation.done = NULL; operation.user = NULL;
        if (done) done(user, operation.token, ZS_FAILED, 0);
    } else finish(operation, ZS_FAILED, 0);
}
static uint32_t permission(UNAuthorizationStatus status) {
    switch (status) {
        case UNAuthorizationStatusNotDetermined: return 0;
        case UNAuthorizationStatusDenied: return 1;
        case UNAuthorizationStatusAuthorized: return 2;
        case UNAuthorizationStatusProvisional: return 3; // quiet delivery only
        default: return UINT32_MAX; // ephemeral/future states are unsupported, never assumed granted
    }
}
// One UNNotificationCategory per distinct (id, title, destructive) list, always with custom dismiss responses. The center holds the
// whole set, so the registry only grows to kMaxCategories; a further distinct list is refused (nothing added).
static NSString *register_category(NSArray<NSDictionary *> *actions) {
    NSMutableString *signature = [NSMutableString stringWithString:@"zrowui:"];
    for (NSDictionary *a in actions)
        [signature appendFormat:@"%@\x1f%@\x1f%d\x1e", a[@"id"], a[@"title"], [a[@"destructive"] boolValue] ? 1 : 0];
    if (!categories) categories = [NSMutableDictionary dictionary];
    if (categories[signature]) return signature;
    if (categories.count >= kMaxCategories) return nil;
    NSMutableArray<UNNotificationAction *> *built = [NSMutableArray array];
    for (NSDictionary *a in actions)
        [built addObject:[g_zs_un.action actionWithIdentifier:a[@"id"] title:a[@"title"]
                                                      options:[a[@"destructive"] boolValue] ? UNNotificationActionOptionDestructive : 0]];
    categories[signature] = [g_zs_un.category categoryWithIdentifier:signature actions:built intentIdentifiers:@[]
                                                             options:UNNotificationCategoryOptionCustomDismissAction];
    [center setNotificationCategories:[NSSet setWithArray:categories.allValues]];
    return signature;
}
static void settings_result(ZSNotificationOperation *operation, UNNotificationSettings *settings) {
    if (operation.stage != 0) return; // duplicate callback must not prompt or add twice, including after cancel
    operation.stage = 1;
    if (!live(operation)) { release_operation(operation); return; }
    if (!host_available() || center.delegate != presentation_delegate) { finish(operation, ZS_UNAVAILABLE, 0); return; }
    uint32_t state = settings ? permission(settings.authorizationStatus) : UINT32_MAX;
    if (state == UINT32_MAX) { finish(operation, ZS_FAILED, 0); return; }
    if (operation.op == 1 || (operation.op == 2 && state != 0)) { finish(operation, ZS_OK, state); return; }
    if (operation.op == 2) {
        operation.stage = 2;
        UNAuthorizationOptions options = 0;
        if (operation.flags & ZS_NOTIFY_PERM_ALERT) options |= UNAuthorizationOptionAlert;
        if (operation.flags & ZS_NOTIFY_PERM_SOUND) options |= UNAuthorizationOptionSound;
        if (operation.flags & ZS_NOTIFY_PERM_BADGE) options |= UNAuthorizationOptionBadge;
        [center requestAuthorizationWithOptions:options completionHandler:^(BOOL granted, NSError *error) {
            // No NSError description or caller text crosses the transport or logs.
            const int32_t status = error && !denied_error(error) ? ZS_FAILED : ZS_OK;
            const uint32_t value = !error && granted ? 2 : 1;
            zs_perform_main(^{ finish(operation, status, value); });
        }];
        return;
    }
    if (state != 2 && state != 3) { finish(operation, ZS_OK, state == 1 ? 1 : 2); return; }
    UNMutableNotificationContent *content = [g_zs_un.content new];
    content.title = operation.title;
    content.body = operation.body;
    NSString *identifier = NSUUID.UUID.UUIDString;
    if (operation.destination) content.userInfo = @{destination_key: operation.destination};
    if (operation.op == 4) {
        // show: caller id (replace semantics), subtitle, thread, sound and one category per distinct action list.
        identifier = operation.identifier;
        content.subtitle = operation.subtitle;
        content.threadIdentifier = operation.thread;
        if (operation.flags & ZS_NOTIFY_SHOW_SOUND) content.sound = [g_zs_un.sound defaultSound];
        NSString *category = register_category(operation.actions);
        if (!category) { finish(operation, ZS_LIMIT, 0); return; }
        content.categoryIdentifier = category;
    }
    // nil trigger = immediate.
    UNNotificationRequest *request = [g_zs_un.request requestWithIdentifier:identifier content:content trigger:nil];
    [center addNotificationRequest:request withCompletionHandler:^(NSError *error) {
        const BOOL denied = denied_error(error); // settings may have changed since the preflight
        const int32_t status = error && !denied ? ZS_FAILED : ZS_OK;
        zs_perform_main(^{ finish(operation, status, denied ? 1 : 0); });
    }];
}
static BOOL valid_text(zs_span span, uint32_t limit) {
    return span.len <= limit && zs_span_valid(span) && (!span.len || !memchr(span.ptr, 0, span.len)) && zs_string(span) != nil;
}
static BOOL valid_required(zs_span span, uint32_t limit) { return span.len && valid_text(span, limit); }
int zs_notifications_begin(uint32_t op, zs_span title, zs_span body, uint64_t token, zs_notification_done done, void *user) {
    zs_notification_request request = {0};
    request.op = op; request.title = title; request.body = body;
    if (op == 4) return ZS_INVALID; // the extended op has its own entry
    return zs_notifications_start(&request, token, done, user);
}
static int start(const zs_notification_request *request, uint64_t token, zs_notification_done done, void *user, NSData *destination) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    // Validate independently of Zig BEFORE center lookup, delegate installation, settings, prompt or add.
    if (!request || request->op < 1 || request->op > 4 || !done || !token) return ZS_INVALID;
    const uint32_t op = request->op;
    NSMutableArray<NSDictionary *> *actions = [NSMutableArray array];
    if (op == 4) {
        if (!valid_required(request->id, kMaxId) || !valid_required(request->title, kMaxTitle) || !valid_text(request->subtitle, kMaxSubtitle) ||
            !valid_text(request->body, kMaxBody) || !valid_text(request->thread, kMaxThread) || request->flags & ~(uint32_t)ZS_NOTIFY_SHOW_SOUND ||
            request->action_count > kMaxActions) return ZS_INVALID;
        for (uint32_t i = 0; i < request->action_count; i++) {
            const zs_notification_action *a = &request->actions[i];
            if (!valid_required(a->id, kMaxActionId) || !valid_required(a->title, kMaxActionTitle) || a->destructive > 1) return ZS_INVALID;
            NSString *aid = zs_string(a->id);
            if ([aid isEqual:@"default"] || [aid isEqual:@"dismiss"]) return ZS_INVALID;
            for (NSDictionary *prev in actions) if ([prev[@"id"] isEqual:aid]) return ZS_INVALID;
            [actions addObject:@{ @"id": aid, @"title": zs_string(a->title), @"destructive": @(a->destructive != 0) }];
        }
    } else {
        if (!valid_text(request->title, kMaxTitle) || !valid_text(request->body, kMaxBody) || request->subtitle.len || request->id.len ||
            request->thread.len || request->action_count) return ZS_INVALID;
        if (op != 3 && (request->title.len || request->body.len)) return ZS_INVALID;
        if (op == 2) { if (request->flags & ~(uint32_t)7) return ZS_INVALID; }
        else if (request->flags) return ZS_INVALID;
    }
    if (!zs_generation()) return ZS_UNAVAILABLE;
    if (op == 2 && authorization) return ZS_LIMIT;
    unsigned slot = 0;
    while (slot < 64 && operations[slot]) slot++;
    if (slot == 64) return ZS_LIMIT;
    int status;
    @try { status = ensure_center(); }
    @catch (NSException *exception) { (void)exception; return ZS_FAILED; }
    if (status != ZS_OK) return status;
    ZSNotificationOperation *operation = [ZSNotificationOperation new];
    operation.generation = zs_generation(); operation.token = token; operation.op = op;
    operation.flags = op == 2 && request->flags == 0 ? ZS_NOTIFY_PERM_ALERT : request->flags;
    // owned, no borrowed request memory
    operation.title = zs_string(request->title); operation.body = zs_string(request->body);
    operation.destination = destination;
    if (op == 4) {
        operation.identifier = zs_string(request->id); operation.subtitle = zs_string(request->subtitle);
        operation.thread = zs_string(request->thread); operation.actions = actions;
    }
    operation.done = done; operation.user = user;
    operations[slot] = operation;
    if (op == 2) authorization = operation;
    @try {
        [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
            zs_perform_main(^{
                @try { settings_result(operation, settings); }
                @catch (NSException *exception) { (void)exception; fail_exception(operation); }
            });
        }];
    } @catch (NSException *exception) {
        (void)exception;
        operation.finished = YES; operation.done = NULL; operation.user = NULL;
        release_operation(operation);
        return ZS_FAILED;
    }
    return ZS_OK;
}
int zs_notifications_start(const zs_notification_request *request, uint64_t token, zs_notification_done done, void *user) {
    return start(request, token, done, user, nil);
}
int zs_notifications_post_to(zs_span title, zs_span body, zs_span destination, uint64_t token, zs_notification_done done) {
    if (!destination.ptr || destination.len > kMaxBody) return ZS_INVALID;
    // Property-list data preserves the exact UTF-8 bytes, even a leading BOM or embedded NUL.
    NSData *data = [NSData dataWithBytes:destination.ptr length:destination.len];
    if (!valid_destination(data)) return ZS_INVALID;
    const zs_notification_request request = {.op = 3, .title = title, .body = body};
    return start(&request, token, done, NULL, data);
}
int zs_notifications_remove(const zs_span *ids, uint32_t count) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!ids || count == 0 || count > kMaxRemoveIds) return ZS_INVALID;
    NSMutableArray<NSString *> *list = [NSMutableArray array];
    for (uint32_t i = 0; i < count; i++) {
        if (!valid_required(ids[i], kMaxId)) return ZS_INVALID;
        [list addObject:zs_string(ids[i])];
    }
    if (!zs_generation()) return ZS_UNAVAILABLE;
    @try {
        const int status = ensure_center();
        if (status != ZS_OK) return status;
        [center removePendingNotificationRequestsWithIdentifiers:list];
        [center removeDeliveredNotificationsWithIdentifiers:list];
    } @catch (NSException *exception) { (void)exception; return ZS_FAILED; }
    return ZS_OK;
}
int zs_notifications_available(void) {
    if (!zs_is_main()) return 0;
    return host_available() ? 1 : 0;
}
int zs_notifications_attach(void) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!zs_generation()) return ZS_UNAVAILABLE;
    @try { return ensure_center(); }
    @catch (NSException *exception) { (void)exception; return ZS_FAILED; }
}
void zs_notifications_cancel(uint64_t token) {
    if (!zs_is_main()) return;
    for (unsigned i = 0; i < 64; i++) {
        ZSNotificationOperation *operation = operations[i];
        if (!operation || operation.token != token || operation.finished || operation.generation != zs_generation()) continue;
        // OS operations cannot be canceled. Detach borrowed callbacks now; keep the bounded slot until the OS answers.
        operation.finished = YES; operation.done = NULL; operation.user = NULL;
        return;
    }
}
void zs_notifications_stop(void) {
    if (!zs_is_main()) return;
    for (unsigned i = 0; i < 64; i++) {
        ZSNotificationOperation *operation = operations[i];
        if (!operation) continue;
        const BOOL notify = live(operation);
        operation.finished = YES;
        zs_notification_done done = operation.done; void *user = operation.user;
        operation.done = NULL; operation.user = NULL;
        if (notify && done) done(user, operation.token, ZS_SHUTDOWN, 0);
        // Keep the slot until its OS callback too: repeated restart must not accumulate unbounded abandoned work.
    }
    if (center.delegate == presentation_delegate) center.delegate = previous_delegate;
    presentation_delegate = nil; previous_delegate = nil; center = nil;
    // `authorization` is held until its OS callback. A restart must not create concurrent prompts.
}
