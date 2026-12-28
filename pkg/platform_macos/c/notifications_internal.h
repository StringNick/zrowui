// Private desktop notification bridge and fake-center seam.
#ifndef ZROWUI_NOTIFICATIONS_INTERNAL_H
#define ZROWUI_NOTIFICATIONS_INTERNAL_H
#import <UserNotifications/UserNotifications.h>
#include "services_internal.h"

ZS_API int zs_notifications_post_to(zs_span title, zs_span body, zs_span destination, uint64_t token, zs_notification_done done);
ZS_API void zmb_notification_opened(NSData *destination);

@protocol ZSNotificationCenter <NSObject>
@property(nonatomic, weak) id<UNUserNotificationCenterDelegate> delegate;
- (void)getNotificationSettingsWithCompletionHandler:(void (^)(UNNotificationSettings *))completion;
- (void)requestAuthorizationWithOptions:(UNAuthorizationOptions)options completionHandler:(void (^)(BOOL, NSError *))completion;
- (void)addNotificationRequest:(UNNotificationRequest *)request withCompletionHandler:(void (^)(NSError *))completion;
- (void)setNotificationCategories:(NSSet<UNNotificationCategory *> *)categories;
- (void)removePendingNotificationRequestsWithIdentifiers:(NSArray<NSString *> *)identifiers;
- (void)removeDeliveredNotificationsWithIdentifiers:(NSArray<NSString *> *)identifiers;
@end
#ifdef ZR_TEST_HOOKS
// Main, while no notification operation is live. nil restores the real identity-gated adapter.
ZS_API int zs_notifications_test_center(id<ZSNotificationCenter> center, BOOL available);
#endif
#endif
