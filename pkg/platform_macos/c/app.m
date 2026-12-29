// See services.h (application). Objective-C with ARC; main thread only. The first NSApplicationDelegate. It only reports
// to C callbacks that queue; nothing here blocks on, or calls into, JavaScript.
#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>

#include "loop.h"
#include "services_internal.h"

static zs_app_host host;
static void (*open_files_cb)(void *user, const uint8_t *bytes, uint32_t length);
static void *open_files_user;
static bool installed;
static NSSet<NSString *> *open_schemes;
#ifdef ZR_TEST_HOOKS
static NSDictionary *test_bundle_info;
void zs_app_test_bundle_info(NSDictionary *info) { if (zs_is_main() && !installed) test_bundle_info = info; }
#endif

static bool scheme_valid(NSString *s) {
    if (![s isKindOfClass:NSString.class] || !s.length) return false;
    for (NSUInteger i = 0; i < s.length; i++) {
        unichar c = [s characterAtIndex:i];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!letter && (i == 0 || !((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))) return false;
    }
    return true;
}
static NSSet<NSString *> *bundle_schemes(NSDictionary *info) {
    id identity = info[@"CFBundleIdentifier"];
    if (![identity isKindOfClass:NSString.class] || ![identity length]) return nil;
    NSCharacterSet *bad = [[NSCharacterSet characterSetWithCharactersInString:@"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-."] invertedSet];
    if ([identity rangeOfCharacterFromSet:bad].location != NSNotFound || [identity hasPrefix:@"."] || [identity hasSuffix:@"."] || [identity containsString:@".."]) return nil;
    id types = info[@"CFBundleURLTypes"];
    if (![types isKindOfClass:NSArray.class]) return nil;
    NSMutableSet<NSString *> *schemes = [NSMutableSet set];
    for (id entry in types) {
        if (![entry isKindOfClass:NSDictionary.class]) continue;
        id values = entry[@"CFBundleURLSchemes"];
        if (![values isKindOfClass:NSArray.class]) continue;
        for (id value in values) if (scheme_valid(value)) [schemes addObject:[value lowercaseString]];
    }
    return schemes.count ? [schemes copy] : nil;
}
int zs_app_deeplink_available(void) { return zs_is_main() && installed && host.on_open_urls && open_schemes.count ? 1 : 0; }
static uint32_t quit_token;
static ZSAppDelegate *delegate;
static bool terminate_later_pending;  // a ZS_QUIT_SYSTEM request awaits zs_app_reply_terminate
static NSAppleEventManagerSuspensionID held_quit;  // the Apple Event of that request, while a pumped loop holds it itself
static uint32_t held_answer;  // what the last one was told, for tests: 1 accepted, 2 refused
static uint32_t test_reason;
#ifdef ZR_TEST_HOOKS
static atomic_bool test_record_termination;
static atomic_uint test_finalize_calls, test_finalize_accepts;
#endif
static bool quit_repeat;  // the request being delivered is a held Cmd+Q's auto-repeat

// Completion sink and generation (zs_services_start/stop).
static zs_completions sink;
static uint64_t generation, generation_counter;

uint64_t zs_generation(void) { return generation; }
const zs_completions *zs_sink(void) { return generation ? &sink : NULL; }

// The reason of the quit Apple Event being handled (Cmd+Q and the Dock send kAEQuitApplication without one).
static bool system_terminate(void) {
    uint32_t reason = test_reason;
    if (!reason) {
        NSAppleEventDescriptor *event = [NSAppleEventManager sharedAppleEventManager].currentAppleEvent;
        reason = (uint32_t)[[event paramDescriptorForKeyword:kAEQuitReason] enumCodeValue];
    }
    return reason == kAELogOut || reason == kAEReallyLogOut || reason == kAEShowRestartDialog || reason == kAEShowShutdownDialog ||
           reason == kAERestart || reason == kAEShutDown;
}

static bool deliver_system_quit(void) {
    if (!host.on_quit_request) return false;
    terminate_later_pending = true;
    if (++quit_token == 0) quit_token = 1;
    host.on_quit_request(host.user, quit_token, ZS_QUIT_SYSTEM);
    return true;
}

