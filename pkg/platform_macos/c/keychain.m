// Contextless macOS Keychain implementation using Security.framework (`SecItem*`), without spawning `/usr/bin/security`.
// Thread-safe; safe to call from any thread or Worker. Compiled with ARC.
#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>
#import <Security/Security.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "os_internal.h"

static void wipe_bytes(void *ptr, size_t len) {
    if (!ptr || len == 0) return;
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len--) *p++ = 0;
}

void zos_secure_free(void *ptr, size_t len) {
    if (!ptr) return;
    wipe_bytes(ptr, len);
    free(ptr);
}

void zos_free_string_list(char **items, uint32_t count) {
    if (!items) return;
    for (uint32_t i = 0; i < count; i++) free(items[i]);
    free(items);
}

static int32_t map_sec_status(OSStatus st) {
    switch (st) {
    case errSecSuccess: return ZOS_OK;
    case errSecItemNotFound: return ZOS_NOT_FOUND;
    case errSecDuplicateItem: return ZOS_EXISTS;
    case errSecInteractionNotAllowed:
    case errSecAuthFailed:
    case errSecUserCanceled:
        return ZOS_DENIED;
    case errSecNoSuchKeychain:
    case errSecNotAvailable:
        return ZOS_UNAVAILABLE;
    case errSecParam:
        return ZOS_INVALID_ARG;
    default:
        return ZOS_FAILED;
    }
}

static NSString *make_utf8_string(const uint8_t *ptr, uint32_t len) {
    if (len == 0) return @"";
    if (!ptr) return nil;
    return [[NSString alloc] initWithBytes:ptr length:len encoding:NSUTF8StringEncoding];
}

static CFTypeRef accessible_attr(uint32_t accessible) {
    switch (accessible) {
    case ZOS_ACCESSIBLE_AFTER_FIRST_UNLOCK:
        return kSecAttrAccessibleAfterFirstUnlock;
    case ZOS_ACCESSIBLE_WHEN_UNLOCKED:
    case ZOS_ACCESSIBLE_DEFAULT:
    default:
        return kSecAttrAccessibleWhenUnlocked;
    }
}

#ifdef ZR_TEST_HOOKS
static pthread_mutex_t g_test_kc_mutex = PTHREAD_MUTEX_INITIALIZER;
static SecKeychainRef g_test_kc = NULL;
static const char kTestKeychainPassword[] = "zrowui-test-keychain-passphrase";

static SecKeychainRef retain_test_keychain(void) {
    pthread_mutex_lock(&g_test_kc_mutex);
    SecKeychainRef ref = g_test_kc;
    if (ref) CFRetain(ref);
    pthread_mutex_unlock(&g_test_kc_mutex);
    return ref;
}

