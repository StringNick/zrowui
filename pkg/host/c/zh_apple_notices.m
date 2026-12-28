// Notices, their buttons, messages from a server and the number on the icon.
#include "zh_apple.h"

#include <TargetConditionals.h>
#import <UserNotifications/UserNotifications.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#else
#import <AppKit/AppKit.h>
#include <dlfcn.h>
#endif

static struct {
    Class center, push_trigger, text_resp, text_action, action, category, content, sound, interval_trigger, request;
    NSString *default_action, *dismiss_action;
    bool ready;
} g_zh_un;

static bool zh_ensure_un(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
#if !TARGET_OS_IOS
        void *h = dlopen("/System/Library/Frameworks/UserNotifications.framework/UserNotifications", RTLD_LAZY | RTLD_LOCAL);
        if (!h) return;
        NSString *__unsafe_unretained *sp;
        sp = (NSString *__unsafe_unretained *)dlsym(h, "UNNotificationDefaultActionIdentifier");
        g_zh_un.default_action = (sp && *sp) ? *sp : @"com.apple.UNNotificationDefaultActionIdentifier";
        sp = (NSString *__unsafe_unretained *)dlsym(h, "UNNotificationDismissActionIdentifier");
        g_zh_un.dismiss_action = (sp && *sp) ? *sp : @"com.apple.UNNotificationDismissActionIdentifier";
#else
        g_zh_un.default_action = UNNotificationDefaultActionIdentifier;
        g_zh_un.dismiss_action = UNNotificationDismissActionIdentifier;
#endif
        g_zh_un.center = NSClassFromString(@"UNUserNotificationCenter");
        g_zh_un.push_trigger = NSClassFromString(@"UNPushNotificationTrigger");
        g_zh_un.text_resp = NSClassFromString(@"UNTextInputNotificationResponse");
        g_zh_un.text_action = NSClassFromString(@"UNTextInputNotificationAction");
        g_zh_un.action = NSClassFromString(@"UNNotificationAction");
        g_zh_un.category = NSClassFromString(@"UNNotificationCategory");
        g_zh_un.content = NSClassFromString(@"UNMutableNotificationContent");
        g_zh_un.sound = NSClassFromString(@"UNNotificationSound");
        g_zh_un.interval_trigger = NSClassFromString(@"UNTimeIntervalNotificationTrigger");
        g_zh_un.request = NSClassFromString(@"UNNotificationRequest");
        g_zh_un.ready = g_zh_un.center && g_zh_un.action && g_zh_un.category && g_zh_un.content && g_zh_un.request;
    });
    return g_zh_un.ready;
}

#if TARGET_OS_IOS
#define ZH_NOTICES (ZH_USE_NOTIFICATIONS || ZH_USE_PUSH)
#else
#define ZH_NOTICES 1
#endif

static bool can_notify(void) {
#if TARGET_OS_IOS
    return ZH_NOTICES;
#else
    // A program that is not in an app bundle has no center, and asking for it ends the program.
    return NSBundle.mainBundle.bundleIdentifier && [NSBundle.mainBundle.bundlePath.pathExtension isEqualToString:@"app"];
#endif
}

uint64_t zh_apple_notices_caps(void) {
    uint64_t caps = can_notify() ? ZH_CAN_NOTICES | ZH_CAN_NOTICE_REPLY : 0;
#if TARGET_OS_IOS
    if (ZH_NOTICES) caps |= ZH_CAN_BADGE;
    if (ZH_USE_PUSH) caps |= ZH_CAN_PUSH;
#else
    caps |= ZH_CAN_BADGE;
#endif
    return caps;
}

#if ZH_NOTICES
static NSMutableSet<NSString *> *g_quiet;  // kinds that are not urgent
static zh_answer g_push;

static NSString *json_text(id value) {
    NSData *d = [NSJSONSerialization isValidJSONObject:value] ? [NSJSONSerialization dataWithJSONObject:value options:0 error:NULL] : nil;
    return d ? [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] : @"{}";
}

void zh_apple_push_token(NSData *token) {
    NSMutableString *hex = [NSMutableString string];
    const uint8_t *b = token.bytes;
    for (NSUInteger i = 0; i < token.length; i++) [hex appendFormat:@"%02x", b[i]];
    zh_answer done = g_push;
    g_push = nil;
    if (done) done(ZH_ANSWER_OK, nil);
    zh_apple_event(@"PushToken", @{ @"token" : hex });
}

void zh_apple_push_failed(NSError *e) {
    zh_answer done = g_push;
    g_push = nil;
    if (done) done(ZH_ANSWER_FAILED, e.localizedDescription);
}

void zh_apple_push(NSDictionary *payload, bool opened) { zh_apple_event(@"Push", @{ @"payload" : json_text(payload), @"opened" : @(opened) }); }