// With NSTerminateLater AppKit stays inside -terminate: until it has the answer. A loop that is pumped stands still there, so the app could never
// answer. Such a loop holds the Apple Event itself and goes on turning. Everything else goes the way of AppKit.
@interface ZSQuitHandler : NSObject
@end
@implementation ZSQuitHandler
+ (void)quit:(NSAppleEventDescriptor *)event reply:(NSAppleEventDescriptor *)reply {
    (void)event;
    if (installed && host.on_quit_request && zl_is_pump_mode() && system_terminate()) {
        // A second one while the first waits is told no: the answer to the first ends the app or not.
        if (!terminate_later_pending && (held_quit = [[NSAppleEventManager sharedAppleEventManager] suspendCurrentAppleEvent])) {
            deliver_system_quit();
            return;
        }
    } else {
        [NSApp terminate:nil];
    }
    [reply setParamDescriptor:[NSAppleEventDescriptor descriptorWithInt32:userCanceledErr] forKeyword:keyErrorNumber];
}
@end

// AppKit puts its own handler in place while it launches, so this one comes after that.
static void take_quit_event(void) {
    [[NSAppleEventManager sharedAppleEventManager] setEventHandler:ZSQuitHandler.class andSelector:@selector(quit:reply:)
                                                    forEventClass:kCoreEventClass andEventID:kAEQuitApplication];
}

