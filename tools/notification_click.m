#import "notifications_internal.h"
#include "macos_bridge.h"
#include <assert.h>
#include <string.h>

@interface Probe : NSObject <ZSNotificationCenter>
@property(nonatomic, weak) id<UNUserNotificationCenterDelegate> delegate;
@property(nonatomic, strong) UNNotificationRequest *request;
@property(nonatomic, copy) NSString *actionIdentifier;
@property(nonatomic) int settings;
@end

@implementation Probe
- (UNAuthorizationStatus)authorizationStatus { return UNAuthorizationStatusAuthorized; }
- (void)getNotificationSettingsWithCompletionHandler:(void (^)(UNNotificationSettings *))completion {
    self.settings++;
    completion((id)self);
}
- (void)addNotificationRequest:(UNNotificationRequest *)request withCompletionHandler:(void (^)(NSError *))completion {
    self.request = request;
    completion(nil);
}
- (void)requestAuthorizationWithOptions:(UNAuthorizationOptions)o completionHandler:(void (^)(BOOL, NSError *))c { abort(); }
- (void)setNotificationCategories:(NSSet<UNNotificationCategory *> *)c {}
- (void)removePendingNotificationRequestsWithIdentifiers:(NSArray<NSString *> *)i {}
- (void)removeDeliveredNotificationsWithIdentifiers:(NSArray<NSString *> *)i {}
- (id)notification { return self; }
@end

static void drain(void) { CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false); }

static void respond(Probe *p, NSString *action) {
    p.actionIdentifier = action;
    __block int replies = 0;
    [p.delegate userNotificationCenter:(id)p didReceiveNotificationResponse:(id)p withCompletionHandler:^{ replies++; }];
    drain();
    assert(replies == 1);
}

static void accepted(Probe *p, uint32_t token) {
    uint32_t out[3] = {0};
    drain();
    assert(p.request && zmb_app_event_poll(out, 3));
    assert(out[0] == 2 && out[1] == token && out[2] == 0);
    printf("post: kind=%u token=%u answer=%u\n", out[0], out[1], out[2]);
    assert(!zmb_app_event_poll(out, 3));
}

int main(void) {
    @autoreleasepool {
        Probe *p = [Probe new];
        assert(zs_notifications_test_center(p, YES) == ZS_OK);
        uint32_t out[3] = {0};
        const uint8_t text[] = " 33:é|雪/\n?x=%20&b=🪴 \0more";
        const size_t len = sizeof text - 1;
        const uint8_t title[] = "Title", body[] = "Body";
        assert(zmb_notify(3, title, 5, body, 4, 1) == ZS_OK);
        accepted(p, 1);
        NSString *plain = p.request.identifier;
        respond(p, UNNotificationDefaultActionIdentifier);
        assert(!zmb_app_event_poll(out, 3));
        respond(p, UNNotificationDismissActionIdentifier);
        assert(!zmb_app_event_poll(out, 3));

        const uint8_t invalid[] = {0xff}, huge[4097] = {0};
        assert(zmb_notify_post_to(title, 5, body, 4, text, 0, 2) == ZS_INVALID);
        assert(zmb_notify_post_to(title, 5, body, 4, invalid, 1, 2) == ZS_INVALID);
        assert(zmb_notify_post_to(title, 5, body, 4, huge, sizeof huge, 2) == ZS_INVALID);
        assert(zmb_notify_post_to(title, 5, body, 4, text, len, 2) == ZS_OK);
        accepted(p, 2);
        assert(![p.request.identifier isEqual:plain] && [[NSUUID alloc] initWithUUIDString:p.request.identifier]);
        respond(p, @"other");
        assert(!zmb_app_event_poll(out, 3));
        respond(p, UNNotificationDismissActionIdentifier);
        assert(!zmb_app_event_poll(out, 3));

        // Keep only the OS request across a restart. Listen must not ask for permission or post again.
        zs_notifications_stop();
        Probe *cold = [Probe new];
        assert(zs_notifications_test_center(cold, YES) == ZS_OK);
        assert(zmb_notify_listen() == ZS_OK && zmb_notify_listen() == ZS_OK);
        assert(cold.delegate && !cold.request && !cold.settings && !zmb_app_event_poll(out, 3));
        cold.request = p.request;
        respond(cold, UNNotificationDefaultActionIdentifier);
        int clicked = zmb_app_event_poll(out, 3);
        printf("default click: app events=%d\n", clicked);
        assert(clicked == 1 && out[0] == 3 && out[1] == len);
        uint8_t got[sizeof text - 1];
        assert(zmb_app_event_destination(got, len - 1) == ZS_INVALID);
        assert(zmb_app_event_destination(got, len) == ZS_OK && !memcmp(got, text, len));
        assert(zmb_app_event_destination(got, len) == ZS_INVALID);
        assert(!zmb_app_event_poll(out, 3));
        puts("opaque destination matched; dismiss, custom action and plain notifications ignored");
    }
}
