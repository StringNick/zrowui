// See services.h (URL opening). Objective-C with ARC. The scheme check runs on any thread; opening is main thread only.
#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os_internal.h"
#include "services_internal.h"

#define MAX_URL_BYTES 8192
#define MAX_SCHEMES 32

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static NSSet<NSString *> *extra_schemes;  // guarded by lock; replaced wholesale, never mutated
static void (*recorder)(void *, zs_span);
static void *recorder_user;

static bool scheme_char(uint8_t c, bool first) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    return !first && ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.');
}

// The scheme of `url` (lower case) or nil when the text has none or is not a plain, bounded URL string.
static NSString *scheme_of(zs_span url) {
    if (!url.ptr || url.len == 0 || url.len > MAX_URL_BYTES) return nil;
    const uint8_t *b = url.ptr;
    for (uint32_t i = 0; i < url.len; i++)
        if (b[i] <= 0x20 || b[i] == 0x7f) return nil;  // controls and spaces (NSURL would quietly encode them)
    uint32_t n = 0;
    while (n < url.len && b[n] != ':') {
        if (!scheme_char(b[n], n == 0)) return nil;
        n++;
    }
    if (n == 0 || n == url.len) return nil;
    return [[[NSString alloc] initWithBytes:b length:n encoding:NSASCIIStringEncoding] lowercaseString];
}

static bool valid_scheme_name(NSString *s) {
    if (s.length == 0 || s.length > 32) return false;
    for (NSUInteger i = 0; i < s.length; i++) {
        unichar c = [s characterAtIndex:i];
        if (c > 'z' || !scheme_char((uint8_t)c, i == 0) || (c >= 'A' && c <= 'Z')) return false;
    }
    return true;
}

int zs_url_set_schemes(const zs_span *schemes, uint32_t count) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (count > MAX_SCHEMES || (count && !schemes)) return ZS_INVALID;
    NSMutableSet<NSString *> *set = [NSMutableSet set];
    for (uint32_t i = 0; i < count; i++) {
        NSString *s = zs_string(schemes[i]);
        if (!s || !valid_scheme_name(s) || [s isEqualToString:@"file"] || [s isEqualToString:@"javascript"]) return ZS_INVALID;
        [set addObject:s];
    }
    pthread_mutex_lock(&lock);
    extra_schemes = set;
    pthread_mutex_unlock(&lock);
    return ZS_OK;
}

// Any thread: Foundation objects made here are autoreleased, and a background thread has no pool of its own.
int zs_url_check(zs_span url) {
    @autoreleasepool {
        NSString *scheme = scheme_of(url);
        if (!scheme) return ZS_INVALID;
        NSString *text = [[NSString alloc] initWithBytes:url.ptr length:url.len encoding:NSUTF8StringEncoding];
        NSURL *parsed = text ? [NSURL URLWithString:text] : nil;
        if (!parsed || ![parsed.scheme.lowercaseString isEqualToString:scheme]) return ZS_INVALID;
        if ([scheme isEqualToString:@"file"] || [scheme isEqualToString:@"javascript"]) return ZS_DISALLOWED;
        if ([scheme isEqualToString:@"http"] || [scheme isEqualToString:@"https"] || [scheme isEqualToString:@"mailto"]) return ZS_OK;
        pthread_mutex_lock(&lock);
        NSSet<NSString *> *extra = extra_schemes;
        pthread_mutex_unlock(&lock);
        return [extra containsObject:scheme] ? ZS_OK : ZS_DISALLOWED;
    }
}

void zs_url_test_recorder(void (*record)(void *, zs_span), void *user) {
    if (!zs_is_main()) return;
    recorder = record;
    recorder_user = user;
}

// Delivers a URL completion on the main thread unless the services were stopped (generation changed) since the start.
static void deliver_url(uint64_t gen, uint64_t token, int32_t status) {
    zs_perform_main(^{
        const zs_completions *sink = zs_sink();
        if (sink && zs_generation() == gen) sink->url(sink->user, token, status);
    });
}

static void open_nsurl_async(NSURL *url, NSURL *appURL, void (^done)(int32_t zos_rc)) {
    NSWorkspaceOpenConfiguration *config = [NSWorkspaceOpenConfiguration configuration];
    if (appURL) {
        [[NSWorkspace sharedWorkspace] openURLs:@[ url ]
                           withApplicationAtURL:appURL
                                  configuration:config
                              completionHandler:^(NSRunningApplication *app, NSError *error) {
                                  (void)app;
                                  done(error ? ZOS_FAILED : ZOS_OK);
                              }];
    } else {
        [[NSWorkspace sharedWorkspace] openURL:url
                                 configuration:config
                             completionHandler:^(NSRunningApplication *app, NSError *error) {
                                 (void)app;
                                 done(error ? ZOS_FAILED : ZOS_OK);
                             }];
    }
}

