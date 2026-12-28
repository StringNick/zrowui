// What the person lets the app do: read without a question, asked for, and looked at again when the app comes back from the settings.
#include "zh_apple.h"

#include <TargetConditionals.h>
#import <UserNotifications/UserNotifications.h>
#if TARGET_OS_IOS
#include "../ios/zh_ios.h"
#else
#include <dlfcn.h>
#endif
#if ZH_USE_CAMERA || ZH_USE_MICROPHONE
#import <AVFoundation/AVFoundation.h>
#endif
#if ZH_USE_SPEECH
#import <Speech/Speech.h>
#endif
#if ZH_USE_PLACE
#import <CoreLocation/CoreLocation.h>
#endif
#if ZH_USE_PHOTOS || ZH_USE_PHOTO_LIBRARY
#import <Photos/Photos.h>
#endif

typedef void (^zh_state)(NSString *state);

// What the app knows of each permission it has read, and the questions that are open. Main thread.
static NSMutableDictionary<NSString *, NSString *> *g_known;
static NSCountedSet<NSString *> *g_open;

#if ZH_USE_CAMERA || ZH_USE_MICROPHONE
static NSString *of_media(AVMediaType type) {
    switch ([AVCaptureDevice authorizationStatusForMediaType:type]) {
        case AVAuthorizationStatusNotDetermined: return @"Unasked";
        case AVAuthorizationStatusRestricted: return @"Forbidden";
        case AVAuthorizationStatusDenied: return @"Blocked";
        case AVAuthorizationStatusAuthorized: return @"Allowed";
    }
    return @"Blocked";
}
#endif

#if ZH_USE_SPEECH
static NSString *of_speech(SFSpeechRecognizerAuthorizationStatus s) {
    switch (s) {
        case SFSpeechRecognizerAuthorizationStatusNotDetermined: return @"Unasked";
        case SFSpeechRecognizerAuthorizationStatusRestricted: return @"Forbidden";
        case SFSpeechRecognizerAuthorizationStatusDenied: return @"Blocked";
        case SFSpeechRecognizerAuthorizationStatusAuthorized: return @"Allowed";
    }
    return @"Blocked";
}
#endif

#if ZH_USE_PHOTOS || ZH_USE_PHOTO_LIBRARY
static NSString *of_photos(PHAuthorizationStatus s) {
    switch (s) {
        case PHAuthorizationStatusNotDetermined: return @"Unasked";
        case PHAuthorizationStatusRestricted: return @"Forbidden";
        case PHAuthorizationStatusDenied: return @"Blocked";
        case PHAuthorizationStatusAuthorized: return @"Allowed";
        case PHAuthorizationStatusLimited: return @"Limited";
    }
    return @"Blocked";
}
#endif

#if ZH_USE_PLACE
// Asked on the main thread: the answer comes to a delegate, which needs a thread with a run loop.
@interface ZhPlaceAsk : NSObject <CLLocationManagerDelegate>
@property (nonatomic) CLLocationManager *manager;
@property (nonatomic) NSMutableArray<dispatch_block_t> *waiting;
@end

@implementation ZhPlaceAsk
- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)m {
    // It is also called once when the manager is made, before anything was asked.
    if (m.authorizationStatus == kCLAuthorizationStatusNotDetermined) return;
    NSArray<dispatch_block_t> *all = self.waiting.copy;
    [self.waiting removeAllObjects];
    for (dispatch_block_t w in all) w();
}
@end

static ZhPlaceAsk *place(void) {
    static ZhPlaceAsk *p;
    if (p) return p;
    p = [ZhPlaceAsk new];
    p.waiting = [NSMutableArray array];
    p.manager = [CLLocationManager new];
    p.manager.delegate = p;
    return p;
}

