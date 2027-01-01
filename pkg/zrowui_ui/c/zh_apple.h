// What macOS and iOS do in the same way for `HostAsk` (system.blood), in zh_apple.m.
#ifndef ZH_APPLE_H
#define ZH_APPLE_H

#include "zh.h"

#ifdef __OBJC__
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
// `reply` is the value of a `HostReply` for ZH_ANSWER_OK, nil for `Done`; the words of what went wrong for ZH_ANSWER_FAILED. Any thread, once.
typedef void (^zh_answer)(uint32_t status, id reply);
CGRect zh_apple_rect(NSDictionary *spot);
// `name` with its fields as a `SystemEvent`.
void zh_apple_event(NSString *name, NSDictionary *fields);

// One file for each group of asks. Main thread; false when the ask is not one of its.
bool zh_apple_notices(NSString *op, NSDictionary *a, zh_answer done);
bool zh_apple_keys(NSString *op, NSDictionary *a, zh_answer done);
// A `PickedFile`, and a new place for one.
NSDictionary *zh_apple_file(NSURL *url);
NSURL *zh_apple_place(NSString *name);
bool zh_apple_pick(NSString *op, NSDictionary *a, zh_answer done);
bool zh_apple_net(NSString *op, NSDictionary *a, zh_answer done);
bool zh_apple_permission(NSString *op, NSDictionary *a, zh_answer done);

// Goes on with `then` on the main thread when the person allows `of` (a `Permission`), asking when nobody has; else `done` hears the no. Any thread.
void zh_apple_when(NSString *of, zh_answer done, dispatch_block_t then);
void zh_apple_ask_notices(void (^then)(BOOL ok));

void zh_apple_push_token(NSData *token);
void zh_apple_push_failed(NSError *e);
void zh_apple_push(NSDictionary *payload, bool opened);
#endif

// What an iOS app uses is said by its builder (`uses` in zrowui.pack.json): code for the rest is not in it, which the App Store wants so.
#ifndef ZH_USE_NOTIFICATIONS
#define ZH_USE_NOTIFICATIONS 0
#endif
#ifndef ZH_USE_PUSH
#define ZH_USE_PUSH 0
#endif
#ifndef ZH_USE_CAMERA
#define ZH_USE_CAMERA 0
#endif
#ifndef ZH_USE_FACE_ID
#define ZH_USE_FACE_ID 0
#endif
#ifndef ZH_USE_PHOTOS
#define ZH_USE_PHOTOS 0
#endif
#ifndef ZH_USE_LOCAL_NETWORK
#define ZH_USE_LOCAL_NETWORK 0
#endif
#ifndef ZH_USE_MICROPHONE
#define ZH_USE_MICROPHONE 0
#endif
#ifndef ZH_USE_SPEECH
#define ZH_USE_SPEECH 0
#endif
#ifndef ZH_USE_LOCATION
#define ZH_USE_LOCATION 0
#endif
#ifndef ZH_USE_EXACT_LOCATION
#define ZH_USE_EXACT_LOCATION 0
#endif
#ifndef ZH_USE_PHOTO_LIBRARY
#define ZH_USE_PHOTO_LIBRARY 0
#endif
#ifndef ZH_USE_MOTION
#define ZH_USE_MOTION 0
#endif
#ifndef ZH_USE_CONTACTS
#define ZH_USE_CONTACTS 0
#endif
#ifndef ZH_USE_CALENDAR
#define ZH_USE_CALENDAR 0
#endif
#ifndef ZH_USE_BLUETOOTH
#define ZH_USE_BLUETOOTH 0
#endif
#ifndef ZH_USE_NFC
#define ZH_USE_NFC 0
#endif
// 1: live activities, 2: widgets.
#ifndef ZH_LIVE
#define ZH_LIVE 0
#endif
#define ZH_USE_PLACE (ZH_USE_LOCATION || ZH_USE_EXACT_LOCATION)

uint64_t zh_apple_notices_caps(void);
uint64_t zh_apple_keys_caps(void);
uint64_t zh_apple_pick_caps(void);
void zh_apple_pick_cancel_all(void);
void zh_apple_pick_window_closing(void *native_window);
void zh_apple_pick_test_hidden(int on);
uint64_t zh_apple_net_caps(void);
void zh_apple_notices_start(void);
void zh_apple_permission_look(void);

uint64_t zh_apple_caps(void);
uint64_t zh_apple_uses(void);
int32_t zh_apple_ask(uint64_t id, const char *json, size_t len);
int32_t zh_apple_info(uint32_t what, char *out, size_t cap);

// Bits of `Ability` (caps.blood), in its order. ZH_CAN_MANY_WINDOWS is in zh.h.
enum {
    ZH_CAN_TRAY = 1u << 0, ZH_CAN_CLIPBOARD = 1u << 2, ZH_CAN_SOFT_KEYBOARD = 1u << 3, ZH_CAN_SYSTEM_BACK = 1u << 4,
    ZH_CAN_EDIT_MENU = 1u << 5, ZH_CAN_OPEN_URL = 1u << 6, ZH_CAN_LINKS = 1u << 7, ZH_CAN_SHARE = 1u << 8, ZH_CAN_NOTICES = 1u << 9,
    ZH_CAN_NOTICE_REPLY = 1u << 10, ZH_CAN_PUSH = 1u << 11, ZH_CAN_BADGE = 1u << 12, ZH_CAN_SECRETS = 1u << 13, ZH_CAN_BIOMETRICS = 1u << 14,
    ZH_CAN_SCAN_CODE = 1u << 15, ZH_CAN_PICK_PHOTO = 1u << 16, ZH_CAN_PICK_FILE = 1u << 17, ZH_CAN_REACH = 1u << 18, ZH_CAN_BACKGROUND_TIME = 1u << 19,
    ZH_CAN_KEEP_AWAKE = 1u << 20, ZH_CAN_HAPTICS = 1u << 21, ZH_CAN_SETTINGS = 1u << 22,
    ZH_CAN_PERMISSIONS = 1u << 23,
    ZH_CAN_TAKE_PHOTO = 1u << 24,
    ZH_CAN_LIVE_CAMERA = 1u << 25, ZH_CAN_RECORD_SOUND = 1u << 26, ZH_CAN_SPEECH_TO_TEXT = 1u << 27, ZH_CAN_LOCATION = 1u << 28, ZH_CAN_SAVE_PHOTO = 1u << 29,
    ZH_CAN_LIVE = 1u << 30, ZH_CAN_WIDGETS = 1u << 31,
};
#define ZH_CAN_MOTION (1ull << 32)
#define ZH_CAN_STEPS (1ull << 33)
#define ZH_CAN_CONTACTS (1ull << 34)
#define ZH_CAN_CALENDAR (1ull << 35)
#define ZH_CAN_BLUETOOTH (1ull << 36)
#define ZH_CAN_NFC (1ull << 37)
#define ZH_CAN_PICK_FOLDER (1ull << 38)
#define ZH_CAN_SAVE_FILE (1ull << 39)
#define ZH_CAN_REVEAL_FILE (1ull << 40)

#endif