static void deliver_open_files(NSArray<NSString *> *paths) {
    if (!open_files_cb || !paths.count) return;
    uint8_t bytes[64 * 1024];
    uint32_t version = 1, count = (uint32_t)paths.count;
    if (paths.count > 32) { open_files_cb(open_files_user, NULL, 0); return; }
    memcpy(bytes, &version, 4); memcpy(bytes + 4, &count, 4);
    size_t at = 8;
    for (id item in paths) {
        if (![item isKindOfClass:NSString.class]) { open_files_cb(open_files_user, NULL, 0); return; }
        NSString *path = (NSString *)item;
        NSUInteger size = [path lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (!size || size > 4096 || at + 4 + size > sizeof bytes) { open_files_cb(open_files_user, NULL, 0); return; }
        NSData *utf8 = [path dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
        if (!utf8 || utf8.length != size) { open_files_cb(open_files_user, NULL, 0); return; }
        uint32_t length = (uint32_t)utf8.length;
        memcpy(bytes + at, &length, 4); at += 4;
        memcpy(bytes + at, utf8.bytes, length); at += length;
    }
    open_files_cb(open_files_user, bytes, (uint32_t)at);
}

@implementation ZSAppDelegate
- (void)applicationWillFinishLaunching:(NSNotification *)n { (void)n; take_quit_event(); }
- (void)application:(NSApplication *)sender openFiles:(NSArray<NSString *> *)filenames {
    if (installed && self == delegate && filenames.count) {
        deliver_open_files(filenames);
    }
    [sender replyToOpenOrPrint:NSApplicationDelegateReplySuccess];
}
- (void)application:(NSApplication *)sender openURLs:(NSArray<NSURL *> *)urls {
    (void)sender;
    if (!installed || self != delegate) return;
    // Separate local file URLs (Finder / Dock drop) when a file-open handler is installed, without disturbing custom-scheme deeplinks.
    if (open_files_cb && urls.count) {
        NSMutableArray<NSString *> *filePaths = nil;
        NSMutableArray<NSURL *> *otherUrls = nil;
        for (id item in urls) {
            if ([item isKindOfClass:NSURL.class] && [(NSURL *)item isFileURL]) {
                NSString *p = [(NSURL *)item path];
                if (p.length) {
                    if (!filePaths) filePaths = [NSMutableArray array];
                    [filePaths addObject:p];
                }
            } else {
                if (!otherUrls) otherUrls = [NSMutableArray array];
                [otherUrls addObject:item];
            }
        }
        if (filePaths.count) {
            deliver_open_files(filePaths);
            if (!otherUrls.count) return;
            urls = otherUrls;
        }
    }
    if (!zs_app_deeplink_available()) return;
    // One callback is atomic. Never normalize, decode or expose input in diagnostics.
    uint8_t bytes[64 * 1024];
    uint32_t version = 1, count = (uint32_t)urls.count;
    if (!urls.count || urls.count > 32) { host.on_open_urls(host.user, NULL, 0); return; }
    memcpy(bytes, &version, 4); memcpy(bytes + 4, &count, 4);
    size_t at = 8;
    for (id url in urls) {
        if (![url isKindOfClass:NSURL.class]) { host.on_open_urls(host.user, NULL, 0); return; }
        NSString *scheme = [url scheme];
        if (!scheme || ![open_schemes containsObject:scheme.lowercaseString]) { host.on_open_urls(host.user, NULL, 0); return; }
        NSString *absolute = [url absoluteString];
        NSUInteger size = [absolute lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (!size || size > 8192 || at + 4 + size > sizeof bytes) { host.on_open_urls(host.user, NULL, 0); return; }
        NSData *utf8 = [absolute dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
        if (!utf8 || utf8.length != size) { host.on_open_urls(host.user, NULL, 0); return; }
        uint32_t length = (uint32_t)utf8.length;
        memcpy(bytes + at, &length, 4); at += 4;
        memcpy(bytes + at, utf8.bytes, length); at += length;
    }
    host.on_open_urls(host.user, bytes, (uint32_t)at);
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender {
    (void)sender;
    if (!installed) return NSTerminateCancel;
    // Logout, restart and shutdown must not be aborted by the two-phase user quit: answer later, the core replies.
    if (system_terminate()) {
        if (terminate_later_pending) return NSTerminateLater;
        return deliver_system_quit() ? NSTerminateLater : NSTerminateCancel;
    }
    // Two-phase user quit: always cancel here. The core asks the Worker and starts the loop's own stop if accepted. A held Cmd+Q
    // repeats the menu item's terminate: action; the core must see that it is a repeat, not a deliberate second press.
    if (host.on_quit_request) {
        if (++quit_token == 0) quit_token = 1;
        NSEvent *e = NSApp.currentEvent;
        quit_repeat = e && e.type == NSEventTypeKeyDown && e.isARepeat;
        host.on_quit_request(host.user, quit_token, ZS_QUIT_USER);
        quit_repeat = false;
    }
    return NSTerminateCancel;
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)flag {
    (void)sender;
    if (installed && host.on_reopen) {
        host.on_reopen(host.user, flag ? 1 : 0);
    } else if (!flag) {
        zs_app_activate_front();
    }
    return YES;
}
- (void)applicationDidBecomeActive:(NSNotification *)n {
    (void)n;
    if (installed && host.on_active) host.on_active(host.user, 1);
}
- (void)applicationDidResignActive:(NSNotification *)n {
    (void)n;
    if (installed && host.on_active) host.on_active(host.user, 0);
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return NO;
}
@end

ZSAppDelegate *zs_app_delegate_for_test(void) { return delegate; }

int zs_app_termination_pending(void) { return zs_is_main() && installed && terminate_later_pending ? 1 : 0; }

int zs_app_quit_is_repeat(void) { return zs_is_main() && quit_repeat ? 1 : 0; }

void zs_app_activate_front(void) {
    if (!zs_is_main()) return;
    @autoreleasepool {
        if (@available(macOS 14.0, *)) {
            [NSApp activate];
        } else {
            [NSApp activateIgnoringOtherApps:YES];
        }
        NSWindow *target = NSApp.keyWindow.canBecomeKeyWindow ? NSApp.keyWindow : nil;
        if (!target && NSApp.mainWindow.canBecomeKeyWindow) target = NSApp.mainWindow;
        if (!target) {
            for (NSWindow *candidate in NSApp.windows) {
                if (!candidate.canBecomeKeyWindow || !(candidate.visible || candidate.miniaturized)) continue;
                target = candidate;
                break;
            }
        }
        if (!target) return;
        if (target.miniaturized) [target deminiaturize:nil];
        [target makeKeyAndOrderFront:nil];
    }
}

void zs_app_set_open_files_handler(void (*cb)(void *user, const uint8_t *bytes, uint32_t length), void *user) {
    if (!zs_is_main()) return;
    open_files_cb = cb;
    open_files_user = user;
}

void zs_app_detach(void) {
    if (!zs_is_main() || !installed) return;
    memset(&host, 0, sizeof host);
    open_files_cb = NULL;
    open_files_user = NULL;
    open_schemes = nil;
    quit_repeat = false;
}

int zs_app_install(const zs_app_host *h) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!h) return ZS_INVALID;
    if (installed || terminate_later_pending) return ZS_UNAVAILABLE;
    @autoreleasepool {
        [NSApplication sharedApplication];
        host = *h;
        NSDictionary *info = NSBundle.mainBundle.infoDictionary;
#ifdef ZR_TEST_HOOKS
        if (test_bundle_info) info = test_bundle_info;
#endif
        open_schemes = bundle_schemes(info);
        quit_token = 0;
        quit_repeat = false;
        delegate = [ZSAppDelegate new];
        NSApp.delegate = delegate;
        installed = true;
        if (zl_is_launched()) take_quit_event();
        return ZS_OK;
    }
}

void zs_app_uninstall(void) {
    if (!zs_is_main() || !installed) return;
    @autoreleasepool {
        open_schemes = nil;
        open_files_cb = NULL;
        open_files_user = NULL;
        if (terminate_later_pending) {
            memset(&host, 0, sizeof host);
            return;
        }
        installed = false;
        terminate_later_pending = false;
        quit_repeat = false;
        if (NSApp.delegate == delegate) NSApp.delegate = nil;
        delegate = nil;
        memset(&host, 0, sizeof host);
    }
}

int zs_app_set_activation(uint32_t policy) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (policy != ZS_ACTIVATION_ACCESSORY && policy != ZS_ACTIVATION_REGULAR) return ZS_INVALID;
    @autoreleasepool {
        [NSApplication sharedApplication];
        const NSApplicationActivationPolicy want = policy == ZS_ACTIVATION_REGULAR ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyAccessory;
        if (NSApp.activationPolicy == want) return ZS_OK;
        return [NSApp setActivationPolicy:want] ? ZS_OK : ZS_FAILED;
    }
}

int zs_app_reply_terminate(int accept) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!terminate_later_pending) return ZS_INVALID;
    @autoreleasepool {
        terminate_later_pending = false;
        if (!held_quit) {
            [NSApp replyToApplicationShouldTerminate:accept != 0];
            return ZS_OK;
        }
        NSAppleEventManager *events = [NSAppleEventManager sharedAppleEventManager];
        if (!accept) {
            [[events replyAppleEventForSuspensionID:held_quit] setParamDescriptor:[NSAppleEventDescriptor descriptorWithInt32:userCanceledErr]
                                                                       forKeyword:keyErrorNumber];
        }
        [events resumeWithSuspensionID:held_quit];
        held_quit = NULL;
        held_answer = accept ? 1 : 2;
        return ZS_OK;
    }
}