@interface ZhNotices : NSObject
@end

@implementation ZhNotices
- (void)userNotificationCenter:(UNUserNotificationCenter *)c willPresentNotification:(UNNotification *)n withCompletionHandler:(void (^)(UNNotificationPresentationOptions))done {
    (void)c;
    if (g_zh_un.push_trigger && [n.request.trigger isKindOfClass:g_zh_un.push_trigger]) zh_apple_push(n.request.content.userInfo, false);
    done(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList | UNNotificationPresentationOptionSound);
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)c didReceiveNotificationResponse:(UNNotificationResponse *)r withCompletionHandler:(void (^)(void))done {
    (void)c;
    if (g_zh_un.dismiss_action && [r.actionIdentifier isEqualToString:g_zh_un.dismiss_action]) { done(); return; }
    UNNotificationRequest *q = r.notification.request;
    NSDictionary *info = q.content.userInfo;
    bool tap = g_zh_un.default_action && [r.actionIdentifier isEqualToString:g_zh_un.default_action];
    if (tap && g_zh_un.push_trigger && [q.trigger isKindOfClass:g_zh_un.push_trigger]) zh_apple_push(info, true);
    NSString *words = (g_zh_un.text_resp && [r isKindOfClass:g_zh_un.text_resp]) ? ((UNTextInputNotificationResponse *)r).userText : @"";
    NSString *place = [info[@"place"] isKindOfClass:NSString.class] ? info[@"place"] : @"";
    zh_apple_event(@"Notice", @{ @"id" : q.identifier, @"action" : tap ? @"" : r.actionIdentifier, @"text" : words, @"place" : place });
    // The app is asleep again soon after `done`. Until then it can ask for more time: `HostAsk.BackgroundBegin`.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), done);
}
@end

// Before the app has finished launching: a tap that started the app is told only to a delegate that is there by then.
void zh_apple_notices_start(void) {
    static ZhNotices *notices;
    if (notices || !can_notify() || !zh_ensure_un()) return;
    notices = [ZhNotices new];
    ((UNUserNotificationCenter *)[g_zh_un.center currentNotificationCenter]).delegate = (id<UNUserNotificationCenterDelegate>)notices;
}

// Main thread. The person is asked once: a second request while the first is open would be answered with no.
void zh_apple_ask_notices(void (^then)(BOOL ok)) {
    if (!zh_ensure_un()) { then(NO); return; }
    static NSMutableArray<void (^)(BOOL)> *waiting;
    if (!waiting) waiting = [NSMutableArray array];
    [waiting addObject:then];
    if (waiting.count > 1u) return;
    UNUserNotificationCenter *c = [g_zh_un.center currentNotificationCenter];
    [c requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound | UNAuthorizationOptionBadge completionHandler:^(BOOL ok, NSError *e) {
        (void)e;
        dispatch_async(dispatch_get_main_queue(), ^{
            NSArray *all = waiting.copy;
            [waiting removeAllObjects];
            for (void (^w)(BOOL) in all) w(ok);
        });
    }];
}

static void when_allowed(zh_answer done, void (^then)(void)) {
    zh_apple_ask_notices(^(BOOL ok) { if (ok) then(); else done(ZH_ANSWER_DENIED, nil); });
}

static NSString *str_of(NSDictionary *d, NSString *key) {
    id v = [d isKindOfClass:NSDictionary.class] ? d[key] : nil;
    return [v isKindOfClass:NSString.class] ? v : nil;
}

static void set_kinds(NSArray<NSDictionary *> *kinds) {
    if (![kinds isKindOfClass:NSArray.class]) return;
    NSMutableSet *all = [NSMutableSet set];
    g_quiet = [NSMutableSet set];
    for (NSDictionary *k in kinds) {
        if (![k isKindOfClass:NSDictionary.class]) continue;
        NSString *kid = str_of(k, @"id");
        if (!kid) continue;
        NSMutableArray *actions = [NSMutableArray array];
        NSArray *raw_actions = [k[@"actions"] isKindOfClass:NSArray.class] ? k[@"actions"] : @[];
        for (NSDictionary *a in raw_actions) {
            if (![a isKindOfClass:NSDictionary.class]) continue;
            NSString *aid = str_of(a, @"id");
            NSString *atitle = str_of(a, @"title") ?: @"";
            if (!aid) continue;
            UNNotificationActionOptions o = 0;
            if ([a[@"destructive"] boolValue]) o |= UNNotificationActionOptionDestructive;
            if ([a[@"guarded"] boolValue]) o |= UNNotificationActionOptionAuthenticationRequired;
            if ([a[@"opens"] boolValue]) o |= UNNotificationActionOptionForeground;
            [actions addObject:[a[@"reply"] boolValue] ? [g_zh_un.text_action actionWithIdentifier:aid title:atitle options:o]
                                                       : [g_zh_un.action actionWithIdentifier:aid title:atitle options:o]];
        }
        if (![k[@"urgent"] boolValue]) [g_quiet addObject:kid];
        [all addObject:[g_zh_un.category categoryWithIdentifier:kid actions:actions intentIdentifiers:@[] options:UNNotificationCategoryOptionNone]];
    }
    [[g_zh_un.center currentNotificationCenter] setNotificationCategories:all];
}

