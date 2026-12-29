// macOS and iOS: a generic password of the Keychain, `app` its service and `name` its account. Any thread.
// macOS may ask the person, for the password of a locked keychain or for leave to use an entry that a program with another signature made, and the call
// waits for the answer. A refusal is `ZSEC_DENIED`. Only a switch for the whole process keeps those questions away, and that is not ours to turn.
#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>
#import <Security/Security.h>
#include <TargetConditionals.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "secrets.h"

static int32_t answer(OSStatus s, uint8_t *why, size_t cap) {
    switch (s) {
    case errSecSuccess: return ZSEC_OK;
    case errSecItemNotFound: return ZSEC_NONE;
    case errSecInteractionNotAllowed: case errSecInteractionRequired: case errSecAuthFailed: case errSecUserCanceled: return ZSEC_DENIED;
    case errSecNotAvailable: return ZSEC_UNAVAILABLE;
#if !TARGET_OS_IOS
    case errSecNoSuchKeychain: case errSecNoDefaultKeychain: return ZSEC_UNAVAILABLE;
#endif
    default:
        if (cap) snprintf((char *)why, cap, "Keychain %d", (int)s);
        return ZSEC_FAILED;
    }
}

static NSString *text(const uint8_t *p, size_t n) { return n ? [[NSString alloc] initWithBytes:p length:n encoding:NSUTF8StringEncoding] : @""; }

// ---- The keychain of a test ----

#if !TARGET_OS_IOS
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
// Only `secrets_tests.blood` names these. From the first call on, no call of this process reaches another keychain than the one it made.
static bool g_testing;
static SecKeychainRef g_test;
static const char PASSWORD[] = "zrowui-test";

static CFArrayRef search_list(void) {
    CFArrayRef a = NULL;
    SecKeychainCopySearchList(&a);
    return a;
}

// Makes the file or opens it again. An empty path lets go of it. Fails when macOS took the new file among the keychains of the person.
int32_t zsec_test_keychain(const uint8_t *path, size_t len) {
    g_testing = true;
    if (g_test) CFRelease(g_test);
    g_test = NULL;
    if (!len) return 0;
    char p[1024];
    if (len >= sizeof p) return -1;
    memcpy(p, path, len);
    p[len] = 0;
    SecKeychainSetUserInteractionAllowed(FALSE);
    CFArrayRef before = search_list();
    OSStatus s = access(p, F_OK) ? SecKeychainCreate(p, sizeof PASSWORD - 1u, PASSWORD, FALSE, NULL, &g_test) : SecKeychainOpen(p, &g_test);
    if (!s) s = SecKeychainUnlock(g_test, sizeof PASSWORD - 1u, PASSWORD, TRUE);
    CFArrayRef after = search_list();
    if (!s && !(before && after && CFEqual(before, after))) s = -2;
    if (before) CFRelease(before);
    if (after) CFRelease(after);
    if (s && g_test) { CFRelease(g_test); g_test = NULL; }
    return s;
}

int32_t zsec_test_lock(void) { return g_test ? SecKeychainLock(g_test) : -1; }

// An entry that only another program may read, as one that was signed by somebody else.
int32_t zsec_test_foreign(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len) {
    if (!g_test) return -1;
    SecTrustedApplicationRef other = NULL;
    SecAccessRef access = NULL;
    OSStatus s = SecTrustedApplicationCreateFromPath("/usr/bin/true", &other);
    if (!s) s = SecAccessCreate(CFSTR("zrowui test"), (__bridge CFArrayRef) @[ (__bridge id)other ], &access);
    if (!s) {
        s = SecItemAdd((__bridge CFDictionaryRef) @{
            (id)kSecClass : (id)kSecClassGenericPassword, (id)kSecAttrService : text(app, app_len), (id)kSecAttrAccount : text(name, name_len),
            (id)kSecValueData : [@"foreign" dataUsingEncoding:NSUTF8StringEncoding], (id)kSecUseKeychain : (__bridge id)g_test, (id)kSecAttrAccess : (__bridge id)access,
        }, NULL);
    }
    if (access) CFRelease(access);
    if (other) CFRelease(other);
    return s;
}
#pragma clang diagnostic pop

static bool lost(void) { return g_testing && !g_test; }
static void look_in(NSMutableDictionary *q) { if (g_test) q[(id)kSecMatchSearchList] = @[ (__bridge id)g_test ]; }
static void put_in(NSMutableDictionary *q) { if (g_test) q[(id)kSecUseKeychain] = (__bridge id)g_test; }
#else
static bool lost(void) { return false; }
static void look_in(NSMutableDictionary *q) { (void)q; }
static void put_in(NSMutableDictionary *q) { (void)q; }
#endif

// ---- The entries ----

// For the keychain of iOS, which SecItem searches on macOS too: an entry there that wants a face, a finger or a code is refused without a question. The
// keychains of macOS that are files, the login keychain among them, do not look at this.
static LAContext *quiet(void) {
    static Class kind;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        // Loaded with the first secret and not with the program.
        if (dlopen("/System/Library/Frameworks/LocalAuthentication.framework/LocalAuthentication", RTLD_LAZY | RTLD_LOCAL)) kind = NSClassFromString(@"LAContext");
    });
    LAContext *c = [kind new];
    c.interactionNotAllowed = YES;
    return c;
}