int zs_app_finalize_termination(void) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
#ifdef ZR_TEST_HOOKS
    if (atomic_load(&test_record_termination)) {
        // TEST ONLY: never answers AppKit; records what a real logout would have accepted.
        atomic_fetch_add(&test_finalize_calls, 1);
        if (terminate_later_pending) {
            terminate_later_pending = false;
            atomic_fetch_add(&test_finalize_accepts, 1);
        }
        if (NSApp.delegate == delegate) NSApp.delegate = nil;
        delegate = nil;
        installed = false;
        memset(&host, 0, sizeof host);
        return ZS_OK;
    }
#endif
    if (!terminate_later_pending) return ZS_OK;  // normal quit or a repeated call: nothing to answer
    if (!installed) return ZS_UNAVAILABLE;       // impossible through this API: pending termination keeps the delegate
    const int rc = zs_app_reply_terminate(1);    // may terminate the process
    if (rc == ZS_OK && !terminate_later_pending && NSApp.delegate == delegate) {
        installed = false;
        delegate = nil;
        memset(&host, 0, sizeof host);
    }
    return rc;
}

#ifdef ZR_TEST_HOOKS
// TEST ONLY (root.zig exports these with -Dtest-hooks=true): drive the real delegate without Cmd+Q/accessibility.
static void test_quit_on_main(uint32_t kind) {
    if (!installed || !delegate) return;
    if (kind == ZS_QUIT_SYSTEM) zs_app_test_quit_reason('logo');
    [delegate applicationShouldTerminate:NSApp];
    if (kind == ZS_QUIT_SYSTEM) zs_app_test_quit_reason(0);
}

