// The iOS side of the host contract: host_ios.m (app, window, touches, frames), text_ios.m (keyboard), menu_ios.m (Cut, Copy, Paste), ax_ios.m (VoiceOver).
#ifndef ZH_IOS_H
#define ZH_IOS_H

#import <UIKit/UIKit.h>

#include "../c/zh.h"
#include "../c/zh_apple.h"

// The keyboard's view of the focused field. It covers the window, draws nothing and takes no touches.
@interface ZhTextInput : UIView <UITextInput, UITextInputTraits>
- (void)takeEditor:(const zh_editor *)e;       // main thread
- (void)letGo;
@end

// What VoiceOver walks over: one element for each node of the packed tree.
@interface ZhAxTree : NSObject
- (void)takePacked:(NSData *)packed;
- (NSArray *)elementsIn:(UIView *)view;
@end

UIView *zh_ios_view(void);
id zh_ios_gpu_device(void);
ZhTextInput *zh_ios_input(void);
UIViewController *zh_ios_controller(void);
void zh_ios_put_screen(void);
// Forwards the keys that are no text. YES when all of them went to the app.
BOOL zh_ios_keys(NSSet<UIPress *> *presses, BOOL down, BOOL typing);


// sound_ios.m
bool zh_ios_sound(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_sound_caps(void);

// place_ios.m
bool zh_ios_place(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_place_caps(void);

// save_ios.m
bool zh_ios_save(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_save_caps(void);

// live_ios.m
bool zh_ios_live(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_live_caps(void);
void zh_ios_live_start(void);
// True for a link from a tap on a live activity or a widget.
bool zh_ios_live_tap(NSURL *url);

// motion_ios.m
bool zh_ios_motion(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_motion_caps(void);
// The window may stand another way now.
void zh_ios_motion_turned(void);
#if ZH_USE_MOTION
// A `PermissionState`, and the question: `then` comes on any thread when it is answered.
NSString *zh_ios_motion_state(void);
void zh_ios_motion_question(dispatch_block_t then);
#endif

// contacts_ios.m
bool zh_ios_contacts(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_contacts_caps(void);
#if ZH_USE_CONTACTS
// A `PermissionState`, and the question: `then` comes on any thread when it is answered.
NSString *zh_ios_contacts_state(void);
void zh_ios_contacts_question(dispatch_block_t then);
#endif

// calendar_ios.m
bool zh_ios_calendar(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_calendar_caps(void);
#if ZH_USE_CALENDAR
// A `PermissionState`, and the question: `then` comes on any thread when it is answered.
NSString *zh_ios_calendar_state(void);
void zh_ios_calendar_question(dispatch_block_t then);
#endif

// bluetooth_ios.m
bool zh_ios_bluetooth(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_bluetooth_caps(void);
#if ZH_USE_BLUETOOTH
// A `PermissionState`, and the question: `then` comes on any thread when it is answered.
NSString *zh_ios_bluetooth_state(void);
void zh_ios_bluetooth_question(dispatch_block_t then);
#endif

// nfc_ios.m
bool zh_ios_nfc(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_nfc_caps(void);

// camera_ios.m
bool zh_ios_camera(NSString *op, NSDictionary *a, zh_answer done);
uint64_t zh_ios_camera_caps(void);
// The window may stand another way now.
void zh_ios_camera_turned(void);

#if ZH_USE_CAMERA
#import <AVFoundation/AVFoundation.h>
// One camera and what it gives. It works on a queue of its own; the blocks are called there.
@interface ZhCamera : NSObject
@property (nonatomic, readonly) AVCaptureSession *session;
@property (nonatomic, copy) void (^onCode)(NSString *text);
@property (nonatomic, copy) void (^onPicture)(CVPixelBufferRef picture);
// `why` is a `CameraEnd`, nil when it runs.
@property (nonatomic, copy) void (^onState)(NSString *why);
- (void)run:(NSDictionary *)camera way:(UIInterfaceOrientation)way;
- (void)stop;
@end
// Stops the one of the app's view for as long as the scanner has the camera.
void zh_ios_camera_hold(bool on);
UIInterfaceOrientation zh_ios_way(void);
#endif

// menu_ios.m
void zh_ios_edit_menu(NSDictionary *a, zh_answer done);
int zh_ios_may_edit(SEL action);
void zh_ios_edited(NSString *name);
NSString *zh_ios_pasted(void);

#endif