static NSDictionary *entry(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len) {
    NSString *service = text(app, app_len), *account = text(name, name_len);
    if (!service || !account) return nil;
    return @{ (id)kSecClass : (id)kSecClassGenericPassword, (id)kSecAttrService : service, (id)kSecAttrAccount : account };
}

static NSMutableDictionary *query(NSDictionary *entry) {
    NSMutableDictionary *q = [entry mutableCopy];
    look_in(q);
    LAContext *c = quiet();
    if (c) q[(id)kSecUseAuthenticationContext] = c;
    return q;
}

// What `HostAsk.SecretSet` kept with `guarded`: only `HostAsk` asks for the face or the finger that opens it. Reads no secret.
static OSStatus about(NSDictionary *entry, bool *guarded) {
    NSMutableDictionary *q = query(entry);
    q[(id)kSecReturnAttributes] = @YES;
    CFTypeRef found = NULL;
    OSStatus s = SecItemCopyMatching((__bridge CFDictionaryRef)q, &found);
    NSDictionary *has = CFBridgingRelease(found);
    *guarded = [has[(id)kSecAttrDescription] isEqual:@"guarded"];
#if TARGET_OS_IOS
    if ([has[(id)kSecAttrAccessible] isEqual:(id)kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly]) *guarded = true;
#endif
    return s;
}

int32_t zsec_get(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *out, size_t cap, uint64_t *len, uint8_t *why, size_t why_cap) {
    if (lost()) return ZSEC_UNAVAILABLE;
    @autoreleasepool {
        NSDictionary *e = entry(app, app_len, name, name_len);
        if (!e) return answer(errSecParam, why, why_cap);
        bool guarded = false;
        OSStatus s = about(e, &guarded);
        if (guarded) return ZSEC_DENIED;
        if (s) return answer(s, why, why_cap);
        NSMutableDictionary *q = query(e);
        q[(id)kSecReturnData] = @YES;
        CFTypeRef found = NULL;
        s = SecItemCopyMatching((__bridge CFDictionaryRef)q, &found);
        NSData *data = CFBridgingRelease(found);
        if (s) return answer(s, why, why_cap);
        if (data.length > cap) return ZSEC_TOO_LARGE;
        [data getBytes:out length:data.length];
        *len = data.length;
        return ZSEC_OK;
    }
}

int32_t zsec_set(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, const uint8_t *label, size_t label_len, const uint8_t *value, size_t value_len,
                 uint8_t *why, size_t why_cap) {
    if (lost()) return ZSEC_UNAVAILABLE;
    @autoreleasepool {
        NSDictionary *e = entry(app, app_len, name, name_len);
        if (!e) return answer(errSecParam, why, why_cap);
        bool guarded = false;
        OSStatus s = about(e, &guarded);
        if (guarded) return ZSEC_DENIED;
        if (s && s != errSecItemNotFound) return answer(s, why, why_cap);
        // The bytes stay where they are and are wiped there.
        NSMutableDictionary *with = [@{ (id)kSecValueData : value_len ? [NSData dataWithBytesNoCopy:(void *)(uintptr_t)value length:value_len freeWhenDone:NO] : [NSData data] } mutableCopy];
        NSString *shown = text(label, label_len);
        if (shown.length) with[(id)kSecAttrLabel] = shown;
        if (s == errSecItemNotFound) {
            NSMutableDictionary *add = [e mutableCopy];
            [add addEntriesFromDictionary:with];
#if TARGET_OS_IOS
            // As `HostAsk.SecretSet`: work in the background can read it, and it does not go to another phone.
            add[(id)kSecAttrAccessible] = (id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
#else
            add[(id)kSecAttrAccessible] = (id)kSecAttrAccessibleWhenUnlocked;
#endif
            put_in(add);
            s = SecItemAdd((__bridge CFDictionaryRef)add, NULL);
            // Somebody else was faster.
            if (s != errSecDuplicateItem) return answer(s, why, why_cap);
        }
        return answer(SecItemUpdate((__bridge CFDictionaryRef)query(e), (__bridge CFDictionaryRef)with), why, why_cap);
    }
}

int32_t zsec_delete(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *why, size_t why_cap) {
    if (lost()) return ZSEC_UNAVAILABLE;
    @autoreleasepool {
        NSDictionary *e = entry(app, app_len, name, name_len);
        if (!e) return answer(errSecParam, why, why_cap);
        bool guarded = false;
        OSStatus s = about(e, &guarded);
        if (guarded) return ZSEC_DENIED;
        if (!s) s = SecItemDelete((__bridge CFDictionaryRef)query(e));
        return answer(s, why, why_cap);
    }
}

int32_t zsec_available(void) { return 1; }

int32_t zsec_on_window_thread(void) {
    if (!ZSEC_DEBUG || !pthread_main_np()) return 0;
#if !TARGET_OS_IOS
    // A program without windows has no `NSApp`, and nobody waits for its main thread.
    void **app = dlsym(RTLD_DEFAULT, "NSApp");
    if (!app || !*app) return 0;
#endif
    fputs(ZSEC_WINDOW_THREAD, stderr);
    return 1;
}