int zs_app_test_quit(uint32_t kind) {
    if (kind != ZS_QUIT_USER && kind != ZS_QUIT_SYSTEM) return ZS_INVALID;
    // Any thread: the delegate runs on the main queue. The caller waits for event 65 (user) or for the loop to stop (system).
    dispatch_async(dispatch_get_main_queue(), ^{ test_quit_on_main(kind); });
    return ZS_OK;
}

void zs_app_test_terminate_record(int record) {
    atomic_store(&test_record_termination, record != 0);
}

int zs_app_test_terminate_state(uint32_t *out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out) return ZS_INVALID;
    out[0] = atomic_load(&test_finalize_calls);
    out[1] = atomic_load(&test_finalize_accepts);
    out[2] = terminate_later_pending ? 1 : 0;
    return ZS_OK;
}
#endif

void zs_app_test_quit_reason(uint32_t reason) {
    if (zs_is_main()) test_reason = reason;
}

int zs_app_test_system_quit(void) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!installed || !delegate) return ZS_UNAVAILABLE;
    if (!host.on_quit_request) return ZS_UNAVAILABLE;  // detached: nobody to receive the request
    const uint32_t saved = test_reason;
    test_reason = 'logo';  // kAELogOut
    const NSApplicationTerminateReply reply = [delegate applicationShouldTerminate:NSApp];
    test_reason = saved;
    return reply == NSTerminateLater ? ZS_OK : ZS_FAILED;
}

int zs_app_test_quit_event(void) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        held_answer = 0;
        NSAppleEventDescriptor *me = [NSAppleEventDescriptor descriptorWithProcessIdentifier:getpid()];
        NSAppleEventDescriptor *quit = [NSAppleEventDescriptor appleEventWithEventClass:kCoreEventClass eventID:kAEQuitApplication targetDescriptor:me
                                                                               returnID:kAutoGenerateReturnID transactionID:kAnyTransactionID];
        [quit setParamDescriptor:[NSAppleEventDescriptor descriptorWithEnumCode:kAELogOut] forKeyword:kAEQuitReason];
        NSError *error = nil;
        [quit sendEventWithOptions:NSAppleEventSendNoReply | NSAppleEventSendNeverInteract timeout:1 error:&error];
        return !error || error.code == errAETimeout ? ZS_OK : ZS_FAILED;  // held by the handler, it looks late to the sender, which is this process
    }
}

uint32_t zs_app_test_quit_answer(void) { return held_answer; }

int zs_app_test_terminate_pending(int on) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!installed) return ZS_UNAVAILABLE;
    if (on) {
        if (terminate_later_pending) return ZS_INVALID;
        terminate_later_pending = true;
    } else {
        terminate_later_pending = false;
    }
    return ZS_OK;
}

int zs_services_start(const zs_completions *c) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!c || !c->panel || !c->url || !c->popup) return ZS_INVALID;
    if (generation) return ZS_UNAVAILABLE;
    if (zs_pb_outstanding()) return ZS_UNAVAILABLE;  // a stuck pasteboard job of the previous run: a new run never overlaps it
    sink = *c;
    generation = ++generation_counter;
    return ZS_OK;
}

void zs_services_stop(void) {
    if (!zs_is_main()) return;
    // Complete everything open while the sink is still current, then drop whatever arrives later.
    zs_notifications_stop();
    zs_menu_cancel_tracking();
    zs_alerts_cancel_all();
    zs_panels_cancel_all();
    zs_menu_set_handler(NULL, NULL);
    zs_menu_set_ime_block(0);  // the next attachment starts without a composition
    generation = 0;
    memset(&sink, 0, sizeof sink);
}