static void reveal_nsurl(NSURL *url) {
    [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ url ]];
}

int zs_url_open(zs_span url, uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    const uint64_t gen = zs_generation();
    if (!gen) return ZS_UNAVAILABLE;
    int rc = zs_url_check(url);
    if (rc != ZS_OK) return rc;
    NSString *text = [[NSString alloc] initWithBytes:url.ptr length:url.len encoding:NSUTF8StringEncoding];
    NSURL *parsed = [NSURL URLWithString:text];
    if (recorder) {
        recorder(recorder_user, url);
        deliver_url(gen, token, ZS_OK);
        return ZS_OK;
    }
    open_nsurl_async(parsed, nil, ^(int32_t status) {
        deliver_url(gen, token, status == ZOS_OK ? ZS_OK : ZS_FAILED);  // any queue: hop to main
    });
    return ZS_OK;
}

int zs_url_reveal(zs_span path) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!zs_generation()) return ZS_UNAVAILABLE;
    @autoreleasepool {
        NSString *text = zs_string(path);
        if (!text || ![text isAbsolutePath]) return ZS_INVALID;
        NSURL *url = [NSURL fileURLWithPath:text];
        if (!url) return ZS_INVALID;
        if (recorder) {
            recorder(recorder_user, path);
            return ZS_OK;
        }
        reveal_nsurl(url);
        return ZS_OK;
    }
}

static int32_t map_errno(int err) {
    switch (err) {
    case 0: return ZOS_OK;
    case ENOENT:
    case ENOTDIR:
        return ZOS_NOT_FOUND;
    case EEXIST:
    case ENOTEMPTY:
        return ZOS_EXISTS;
    case EACCES:
    case EPERM:
    case EROFS:
        return ZOS_DENIED;
    case ENOMEM:
        return ZOS_NO_MEMORY;
    case EXDEV:
        return ZOS_FAILED;
    default:
        return ZOS_FAILED;
    }
}

static int32_t map_cocoa_file_error(NSError *err) {
    if (!err) return ZOS_FAILED;
    if ([err.domain isEqualToString:NSPOSIXErrorDomain]) {
        return map_errno((int)err.code);
    }
    if ([err.domain isEqualToString:NSCocoaErrorDomain]) {
        switch (err.code) {
        case NSFileNoSuchFileError:
        case NSFileReadNoSuchFileError:
            return ZOS_NOT_FOUND;
        case NSFileWriteFileExistsError:
            return ZOS_EXISTS;
        case NSFileWriteNoPermissionError:
        case NSFileReadNoPermissionError:
        case NSFileWriteVolumeReadOnlyError:
            return ZOS_DENIED;
        case NSFeatureUnsupportedError:
            return ZOS_UNAVAILABLE;
        default:
            break;
        }
    }
    NSError *underlying = err.userInfo[NSUnderlyingErrorKey];
    if ([underlying isKindOfClass:NSError.class]) {
        return map_cocoa_file_error(underlying);
    }
    return ZOS_FAILED;
}

static NSString *make_cpath_str(const uint8_t *ptr, uint32_t len, uint32_t max_len) {
    if (!ptr || len == 0 || len > max_len) return nil;
    return [[NSString alloc] initWithBytes:ptr length:len encoding:NSUTF8StringEncoding];
}

int32_t zos_trash_move_one(
    const uint8_t *path, uint32_t path_len,
    uint8_t **out_path, uint32_t *out_path_len) {
    if (!out_path || !out_path_len) return ZOS_INVALID_ARG;
    *out_path = NULL;
    *out_path_len = 0;

    @autoreleasepool {
        NSString *text = make_cpath_str(path, path_len, 4096u);
        if (!text || ![text isAbsolutePath]) return ZOS_INVALID_ARG;
        NSURL *srcURL = [NSURL fileURLWithPath:text];
        if (!srcURL) return ZOS_INVALID_ARG;

        NSFileManager *fm = [[NSFileManager alloc] init];
        NSURL *resultingURL = nil;
        NSError *err = nil;
        BOOL ok = [fm trashItemAtURL:srcURL resultingItemURL:&resultingURL error:&err];
        if (!ok) {
            return map_cocoa_file_error(err);
        }
        NSString *resPath = resultingURL.path;
        if (resPath.length > 0) {
            const char *utf8 = resPath.UTF8String;
            if (!utf8) return ZOS_FAILED;
            size_t len = strlen(utf8);
            if (len > 4096u) return ZOS_LIMIT;
            uint8_t *copy = (uint8_t *)malloc(len);
            if (!copy) return ZOS_NO_MEMORY;
            memcpy(copy, utf8, len);
            *out_path = copy;
            *out_path_len = (uint32_t)len;
        }
        return ZOS_OK;
    }
}