static void release_test_keychain(SecKeychainRef ref) {
    if (ref) CFRelease(ref);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
int32_t zos_test_set_keychain(const uint8_t *path, uint32_t len) {
    pthread_mutex_lock(&g_test_kc_mutex);
    if (g_test_kc) {
        CFRelease(g_test_kc);
        g_test_kc = NULL;
    }
    if (len == 0) {
        pthread_mutex_unlock(&g_test_kc_mutex);
        return ZOS_OK;
    }
    if (!path || len >= 1024) {
        pthread_mutex_unlock(&g_test_kc_mutex);
        return ZOS_INVALID_ARG;
    }
    char cpath[1024];
    memcpy(cpath, path, len);
    cpath[len] = '\0';
    if (strlen(cpath) != len) {
        pthread_mutex_unlock(&g_test_kc_mutex);
        return ZOS_INVALID_ARG;
    }
    SecKeychainRef kc = NULL;
    OSStatus st;
    if (access(cpath, F_OK) == 0) {
        st = SecKeychainOpen(cpath, &kc);
        if (st == errSecSuccess && kc != NULL) {
            st = SecKeychainUnlock(kc, (UInt32)strlen(kTestKeychainPassword), kTestKeychainPassword, TRUE);
        }
    } else {
        st = SecKeychainCreate(cpath, (UInt32)strlen(kTestKeychainPassword), kTestKeychainPassword, FALSE, NULL, &kc);
        if (st == errSecSuccess && kc != NULL) {
            st = SecKeychainUnlock(kc, (UInt32)strlen(kTestKeychainPassword), kTestKeychainPassword, TRUE);
        }
    }
    if (st != errSecSuccess || kc == NULL) {
        if (kc) CFRelease(kc);
        pthread_mutex_unlock(&g_test_kc_mutex);
        return map_sec_status(st);
    }
    g_test_kc = kc;
    pthread_mutex_unlock(&g_test_kc_mutex);
    return ZOS_OK;
}

int32_t zos_test_keychain_lock(uint32_t locked) {
    SecKeychainRef kc = retain_test_keychain();
    if (!kc) return ZOS_INVALID_ARG;
    OSStatus st = locked
        ? SecKeychainLock(kc)
        : SecKeychainUnlock(kc, (UInt32)strlen(kTestKeychainPassword), kTestKeychainPassword, TRUE);
    release_test_keychain(kc);
    return map_sec_status(st);
}

int32_t zos_test_add_foreign_item(
    const uint8_t *service, uint32_t service_len,
    const uint8_t *account, uint32_t account_len,
    const uint8_t *secret, uint32_t secret_len) {
    SecKeychainRef kc = retain_test_keychain();
    if (!kc) return ZOS_INVALID_ARG;
    @autoreleasepool {
        NSString *svc = make_utf8_string(service, service_len);
        NSString *acct = make_utf8_string(account, account_len);
        if (!svc || !acct) {
            release_test_keychain(kc);
            return ZOS_INVALID_ARG;
        }
        SecTrustedApplicationRef foreignApp = NULL;
        OSStatus st = SecTrustedApplicationCreateFromPath("/usr/bin/true", &foreignApp);
        if (st != errSecSuccess || !foreignApp) {
            release_test_keychain(kc);
            return ZOS_FAILED;
        }
        CFArrayRef trustedList = CFArrayCreate(NULL, (const void **)&foreignApp, 1, &kCFTypeArrayCallBacks);
        CFRelease(foreignApp);
        if (!trustedList) {
            release_test_keychain(kc);
            return ZOS_NO_MEMORY;
        }
        SecAccessRef accessRef = NULL;
        st = SecAccessCreate(CFSTR("Foreign Item"), trustedList, &accessRef);
        CFRelease(trustedList);
        if (st != errSecSuccess || !accessRef) {
            release_test_keychain(kc);
            return map_sec_status(st);
        }
        NSData *valData = secret_len > 0 ? [NSData dataWithBytes:secret length:secret_len] : [NSData data];
        NSDictionary *attrs = @{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
            (__bridge id)kSecValueData: valData,
            (__bridge id)kSecUseKeychain: (__bridge id)kc,
            (__bridge id)kSecAttrAccess: (__bridge id)accessRef,
        };
        CFRelease(accessRef);
        st = SecItemAdd((__bridge CFDictionaryRef)attrs, NULL);
        release_test_keychain(kc);
        return map_sec_status(st);
    }
}

static void apply_search_keychain(NSMutableDictionary *dict, SecKeychainRef kc) {
    if (kc) {
        dict[(__bridge id)kSecMatchSearchList] = @[ (__bridge id)kc ];
    }
}

static void apply_add_keychain(NSMutableDictionary *dict, SecKeychainRef kc) {
    if (kc) {
        dict[(__bridge id)kSecUseKeychain] = (__bridge id)kc;
    }
}

static OSStatus run_no_interaction(SecKeychainRef kc, OSStatus (^block)(void)) {
    if (!kc) return block();
    Boolean prev = TRUE;
    OSStatus get_st = SecKeychainGetUserInteractionAllowed(&prev);
    (void)SecKeychainSetUserInteractionAllowed(FALSE);
    OSStatus st = block();
    if (get_st == errSecSuccess) {
        (void)SecKeychainSetUserInteractionAllowed(prev);
    } else {
        (void)SecKeychainSetUserInteractionAllowed(TRUE);
    }
    return st;
}
#pragma clang diagnostic pop
#else
static SecKeychainRef retain_test_keychain(void) { return NULL; }
static void release_test_keychain(SecKeychainRef ref) { (void)ref; }
static void apply_search_keychain(NSMutableDictionary *dict, SecKeychainRef kc) { (void)dict; (void)kc; }
static void apply_add_keychain(NSMutableDictionary *dict, SecKeychainRef kc) { (void)dict; (void)kc; }
static OSStatus run_no_interaction(SecKeychainRef kc, OSStatus (^block)(void)) { (void)kc; return block(); }
#endif

static void apply_non_interactive_ui(NSMutableDictionary *dict) {
    // Headless Workers must receive errSecInteractionNotAllowed instead of blocking on a system password prompt.
    static Class la_ctx_cls;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (dlopen("/System/Library/Frameworks/LocalAuthentication.framework/LocalAuthentication", RTLD_LAZY | RTLD_LOCAL))
            la_ctx_cls = NSClassFromString(@"LAContext");
    });
    if (!la_ctx_cls) return;
    LAContext *lac = [[la_ctx_cls alloc] init];
    lac.interactionNotAllowed = YES;
    dict[(__bridge id)kSecUseAuthenticationContext] = lac;
}