static void notify(NSDictionary *n, zh_answer done) {
    if (!zh_ensure_un()) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
    if (![n isKindOfClass:NSDictionary.class]) { done(ZH_ANSWER_FAILED, @"invalid notice"); return; }
    NSString *nid = str_of(n, @"id");
    if (!nid) { done(ZH_ANSWER_FAILED, @"missing notice id"); return; }
    UNMutableNotificationContent *c = [g_zh_un.content new];
    c.title = str_of(n, @"title") ?: @"";
    c.body = str_of(n, @"body") ?: @"";
    NSString *kind = str_of(n, @"kind");
    if (kind) c.categoryIdentifier = kind;
    NSString *thread = str_of(n, @"thread");
    if (thread) c.threadIdentifier = thread;
    NSString *place = str_of(n, @"place");
    c.userInfo = place ? @{ @"place" : place } : @{};
    if (![n[@"silent"] boolValue]) c.sound = [g_zh_un.sound defaultSound];
    if (kind && [g_quiet containsObject:kind]) c.interruptionLevel = UNNotificationInterruptionLevelPassive;
    double after = [n[@"after_s"] doubleValue];
    UNNotificationTrigger *t = after > 0 ? [g_zh_un.interval_trigger triggerWithTimeInterval:after repeats:NO] : nil;
    [[g_zh_un.center currentNotificationCenter] addNotificationRequest:[g_zh_un.request requestWithIdentifier:nid content:c trigger:t] withCompletionHandler:^(NSError *e) {
        if (e) done(ZH_ANSWER_FAILED, e.localizedDescription);
        else done(ZH_ANSWER_OK, nil);
    }];
}

static void set_badge(uint32_t count, zh_answer done) {
#if TARGET_OS_IOS
    when_allowed(done, ^{
        [UNUserNotificationCenter.currentNotificationCenter setBadgeCount:(NSInteger)count withCompletionHandler:^(NSError *e) {
            if (e) done(ZH_ANSWER_FAILED, e.localizedDescription);
            else done(ZH_ANSWER_OK, nil);
        }];
    });
#else
    NSApp.dockTile.badgeLabel = count ? [NSString stringWithFormat:count > 99u ? @"99+" : @"%u", count] : nil;
    done(ZH_ANSWER_OK, nil);
#endif
}

bool zh_apple_notices(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"Badge"]) { set_badge([a[@"count"] unsignedIntValue], done); return true; }
    if (!can_notify()) return false;
    zh_apple_notices_start();
    if ([op isEqualToString:@"NoticeKinds"]) { set_kinds(a[@"kinds"]); done(ZH_ANSWER_OK, nil); return true; }
    if ([op isEqualToString:@"NoticePermission"]) { when_allowed(done, ^{ done(ZH_ANSWER_OK, nil); }); return true; }
    if ([op isEqualToString:@"Notify"]) { when_allowed(done, ^{ notify(a[@"notice"], done); }); return true; }
    if ([op isEqualToString:@"CancelNotice"]) {
        NSString *cid = str_of(a, @"id");
        if (!cid) { done(ZH_ANSWER_FAILED, @"missing notice id"); return true; }
        UNUserNotificationCenter *c = zh_ensure_un() ? [g_zh_un.center currentNotificationCenter] : nil;
        [c removePendingNotificationRequestsWithIdentifiers:@[ cid ]];
        [c removeDeliveredNotificationsWithIdentifiers:@[ cid ]];
        done(ZH_ANSWER_OK, nil);
        return true;
    }
#if TARGET_OS_IOS && ZH_USE_PUSH
    if ([op isEqualToString:@"PushRegister"]) {
        if (g_push) { done(ZH_ANSWER_FAILED, @"busy"); return true; }
        when_allowed(done, ^{
            if (g_push) { done(ZH_ANSWER_FAILED, @"busy"); return; }
            g_push = done;
            [UIApplication.sharedApplication registerForRemoteNotifications];
        });
        return true;
    }
#endif
    return false;
}
#else
bool zh_apple_notices(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
void zh_apple_notices_start(void) {}
void zh_apple_ask_notices(void (^then)(BOOL ok)) { then(NO); }
#endif