int32_t zos_file_rename_exclusive(
    const uint8_t *from, uint32_t from_len,
    const uint8_t *to, uint32_t to_len) {
    if (!from || !to || from_len == 0 || to_len == 0 || from_len > 4096u || to_len > 4096u) {
        return ZOS_INVALID_ARG;
    }
    char from_z[4097];
    char to_z[4097];
    memcpy(from_z, from, from_len);
    from_z[from_len] = '\0';
    memcpy(to_z, to, to_len);
    to_z[to_len] = '\0';
    if (strlen(from_z) != from_len || strlen(to_z) != to_len || from_z[0] != '/' || to_z[0] != '/') {
        return ZOS_INVALID_ARG;
    }
    if (renamex_np(from_z, to_z, RENAME_EXCL) == 0) {
        return ZOS_OK;
    }
    return map_errno(errno);
}

int32_t zos_file_open(
    const uint8_t *target, uint32_t target_len,
    bool is_path,
    const uint8_t *with_app, uint32_t with_len) {
    @autoreleasepool {
        NSURL *url = nil;
        if (is_path) {
            NSString *pathStr = make_cpath_str(target, target_len, 4096u);
            if (!pathStr || ![pathStr isAbsolutePath]) return ZOS_INVALID_ARG;
            if (![[NSFileManager defaultManager] fileExistsAtPath:pathStr]) return ZOS_NOT_FOUND;
            url = [NSURL fileURLWithPath:pathStr];
        } else {
            zs_span span = { .ptr = target, .len = target_len };
            if (zs_url_check(span) != ZS_OK) return ZOS_INVALID_ARG;
            NSString *text = [[NSString alloc] initWithBytes:target length:target_len encoding:NSUTF8StringEncoding];
            url = text ? [NSURL URLWithString:text] : nil;
        }
        if (!url) return ZOS_INVALID_ARG;

        NSURL *appURL = nil;
        if (with_len > 0) {
            NSString *withStr = make_cpath_str(with_app, with_len, 1024u);
            if (!withStr) return ZOS_INVALID_ARG;
            if ([withStr isAbsolutePath]) {
                if (![[NSFileManager defaultManager] fileExistsAtPath:withStr]) return ZOS_NOT_FOUND;
                appURL = [NSURL fileURLWithPath:withStr];
            } else {
                appURL = [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:withStr];
                if (!appURL) return ZOS_NOT_FOUND;
            }
        }

        if (zs_is_main() && recorder) {
            zs_span span = { .ptr = target, .len = target_len };
            recorder(recorder_user, span);
            return ZOS_OK;
        }

        // Launch asynchronously so opening an external file/URL never blocks or deadlocks the UI main thread.
        open_nsurl_async(url, appURL, ^(int32_t status) {
            (void)status;
        });
        return ZOS_OK;
    }
}

static uint32_t test_noop_record_count;
static void test_noop_recorder(void *user, zs_span s) {
    (void)user; (void)s;
    test_noop_record_count++;
}

ZS_API void zmb_url_test_record_enable(int32_t on) {
    if (!zs_is_main()) return;
    if (on) {
        test_noop_record_count = 0;
        zs_url_test_recorder(test_noop_recorder, NULL);
    } else {
        zs_url_test_recorder(NULL, NULL);
    }
}

ZS_API uint32_t zmb_url_test_record_count(void) {
    return zs_is_main() ? test_noop_record_count : 0u;
}

int32_t zos_file_reveal(const uint8_t *path, uint32_t path_len) {
    @autoreleasepool {
        NSString *text = make_cpath_str(path, path_len, 4096u);
        if (!text || ![text isAbsolutePath]) return ZOS_INVALID_ARG;
        if (![[NSFileManager defaultManager] attributesOfItemAtPath:text error:nil]) return ZOS_NOT_FOUND;
        NSURL *url = [NSURL fileURLWithPath:text];
        if (!url) return ZOS_INVALID_ARG;
        reveal_nsurl(url);
        return ZOS_OK;
    }
}
