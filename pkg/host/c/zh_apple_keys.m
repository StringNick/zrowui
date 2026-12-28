// Secrets in the Keychain, and whether it is the owner of the device who holds it.
#include "zh_apple.h"

#include <TargetConditionals.h>
#import <LocalAuthentication/LocalAuthentication.h>
#import <Security/Security.h>
#if !TARGET_OS_IOS
#include <dlfcn.h>
#endif

static LAContext *zh_new_la_context(void) {
#if TARGET_OS_IOS
    return [LAContext new];
#else
    static Class cls;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (dlopen("/System/Library/Frameworks/LocalAuthentication.framework/LocalAuthentication", RTLD_LAZY | RTLD_LOCAL))
            cls = NSClassFromString(@"LAContext");
    });
    return cls ? [cls new] : nil;
#endif
}

#if TARGET_OS_IOS
#define ZH_BIOMETRICS ZH_USE_FACE_ID
#else
#define ZH_BIOMETRICS 1
#endif

uint64_t zh_apple_keys_caps(void) { return ZH_CAN_SECRETS | (ZH_BIOMETRICS ? ZH_CAN_BIOMETRICS : 0); }

static NSMutableDictionary *item(NSString *key) {
    NSString *service = NSBundle.mainBundle.bundleIdentifier ?: NSProcessInfo.processInfo.processName;
    return [@{ (id)kSecClass : (id)kSecClassGenericPassword, (id)kSecAttrService : service, (id)kSecAttrAccount : key } mutableCopy];
}

static void fail(OSStatus s, zh_answer done) {
    if (s == errSecUserCanceled) done(ZH_ANSWER_CANCELLED, nil);
    else if (s == errSecAuthFailed) done(ZH_ANSWER_DENIED, nil);
    else done(ZH_ANSWER_FAILED, CFBridgingRelease(SecCopyErrorMessageString(s, NULL)) ?: [NSString stringWithFormat:@"%d", (int)s]);
}

// The person is asked by the system; `done` hears only what is not a yes.
static void owner(LAContext *c, NSString *reason, zh_answer done, void (^then)(void)) {
    if (!c) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
    NSError *e = nil;
    if (![c canEvaluatePolicy:LAPolicyDeviceOwnerAuthentication error:&e]) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
    [c evaluatePolicy:LAPolicyDeviceOwnerAuthentication localizedReason:reason.length ? reason : @"Unlock" reply:^(BOOL ok, NSError *err) {
        if (ok) { then(); return; }
        if (err.code == LAErrorAuthenticationFailed) done(ZH_ANSWER_DENIED, nil);
        else if (err.code == LAErrorUserCancel || err.code == LAErrorSystemCancel || err.code == LAErrorAppCancel) done(ZH_ANSWER_CANCELLED, nil);
        else done(ZH_ANSWER_FAILED, err.localizedDescription);
    }];
}

static void set_secret(NSString *key, NSString *value, bool guarded, zh_answer done) {
    SecItemDelete((__bridge CFDictionaryRef)item(key));
    NSMutableDictionary *q = item(key);
    q[(id)kSecValueData] = [value dataUsingEncoding:NSUTF8StringEncoding];
#if TARGET_OS_IOS
    if (guarded) {
        // Kept by the Secure Enclave: not even this app reads it without the person.
        q[(id)kSecAttrAccessControl] = CFBridgingRelease(SecAccessControlCreateWithFlags(NULL, kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly, kSecAccessControlUserPresence, NULL));
    } else {
        q[(id)kSecAttrAccessible] = (id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
    }
#else
    // An app without entitlements has only the login keychain, which knows no such rule: `get_secret` asks before it reads.
    if (guarded) q[(id)kSecAttrDescription] = @"guarded";
#endif
    OSStatus s = SecItemAdd((__bridge CFDictionaryRef)q, NULL);
    if (s == errSecSuccess) done(ZH_ANSWER_OK, nil);
    else fail(s, done);
}

static void read_secret(NSMutableDictionary *q, zh_answer done) {
    q[(id)kSecReturnData] = @YES;
    CFTypeRef out = NULL;
    OSStatus s = SecItemCopyMatching((__bridge CFDictionaryRef)q, &out);
    NSData *d = CFBridgingRelease(out);
    if (s == errSecItemNotFound) done(ZH_ANSWER_OK, @"Missing");
    else if (s != errSecSuccess) fail(s, done);
    else done(ZH_ANSWER_OK, @{ @"Text" : @{ @"text" : [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"" } });
}

static void get_secret(NSString *key, NSString *reason, zh_answer done) {
    NSMutableDictionary *q = item(key);
#if TARGET_OS_IOS
    LAContext *c = zh_new_la_context();
    c.localizedReason = reason.length ? reason : @"Unlock";
    q[(id)kSecUseAuthenticationContext] = c;
    read_secret(q, done);
#else
    NSMutableDictionary *about = item(key);
    about[(id)kSecReturnAttributes] = @YES;
    CFTypeRef out = NULL;
    SecItemCopyMatching((__bridge CFDictionaryRef)about, &out);
    NSDictionary *has = CFBridgingRelease(out);
    if ([has[(id)kSecAttrDescription] isEqual:@"guarded"]) owner(zh_new_la_context(), reason, done, ^{ read_secret(q, done); });
    else read_secret(q, done);
#endif
}

bool zh_apple_keys(NSString *op, NSDictionary *a, zh_answer done) {
    // The Keychain is another process, and it may wait for the person. One after the other: what was set is there for the next `SecretGet`.
    static dispatch_queue_t q;
    if (!q) q = dispatch_queue_create("zrowui.keys", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    if ([op isEqualToString:@"SecretSet"]) { dispatch_async(q, ^{ set_secret(a[@"key"], a[@"value"], [a[@"guarded"] boolValue], done); }); return true; }
    if ([op isEqualToString:@"SecretGet"]) { dispatch_async(q, ^{ get_secret(a[@"key"], a[@"reason"], done); }); return true; }
    if ([op isEqualToString:@"SecretDelete"]) {
        dispatch_async(q, ^{
            OSStatus s = SecItemDelete((__bridge CFDictionaryRef)item(a[@"key"]));
            if (s == errSecSuccess) done(ZH_ANSWER_OK, nil);
            else if (s == errSecItemNotFound) done(ZH_ANSWER_OK, @"Missing");
            else fail(s, done);
        });
        return true;
    }
    if (ZH_BIOMETRICS && [op isEqualToString:@"Authenticate"]) { owner(zh_new_la_context(), a[@"reason"], done, ^{ done(ZH_ANSWER_OK, nil); }); return true; }
    return false;
}