int32_t zos_keychain_get(
    const uint8_t *service, uint32_t service_len,
    const uint8_t *account, uint32_t account_len,
    uint8_t **out_ptr, uint32_t *out_len) {
    if (!out_ptr || !out_len) return ZOS_INVALID_ARG;
    *out_ptr = NULL;
    *out_len = 0;

    SecKeychainRef kc = retain_test_keychain();
    @autoreleasepool {
        NSString *svc = make_utf8_string(service, service_len);
        NSString *acct = make_utf8_string(account, account_len);
        if (!svc || !acct) {
            release_test_keychain(kc);
            return ZOS_INVALID_ARG;
        }
        NSMutableDictionary *query = [NSMutableDictionary dictionaryWithDictionary:@{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
            (__bridge id)kSecMatchLimit: (__bridge id)kSecMatchLimitOne,
            (__bridge id)kSecReturnData: @YES,
        }];
        apply_search_keychain(query, kc);
        apply_non_interactive_ui(query);

        __block CFTypeRef result = NULL;
        OSStatus st = run_no_interaction(kc, ^{
            return SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
        });
        release_test_keychain(kc);

        if (st != errSecSuccess) {
            if (result) CFRelease(result);
            return map_sec_status(st);
        }
        NSData *data = (__bridge_transfer NSData *)result;
        if (![data isKindOfClass:NSData.class]) return ZOS_FAILED;
        if (data.length > 65536u) return ZOS_LIMIT;
        uint32_t len = (uint32_t)data.length;
        if (len > 0) {
            uint8_t *copy = (uint8_t *)malloc(len);
            if (!copy) return ZOS_NO_MEMORY;
            [data getBytes:copy length:len];
            *out_ptr = copy;
        }
        *out_len = len;
        return ZOS_OK;
    }
}