static void read_place(zh_state then) {
    // The system says itself that this question may hold up the main thread.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        BOOL on = CLLocationManager.locationServicesEnabled;
        dispatch_async(dispatch_get_main_queue(), ^{
            CLLocationManager *m = place().manager;
            CLAuthorizationStatus s = m.authorizationStatus;
            if (s == kCLAuthorizationStatusRestricted || !on) then(@"Forbidden");
            else if (s == kCLAuthorizationStatusNotDetermined) then(@"Unasked");
            else if (s == kCLAuthorizationStatusDenied) then(@"Blocked");
            else then(ZH_USE_EXACT_LOCATION && m.accuracyAuthorization == CLAccuracyAuthorizationReducedAccuracy ? @"Limited" : @"Allowed");
        });
    });
}
#endif

// Any thread. `then` comes on any thread, once.
static void read_state(NSString *of, zh_state then) {
#if ZH_USE_CAMERA
    if ([of isEqualToString:@"Camera"]) { then(of_media(AVMediaTypeVideo)); return; }
#endif
#if ZH_USE_MICROPHONE
    if ([of isEqualToString:@"Microphone"]) { then(of_media(AVMediaTypeAudio)); return; }
#endif
#if ZH_USE_SPEECH
    if ([of isEqualToString:@"Speech"]) { then(of_speech(SFSpeechRecognizer.authorizationStatus)); return; }
#endif
#if ZH_USE_PLACE
    if ([of isEqualToString:@"Location"]) { read_place(then); return; }
#endif
#if ZH_USE_PHOTOS
    if ([of isEqualToString:@"AddPhotos"]) { then(of_photos([PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelAddOnly])); return; }
#endif
#if ZH_USE_PHOTO_LIBRARY
    if ([of isEqualToString:@"PhotoLibrary"]) { then(of_photos([PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelReadWrite])); return; }
#endif
#if TARGET_OS_IOS && ZH_USE_MOTION
    if ([of isEqualToString:@"Motion"]) { then(zh_ios_motion_state()); return; }
#endif
#if TARGET_OS_IOS && ZH_USE_CONTACTS
    if ([of isEqualToString:@"Contacts"]) { then(zh_ios_contacts_state()); return; }
#endif
#if TARGET_OS_IOS && ZH_USE_CALENDAR
    if ([of isEqualToString:@"Calendar"]) { then(zh_ios_calendar_state()); return; }
#endif
#if TARGET_OS_IOS && ZH_USE_BLUETOOTH
    if ([of isEqualToString:@"Bluetooth"]) { then(zh_ios_bluetooth_state()); return; }
#endif
    if ([of isEqualToString:@"Notices"] && zh_apple_notices_caps() & ZH_CAN_NOTICES) {
#if TARGET_OS_IOS
        UNUserNotificationCenter *nc = UNUserNotificationCenter.currentNotificationCenter;
#else
        static Class nc_cls;
        static dispatch_once_t nc_once;
        dispatch_once(&nc_once, ^{
            if (dlopen("/System/Library/Frameworks/UserNotifications.framework/UserNotifications", RTLD_LAZY | RTLD_LOCAL))
                nc_cls = NSClassFromString(@"UNUserNotificationCenter");
        });
        UNUserNotificationCenter *nc = nc_cls ? [nc_cls currentNotificationCenter] : nil;
        if (!nc) { then(@"Unavailable"); return; }
#endif
        [nc getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *s) {
            switch (s.authorizationStatus) {
                case UNAuthorizationStatusNotDetermined: then(@"Unasked"); return;
                case UNAuthorizationStatusAuthorized: then(@"Allowed"); return;
                case UNAuthorizationStatusProvisional: then(@"Limited"); return;
#if TARGET_OS_IOS
                case UNAuthorizationStatusEphemeral: then(@"Limited"); return;
#endif
                default: then(@"Blocked"); return;
            }
        }];
        return;
    }
    then(@"Unavailable");
}

// Main thread. Brings up the question; `then` comes on any thread when it is answered.
static void ask_person(NSString *of, dispatch_block_t then) {
#if ZH_USE_CAMERA
    if ([of isEqualToString:@"Camera"]) { [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL ok) { (void)ok; then(); }]; return; }
#endif
#if ZH_USE_MICROPHONE
    if ([of isEqualToString:@"Microphone"]) { [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL ok) { (void)ok; then(); }]; return; }
