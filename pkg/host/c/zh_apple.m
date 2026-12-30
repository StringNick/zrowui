#include "zh_apple.h"

#include <TargetConditionals.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#if TARGET_OS_IOS
#if !TARGET_OS_SIMULATOR
#include <unistd.h>
#endif
#include "../ios/zh_ios.h"
NSString *zh_ios_pasted(void);
#else
#import <AppKit/AppKit.h>
#endif

static NSData *json_of(id value) {
    return [NSJSONSerialization dataWithJSONObject:value options:NSJSONWritingFragmentsAllowed error:NULL];
}

CGRect zh_apple_rect(NSDictionary *s) { return CGRectMake([s[@"x"] doubleValue], [s[@"y"] doubleValue], MAX([s[@"w"] doubleValue], 1), MAX([s[@"h"] doubleValue], 1)); }

static void copy_text(NSString *text) {
#if TARGET_OS_IOS
    UIPasteboard.generalPasteboard.string = text;
#else
    [NSPasteboard.generalPasteboard clearContents];
    [NSPasteboard.generalPasteboard setString:text forType:NSPasteboardTypeString];
#endif
}

static NSString *pasted_text(void) {
#if TARGET_OS_IOS
    return zh_ios_pasted();
#else
    return [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
#endif
}

static void open_url(NSURL *url, zh_answer done) {
    if (!url) { done(ZH_ANSWER_FAILED, @"not a link"); return; }
#if TARGET_OS_IOS
    [UIApplication.sharedApplication openURL:url options:@{} completionHandler:^(BOOL ok) { done(ok ? ZH_ANSWER_OK : ZH_ANSWER_UNAVAILABLE, nil); }];
#else
    done([NSWorkspace.sharedWorkspace openURL:url] ? ZH_ANSWER_OK : ZH_ANSWER_UNAVAILABLE, nil);
#endif
}

uint64_t zh_apple_caps(void) {
    uint64_t caps = ZH_CAN_CLIPBOARD | ZH_CAN_OPEN_URL | ZH_CAN_PERMISSIONS | zh_apple_notices_caps() | zh_apple_keys_caps() | zh_apple_pick_caps() | zh_apple_net_caps();
#if !TARGET_OS_IOS
    caps |= ZH_CAN_TRAY | ZH_CAN_MANY_WINDOWS;
#else
    caps |= zh_ios_camera_caps() | zh_ios_sound_caps() | zh_ios_place_caps() | zh_ios_save_caps() | zh_ios_live_caps()
        | zh_ios_motion_caps() | zh_ios_contacts_caps() | zh_ios_calendar_caps() | zh_ios_bluetooth_caps() | zh_ios_nfc_caps();
#endif
    return caps;
}

// The bits are `Use` (permission.blood), in its order. A program for the Mac declares nothing.
uint64_t zh_apple_uses(void) {
#if TARGET_OS_IOS
    const int all[] = { ZH_USE_CAMERA, ZH_USE_PHOTOS, ZH_USE_FACE_ID, ZH_USE_LOCAL_NETWORK, ZH_USE_NOTIFICATIONS, ZH_USE_PUSH, ZH_USE_MICROPHONE, ZH_USE_SPEECH, ZH_USE_LOCATION,
                        ZH_USE_EXACT_LOCATION, ZH_USE_PHOTO_LIBRARY, ZH_USE_MOTION, ZH_USE_CONTACTS, ZH_USE_CALENDAR, ZH_USE_BLUETOOTH, ZH_USE_NFC };
    uint64_t bits = 0;
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) if (all[i]) bits |= 1ull << i;
    return bits;
#else
    return UINT64_MAX;
#endif
}

void zh_apple_event(NSString *name, NSDictionary *fields) {
    NSData *d = json_of(@{ name : fields });
    zh_push_system(d.bytes, d.length);
}

// Main thread.
static void serve(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"Copy"]) { copy_text(a[@"text"]); done(ZH_ANSWER_OK, nil); return; }
    if ([op isEqualToString:@"Paste"]) { done(ZH_ANSWER_OK, @{ @"Text" : @{ @"text" : pasted_text() ?: @"" } }); return; }
    if ([op isEqualToString:@"OpenUrl"]) { open_url([NSURL URLWithString:a[@"url"]], done); return; }
#if TARGET_OS_IOS
    if ([op isEqualToString:@"EditMenu"]) { zh_ios_edit_menu(a, done); return; }
    if (zh_ios_camera(op, a, done) || zh_ios_sound(op, a, done) || zh_ios_place(op, a, done) || zh_ios_save(op, a, done) || zh_ios_live(op, a, done)) return;
    if (zh_ios_motion(op, a, done) || zh_ios_contacts(op, a, done) || zh_ios_calendar(op, a, done) || zh_ios_bluetooth(op, a, done) || zh_ios_nfc(op, a, done)) return;