int32_t zos_keychain_set(
    const uint8_t *service, uint32_t service_len,
    const uint8_t *account, uint32_t account_len,
    const uint8_t *label, uint32_t label_len,
    const uint8_t *secret, uint32_t secret_len,
    uint32_t accessible) {
    if (secret_len > 65536u) return ZOS_TOO_LARGE;

    SecKeychainRef kc = retain_test_keychain();
    @autoreleasepool {
        NSString *svc = make_utf8_string(service, service_len);
        NSString *acct = make_utf8_string(account, account_len);
        NSString *lbl = label_len > 0 ? make_utf8_string(label, label_len) : nil;
        if (!svc || !acct || (label_len > 0 && !lbl)) {
            release_test_keychain(kc);
            return ZOS_INVALID_ARG;
        }
        NSData *valData = secret_len > 0 ? [NSData dataWithBytes:secret length:secret_len] : [NSData data];

        NSMutableDictionary *query = [NSMutableDictionary dictionaryWithDictionary:@{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
        }];
        apply_search_keychain(query, kc);
        apply_non_interactive_ui(query);

        NSMutableDictionary *updateAttrs = [NSMutableDictionary dictionaryWithDictionary:@{
            (__bridge id)kSecValueData: valData,
        }];
        if (lbl) updateAttrs[(__bridge id)kSecAttrLabel] = lbl;

        OSStatus st = run_no_interaction(kc, ^{
            return SecItemUpdate((__bridge CFDictionaryRef)query, (__bridge CFDictionaryRef)updateAttrs);
        });
        if (st == errSecItemNotFound) {
            NSMutableDictionary *addAttrs = [NSMutableDictionary dictionaryWithDictionary:@{
                (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
                (__bridge id)kSecAttrService: svc,
                (__bridge id)kSecAttrAccount: acct,
                (__bridge id)kSecValueData: valData,
                (__bridge id)kSecAttrAccessible: (__bridge id)accessible_attr(accessible),
            }];
            if (lbl) addAttrs[(__bridge id)kSecAttrLabel] = lbl;
            apply_add_keychain(addAttrs, kc);

            st = run_no_interaction(kc, ^{
                return SecItemAdd((__bridge CFDictionaryRef)addAttrs, NULL);
            });
            if (st == errSecDuplicateItem) {
                st = run_no_interaction(kc, ^{
                    return SecItemUpdate((__bridge CFDictionaryRef)query, (__bridge CFDictionaryRef)updateAttrs);
                });
            }
        }
        release_test_keychain(kc);
        return map_sec_status(st);
    }
}

int32_t zos_keychain_delete(
    const uint8_t *service, uint32_t service_len,
    const uint8_t *account, uint32_t account_len) {
    SecKeychainRef kc = retain_test_keychain();
    @autoreleasepool {
        NSString *svc = make_utf8_string(service, service_len);
        NSString *acct = make_utf8_string(account, account_len);
        if (!svc || !acct) {
            release_test_keychain(kc);
            return ZOS_INVALID_ARG;
        }
        NSMutableDictionary *query = [NSMutableDictionary dictionaryWithDictionary:@{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
        }];
        apply_search_keychain(query, kc);
        apply_non_interactive_ui(query);

        OSStatus st = run_no_interaction(kc, ^{
            return SecItemDelete((__bridge CFDictionaryRef)query);
        });
        release_test_keychain(kc);
        return map_sec_status(st);
    }
}

int32_t zos_keychain_list(
    const uint8_t *service, uint32_t service_len,
    char ***out_items, uint32_t *out_count) {
    if (!out_items || !out_count) return ZOS_INVALID_ARG;
    *out_items = NULL;
    *out_count = 0;

    SecKeychainRef kc = retain_test_keychain();
    @autoreleasepool {
        NSString *svc = make_utf8_string(service, service_len);
        if (!svc) {
            release_test_keychain(kc);
            return ZOS_INVALID_ARG;
        }
        NSMutableDictionary *query = [NSMutableDictionary dictionaryWithDictionary:@{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecMatchLimit: (__bridge id)kSecMatchLimitAll,
            (__bridge id)kSecReturnAttributes: @YES,
        }];
        apply_search_keychain(query, kc);
        apply_non_interactive_ui(query);

        __block CFTypeRef result = NULL;
        OSStatus st = run_no_interaction(kc, ^{
            return SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
        });
        release_test_keychain(kc);

        if (st == errSecItemNotFound) {
            if (result) CFRelease(result);
            return ZOS_OK;
        }
        if (st != errSecSuccess) {
            if (result) CFRelease(result);
            return map_sec_status(st);
        }
        NSArray *rows = (__bridge_transfer NSArray *)result;
        if (![rows isKindOfClass:NSArray.class]) return ZOS_FAILED;

        NSMutableSet<NSString *> *unique = [NSMutableSet setWithCapacity:rows.count];
        for (id row in rows) {
            if (![row isKindOfClass:NSDictionary.class]) continue;
            id acct = row[(__bridge id)kSecAttrAccount];
            if ([acct isKindOfClass:NSString.class] && [(NSString *)acct length] > 0) {
                [unique addObject:(NSString *)acct];
            }
        }
        if (unique.count == 0) return ZOS_OK;

        NSArray<NSString *> *sorted = [[unique allObjects] sortedArrayUsingSelector:@selector(compare:)];
        uint32_t n = (uint32_t)sorted.count;
        char **list = (char **)calloc(n, sizeof(char *));
        if (!list) return ZOS_NO_MEMORY;
        for (uint32_t i = 0; i < n; i++) {
            const char *utf8 = sorted[i].UTF8String;
            if (!utf8) {
                zos_free_string_list(list, i);
                return ZOS_FAILED;
            }
            list[i] = strdup(utf8);
            if (!list[i]) {
                zos_free_string_list(list, i);
                return ZOS_NO_MEMORY;
            }
        }
        *out_items = list;
        *out_count = n;
        return ZOS_OK;
    }
}