#endif
#if ZH_USE_SPEECH
    if ([of isEqualToString:@"Speech"]) { [SFSpeechRecognizer requestAuthorization:^(SFSpeechRecognizerAuthorizationStatus s) { (void)s; then(); }]; return; }
#endif
#if ZH_USE_PLACE
    if ([of isEqualToString:@"Location"]) {
        ZhPlaceAsk *p = place();
        [p.waiting addObject:then];
        if (p.waiting.count == 1u) [p.manager requestWhenInUseAuthorization];
        return;
    }
#endif
#if ZH_USE_PHOTOS
    if ([of isEqualToString:@"AddPhotos"]) { [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelAddOnly handler:^(PHAuthorizationStatus s) { (void)s; then(); }]; return; }
#endif
#if ZH_USE_PHOTO_LIBRARY
    if ([of isEqualToString:@"PhotoLibrary"]) { [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelReadWrite handler:^(PHAuthorizationStatus s) { (void)s; then(); }]; return; }
#endif
#if TARGET_OS_IOS && ZH_USE_MOTION
    if ([of isEqualToString:@"Motion"]) { zh_ios_motion_question(then); return; }
#endif
#if TARGET_OS_IOS && ZH_USE_CONTACTS
    if ([of isEqualToString:@"Contacts"]) { zh_ios_contacts_question(then); return; }
#endif
#if TARGET_OS_IOS && ZH_USE_CALENDAR
    if ([of isEqualToString:@"Calendar"]) { zh_ios_calendar_question(then); return; }
#endif
#if TARGET_OS_IOS && ZH_USE_BLUETOOTH
    if ([of isEqualToString:@"Bluetooth"]) { zh_ios_bluetooth_question(then); return; }
#endif
    if ([of isEqualToString:@"Notices"]) { zh_apple_ask_notices(^(BOOL ok) { (void)ok; then(); }); return; }
    then();
}

static void on_main(dispatch_block_t work) {
    if (NSThread.isMainThread) work();
    else dispatch_async(dispatch_get_main_queue(), work);
}

// Main thread, both ways: the state after the question, when there was one to ask.
static void settle(NSString *of, bool ask, zh_state then) {
    if (!g_open) g_open = [NSCountedSet set];
    [g_open addObject:of];
    void (^end)(void) = ^{ read_state(of, ^(NSString *now) { on_main(^{ [g_open removeObject:of]; then(now); }); }); };
    if (!ask) { end(); return; }
    read_state(of, ^(NSString *before) { on_main(^{
        if ([before isEqualToString:@"Unasked"]) ask_person(of, end);
        else end();
    }); });
}

void zh_apple_when(NSString *of, zh_answer done, dispatch_block_t then) {
    on_main(^{
        settle(of, true, ^(NSString *state) {
            if ([state isEqualToString:@"Allowed"] || [state isEqualToString:@"Limited"]) then();
            else done([state isEqualToString:@"Unavailable"] ? ZH_ANSWER_UNAVAILABLE : ZH_ANSWER_DENIED, nil);
        });
    });
}

bool zh_apple_permission(NSString *op, NSDictionary *a, zh_answer done) {
    bool ask = [op isEqualToString:@"AskPermission"];
    if (!ask && ![op isEqualToString:@"ReadPermission"]) return false;
    NSString *of = a[@"of"];
    settle(of, ask, ^(NSString *state) {
        if (!g_known) g_known = [NSMutableDictionary dictionary];
        g_known[of] = state;
        done(ZH_ANSWER_OK, @{ @"Permission" : @{ @"of" : of, @"state" : state } });
    });
    return true;
}

// Main thread, when the app is in front again: what the person changed in the settings, or with a question another ask brought up.
void zh_apple_permission_look(void) {
    for (NSString *of in g_known.allKeys) {
        if ([g_open containsObject:of]) continue;
        read_state(of, ^(NSString *now) { on_main(^{
            if ([g_open containsObject:of] || [g_known[of] isEqualToString:now]) return;
            g_known[of] = now;
            zh_apple_event(@"Permission", @{ @"of" : of, @"state" : now });
        }); });
    }
}