#endif
    if (zh_apple_notices(op, a, done) || zh_apple_keys(op, a, done) || zh_apple_pick(op, a, done) || zh_apple_net(op, a, done) || zh_apple_permission(op, a, done)) return;
    done(ZH_ANSWER_UNAVAILABLE, nil);
}

int32_t zh_apple_ask(uint64_t id_, const char *json, size_t len) {
    NSData *data = [NSData dataWithBytes:json length:len];
    id ask = [NSJSONSerialization JSONObjectWithData:data options:NSJSONReadingFragmentsAllowed error:NULL];
    NSString *op = nil;
    NSDictionary *args = @{};
    if ([ask isKindOfClass:NSString.class]) op = ask;
    if ([ask isKindOfClass:NSDictionary.class] && [ask count] == 1u) { op = [ask allKeys][0]; args = ask[op]; }
    if (!op) return ZH_UNAVAILABLE;
    zh_answer done = ^(uint32_t status, id reply) {
        // A failure carries its words as they are, everything else JSON.
        NSData *text = !reply ? nil : status == ZH_ANSWER_OK ? json_of(reply) : [[reply description] dataUsingEncoding:NSUTF8StringEncoding];
        zh_push_answer(id_, status, text.bytes, text.length);
    };
    if (NSThread.isMainThread) serve(op, args, done);
    else dispatch_async(dispatch_get_main_queue(), ^{ serve(op, args, done); });
    return ZH_OK;
}

int32_t zh_apple_info(uint32_t what, char *out, size_t cap) {
    NSString *s = @"";
    NSBundle *b = NSBundle.mainBundle;
    NSFileManager *fm = NSFileManager.defaultManager;
    switch (what) {
        case ZH_INFO_SYSTEM: {
            NSOperatingSystemVersion v = NSProcessInfo.processInfo.operatingSystemVersion;
            s = [NSString stringWithFormat:@"%s %ld.%ld", TARGET_OS_IOS ? "ios" : "macos", (long)v.majorVersion, (long)v.minorVersion];
            break;
        }
        case ZH_INFO_DATA_DIR: s = [fm URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject.path; break;
        case ZH_INFO_CACHE_DIR: s = [fm URLsForDirectory:NSCachesDirectory inDomains:NSUserDomainMask].firstObject.path; break;
        case ZH_INFO_LOCALE: s = NSLocale.preferredLanguages.firstObject; break;
        case ZH_INFO_APP_ID: s = b.bundleIdentifier; break;
        case ZH_INFO_APP_VERSION: s = [b objectForInfoDictionaryKey:@"CFBundleShortVersionString"]; break;
        case ZH_INFO_FONT_DIR: {
#if TARGET_OS_IOS && !TARGET_OS_SIMULATOR
            if (access("/System/Library/Fonts/Core/SFUI.ttf", R_OK) == 0) {
                s = @"/System/Library/Fonts";
                break;
            }
#endif
            // The simulator keeps them inside of its own runtime, so the place is asked for.
            CTFontRef f = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 17, NULL);
            NSURL *url = f ? CFBridgingRelease(CTFontCopyAttribute(f, kCTFontURLAttribute)) : nil;
            if (f) CFRelease(f);
            NSString *dir = url.path.stringByDeletingLastPathComponent;
            s = [dir.lastPathComponent hasPrefix:@"Core"] ? dir.stringByDeletingLastPathComponent : dir;
            break;
        }
        case ZH_INFO_LAUNCH: {
            NSArray *args = NSProcessInfo.processInfo.arguments;
            s = args.count > 1u ? [[args subarrayWithRange:NSMakeRange(1, args.count - 1u)] componentsJoinedByString:@"\n"] : @"";
            break;
        }
    }
    // An app of its own folder on macOS shares these two with every other one.
    if ((what == ZH_INFO_DATA_DIR || what == ZH_INFO_CACHE_DIR) && !TARGET_OS_IOS && b.bundleIdentifier) s = [s stringByAppendingPathComponent:b.bundleIdentifier];
    if (what == ZH_INFO_DATA_DIR || what == ZH_INFO_CACHE_DIR) [fm createDirectoryAtPath:s withIntermediateDirectories:YES attributes:nil error:NULL];
    const char *utf8 = s.UTF8String ?: "";
    size_t n = strlen(utf8);
    if (n > cap) n = 0;
    memcpy(out, utf8, n);
    return (int32_t)n;
}
