// The network, time in the background, and the screen that stays on.
#include "zh_apple.h"

#include <TargetConditionals.h>
#import <Network/Network.h>
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#else
#include <dlfcn.h>
#endif

uint64_t zh_apple_net_caps(void) {
    uint64_t caps = ZH_CAN_REACH | ZH_CAN_BACKGROUND_TIME | ZH_CAN_KEEP_AWAKE;
#if TARGET_OS_IOS
    caps |= ZH_CAN_SETTINGS;
#endif
    return caps;
}

static void watch_reach(void) {
    static nw_path_monitor_t monitor;
    if (monitor) return;
#if TARGET_OS_IOS
    monitor = nw_path_monitor_create();
    nw_path_monitor_set_queue(monitor, dispatch_get_main_queue());
    nw_path_monitor_set_update_handler(monitor, ^(nw_path_t p) {
        bool on = nw_path_get_status(p) == nw_path_status_satisfied;
        NSString *kind = !on ? @"None"
            : nw_path_uses_interface_type(p, nw_interface_type_wifi) ? @"Wifi"
            : nw_path_uses_interface_type(p, nw_interface_type_cellular) ? @"Cellular"
            : nw_path_uses_interface_type(p, nw_interface_type_wired) ? @"Wired" : @"Other";
        zh_apple_event(@"Reach", @{ @"online" : @(on), @"kind" : kind, @"costly" : @(nw_path_is_expensive(p) || nw_path_is_constrained(p)) });
    });
    nw_path_monitor_start(monitor);
#else
    static struct {
        nw_path_monitor_t (*create)(void);
        void (*set_queue)(nw_path_monitor_t, dispatch_queue_t);
        void (*set_handler)(nw_path_monitor_t, nw_path_monitor_update_handler_t);
        void (*start)(nw_path_monitor_t);
        nw_path_status_t (*status)(nw_path_t);
        bool (*uses_if)(nw_path_t, nw_interface_type_t);
        bool (*expensive)(nw_path_t);
        bool (*constrained)(nw_path_t);
        bool ready;
    } nw;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *h = dlopen("/System/Library/Frameworks/Network.framework/Network", RTLD_LAZY | RTLD_LOCAL);
        if (!h) return;
        nw.create = dlsym(h, "nw_path_monitor_create");
        nw.set_queue = dlsym(h, "nw_path_monitor_set_queue");
        nw.set_handler = dlsym(h, "nw_path_monitor_set_update_handler");
        nw.start = dlsym(h, "nw_path_monitor_start");
        nw.status = dlsym(h, "nw_path_get_status");
        nw.uses_if = dlsym(h, "nw_path_uses_interface_type");
        nw.expensive = dlsym(h, "nw_path_is_expensive");
        nw.constrained = dlsym(h, "nw_path_is_constrained");
        nw.ready = nw.create && nw.set_queue && nw.set_handler && nw.start && nw.status && nw.uses_if && nw.expensive && nw.constrained;
    });
    if (!nw.ready) return;
    monitor = nw.create();
    nw.set_queue(monitor, dispatch_get_main_queue());
    nw.set_handler(monitor, ^(nw_path_t p) {
        bool on = nw.status(p) == nw_path_status_satisfied;
        NSString *kind = !on ? @"None"
            : nw.uses_if(p, nw_interface_type_wifi) ? @"Wifi"
            : nw.uses_if(p, nw_interface_type_cellular) ? @"Cellular"
            : nw.uses_if(p, nw_interface_type_wired) ? @"Wired" : @"Other";
        zh_apple_event(@"Reach", @{ @"online" : @(on), @"kind" : kind, @"costly" : @(nw.expensive(p) || nw.constrained(p)) });
    });
    nw.start(monitor);
#endif
}

// Main thread. `g_kept` holds what keeps the app going, by the token the app gives back.
static NSMutableDictionary<NSNumber *, id> *g_kept;
static uint64_t g_token;

static void let_go(NSNumber *token) {
    id held = g_kept[token];
    if (!held) return;
    [g_kept removeObjectForKey:token];
#if TARGET_OS_IOS
    [UIApplication.sharedApplication endBackgroundTask:[held unsignedIntegerValue]];
#else
    [NSProcessInfo.processInfo endActivity:held];
#endif
}

static void hold(NSString *name, zh_answer done) {
    if (!g_kept) g_kept = [NSMutableDictionary dictionary];
    NSNumber *token = @(++g_token);
#if TARGET_OS_IOS
    // The system ends an app that does not give the time back when it is over.
    UIBackgroundTaskIdentifier t = [UIApplication.sharedApplication beginBackgroundTaskWithName:name expirationHandler:^{ let_go(token); }];
    if (t == UIBackgroundTaskInvalid) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
    g_kept[token] = @(t);
#else
    g_kept[token] = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep reason:name];
#endif
    done(ZH_ANSWER_OK, @{ @"Token" : @{ @"token" : token } });
}

static void keep_awake(bool on) {
#if TARGET_OS_IOS
    UIApplication.sharedApplication.idleTimerDisabled = on;
#else
    static id activity;
    if (on == (activity != nil)) return;
    if (on) activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityIdleDisplaySleepDisabled reason:@"The screen stays on"];
    else { [NSProcessInfo.processInfo endActivity:activity]; activity = nil; }
#endif
}

bool zh_apple_net(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"WatchReach"]) { done(ZH_ANSWER_OK, nil); watch_reach(); return true; }
    if ([op isEqualToString:@"BackgroundBegin"]) { hold(a[@"name"], done); return true; }
    if ([op isEqualToString:@"BackgroundEnd"]) { let_go(a[@"token"]); done(ZH_ANSWER_OK, nil); return true; }
    if ([op isEqualToString:@"KeepAwake"]) { keep_awake([a[@"on"] boolValue]); done(ZH_ANSWER_OK, nil); return true; }
#if TARGET_OS_IOS
    if ([op isEqualToString:@"OpenSettings"]) {
        [UIApplication.sharedApplication openURL:[NSURL URLWithString:UIApplicationOpenSettingsURLString] options:@{} completionHandler:nil];
        done(ZH_ANSWER_OK, nil);
        return true;
    }
#endif
    return false;
}
