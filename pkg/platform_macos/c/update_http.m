#import <Foundation/Foundation.h>
#import "update_http.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define ZR_HTTP_QUEUE (256u * 1024u)
#define ZR_HTTP_CHUNK (64u * 1024u)
#define ZR_HTTP_MAX_SIZE (20ull * 1024ull * 1024ull * 1024ull)
#define ZR_HTTP_VALIDATOR_MAX 256u

/* Delegate callbacks and ARC releases may outlive terminal destroy. Pin the
 * exact image before any session is created; a Worker-local reference cannot
 * protect it after that Worker exits. Never close a successful pin. */
static pthread_once_t imageOnce = PTHREAD_ONCE_INIT;
static void *pinnedImage;
#ifdef ZR_HTTP_TESTING
static BOOL forcePinFailure;
static BOOL suppressNetwork;
static __weak id testSource;
#endif
static void pinImageOnce(void) {
    Dl_info own = {0};
    if (!dladdr((const void *)&zr_http_start, &own) || !own.dli_fname || !own.dli_fbase) return;
    const struct mach_header *mh = (const struct mach_header *)own.dli_fbase;
    if ((mh->magic == MH_MAGIC_64 || mh->magic == MH_MAGIC) && mh->filetype == MH_EXECUTE) {
        // The main Mach-O executable is never unloaded.
        pinnedImage = own.dli_fbase;
        return;
    }
    void *handle = dlopen(own.dli_fname, RTLD_NOLOAD | RTLD_NOW | RTLD_NODELETE | RTLD_FIRST);
    if (!handle) return;
    uint32_t matches = 0;
    BOOL foundSelf = NO;
    const uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && strcmp(name, own.dli_fname) == 0) {
            matches++;
            if ((const void *)_dyld_get_image_header(i) == own.dli_fbase) foundSelf = YES;
        }
    }
    if (foundSelf && matches == 1) {
        pinnedImage = handle;
        return;
    }
    Dl_info pinned = {0};
    void *symbol = dlsym(handle, "zrowui_abi_hash");
    if (symbol && dladdr(symbol, &pinned) && pinned.dli_fbase == own.dli_fbase) {
        pinnedImage = handle;
        return;
    }
    dlclose(handle);
}
static BOOL pinImage(void) {
#ifdef ZR_HTTP_TESTING
    if (forcePinFailure) return NO;
    if (suppressNetwork) return YES;
#endif
    return pthread_once(&imageOnce, pinImageOnce) == 0 && pinnedImage != NULL;
}

typedef int (*ZRClock)(void *, struct timespec *);
static int systemClock(void *unused, struct timespec *out) {
    (void)unused;
    return clock_gettime(CLOCK_MONOTONIC, out);
}
static BOOL before(struct timespec a, struct timespec b) {
    return a.tv_sec < b.tv_sec || (a.tv_sec == b.tv_sec && a.tv_nsec < b.tv_nsec);
}
static BOOL validTime(struct timespec t) {
    return t.tv_sec >= 0 && t.tv_nsec >= 0 && t.tv_nsec < 1000000000L;
}
static BOOL addSeconds(struct timespec t, uint32_t seconds, struct timespec *out) {
    if (!validTime(t) || (uint64_t)t.tv_sec > (uint64_t)INT64_MAX - seconds) return NO;
    *out = (struct timespec){ .tv_sec = t.tv_sec + seconds, .tv_nsec = t.tv_nsec };
    return YES;
}
/* Both operands came from the same clock and the deadline is at most a day away. */
static struct timespec remaining(struct timespec now, struct timespec until) {
    struct timespec result = { .tv_sec = until.tv_sec - now.tv_sec, .tv_nsec = until.tv_nsec - now.tv_nsec };
    if (result.tv_nsec < 0) { result.tv_sec--; result.tv_nsec += 1000000000L; }
    return result;
}

@interface ZRHttpSource : NSObject <NSURLSessionDataDelegate, NSURLSessionTaskDelegate> {
@public
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    uint8_t queue[ZR_HTTP_QUEUE];
    size_t head, used;
    uint64_t expected, received;
    /* Resumed request: expected counts the bytes still wanted (totalSize - rangeOffset). */
    uint64_t rangeOffset, totalSize;
    NSString *requestValidator;
    uint8_t validatorBytes[ZR_HTTP_VALIDATOR_MAX];
    size_t validatorLength;
    BOOL bounded;
    int terminal;
    /* Why the transfer failed (ZR_HTTP_FAILURE_*, and the HTTP status for a response failure); the first reason wins. */
    int failReason;
    uint32_t failStatus;
    BOOL accepted, taskDone, invalidated, invalidationStarted, mutexReady, condReady;
    int wakeReadFd, wakeWriteFd;
    ZRClock clock;
    void *clockContext;
    struct timespec origin, deadline;
#ifdef ZR_HTTP_TESTING
    BOOL producerWaiting, forceTimeout, controlledWait;
    BOOL pauseInvalidation, invalidationPaused;
    unsigned waitCount;
    struct timespec lastWait;
#endif
    NSURLSession *session;
    NSURLSessionDataTask *task;
}
- (instancetype)initWithSize:(uint64_t)size deadline:(uint32_t)seconds;
- (BOOL)liveAt:(struct timespec *)now;
- (void)acceptBytes:(NSData *)data;
@end

/* Mutex held. Records the first reason a pending transfer failed. */
static void noteFailure(ZRHttpSource *owner, int reason, uint32_t status) {
    if (owner->failReason == ZR_HTTP_FAILURE_UNKNOWN) { owner->failReason = reason; owner->failStatus = status; }
}
/* NSURLSession errors by what the person can do about them: no connection at all, the server not answering in time, or not reachable. */
static int classifyError(NSError *error) {
    if (![error.domain isEqualToString:NSURLErrorDomain]) return ZR_HTTP_FAILURE_UNREACHABLE;
    switch (error.code) {
        case NSURLErrorNotConnectedToInternet:
        case NSURLErrorDataNotAllowed:
        case NSURLErrorInternationalRoamingOff:
        case NSURLErrorCallIsActive:
            return ZR_HTTP_FAILURE_OFFLINE;
        case NSURLErrorTimedOut:
            return ZR_HTTP_FAILURE_TIMEOUT;
        case NSURLErrorBadServerResponse:
        case NSURLErrorCannotParseResponse:
        case NSURLErrorZeroByteResource:
        case NSURLErrorCannotDecodeRawData:
        case NSURLErrorCannotDecodeContentData:
            return ZR_HTTP_FAILURE_RESPONSE;
        default:
            return ZR_HTTP_FAILURE_UNREACHABLE;
    }
}

/* A validator is sent back in If-Range, so it is printable ASCII on one line and never a weak ETag. */
static BOOL validatorText(NSString *value) {
    if (value.length == 0 || value.length > ZR_HTTP_VALIDATOR_MAX || [value hasPrefix:@"W/"]) return NO;
    for (NSUInteger i = 0; i < value.length; i++) {
        unichar ch = [value characterAtIndex:i];
        if (ch < 0x20 || ch > 0x7e) return NO;
    }
    return YES;
}
static NSDate *httpDate(NSString *text) {
    static NSDateFormatter *formatter;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        formatter = [[NSDateFormatter alloc] init];
        formatter.locale = [[NSLocale alloc] initWithLocaleIdentifier:@"en_US_POSIX"];
        formatter.timeZone = [NSTimeZone timeZoneForSecondsFromGMT:0];
        formatter.dateFormat = @"EEE, dd MMM yyyy HH:mm:ss 'GMT'";
    });
    @synchronized(formatter) { return text ? [formatter dateFromString:text] : nil; }
}
/* A strong ETag, or a Last-Modified that RFC 9110 section 13.1.5 allows as strong: at least one second before the
 * response Date (otherwise the object may still change within the same second). Anything else is no validator. */
static NSString *responseValidator(NSHTTPURLResponse *http) {
    NSString *etag = [http valueForHTTPHeaderField:@"ETag"];
    if (etag && validatorText(etag)) return etag;
    NSString *modified = [http valueForHTTPHeaderField:@"Last-Modified"];
    if (!modified || !validatorText(modified)) return nil;
    NSDate *changed = httpDate(modified), *served = httpDate([http valueForHTTPHeaderField:@"Date"]);
    return changed && served && [served timeIntervalSinceDate:changed] >= 1.0 ? modified : nil;
}

static BOOL zrSetNonBlockCloexec(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return NO;
    int fdFlags = fcntl(fd, F_GETFD, 0);
    if (fdFlags < 0 || fcntl(fd, F_SETFD, fdFlags | FD_CLOEXEC) < 0) return NO;
    return YES;
}
static void zrSignalWake(ZRHttpSource *owner) {
    int fd = owner->wakeWriteFd;
    if (fd >= 0) {
        uint8_t byte = 1;
        ssize_t ignored = write(fd, &byte, 1);
        (void)ignored;
    }
}
static void zrDrainWake(ZRHttpSource *owner) {
    int fd = owner->wakeReadFd;
    if (fd >= 0) {
        uint8_t buf[64];
        while (read(fd, buf, sizeof(buf)) > 0) {}
    }
}

@implementation ZRHttpSource
- (instancetype)initWithSize:(uint64_t)size deadline:(uint32_t)seconds {
    self = [super init];
    if (self) {
        wakeReadFd = -1;
        wakeWriteFd = -1;
        if (pthread_mutex_init(&mutex, NULL) != 0) return nil;
        mutexReady = YES;
        if (pthread_cond_init(&changed, NULL) != 0) {
            return nil;
        }
        condReady = YES;
        int fds[2] = { -1, -1 };
        if (pipe(fds) == 0) {
            if (zrSetNonBlockCloexec(fds[0]) && zrSetNonBlockCloexec(fds[1])) {
                wakeReadFd = fds[0];
                wakeWriteFd = fds[1];
            } else {
                close(fds[0]);
                close(fds[1]);
            }
        }
        clock = systemClock;
        if (clock(clockContext, &origin) != 0 || !addSeconds(origin, seconds, &deadline)) return nil;
        expected = size;
        terminal = ZR_HTTP_PENDING;
    }
    return self;
}
- (BOOL)liveAt:(struct timespec *)now {
    return clock(clockContext, now) == 0 && validTime(*now) && !before(*now, origin) && before(*now, deadline);
}
- (void)dealloc {
    if (wakeReadFd >= 0) close(wakeReadFd);
    if (wakeWriteFd >= 0) close(wakeWriteFd);
    if (condReady) pthread_cond_destroy(&changed);
    if (mutexReady) pthread_mutex_destroy(&mutex);
}
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response
    newRequest:(NSURLRequest *)request completionHandler:(void (^)(NSURLRequest *))completion {
    __attribute__((objc_precise_lifetime)) ZRHttpSource *keepAlive = self;
    (void)keepAlive;
    (void)s; (void)t; (void)response; (void)request;
    completion(nil);
}
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t
    didReceiveChallenge:(NSURLAuthenticationChallenge *)challenge
    completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))completion {
    __attribute__((objc_precise_lifetime)) ZRHttpSource *keepAlive = self;
    (void)keepAlive;
    (void)s; (void)t;
    if ([challenge.protectionSpace.authenticationMethod isEqualToString:NSURLAuthenticationMethodServerTrust])
        completion(NSURLSessionAuthChallengePerformDefaultHandling, nil);
    else completion(NSURLSessionAuthChallengeCancelAuthenticationChallenge, nil);
}
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t
    didReceiveResponse:(NSURLResponse *)response completionHandler:(void (^)(NSURLSessionResponseDisposition))completion {
    __attribute__((objc_precise_lifetime)) ZRHttpSource *keepAlive = self;
    (void)keepAlive;
    (void)s; (void)t;
    BOOL ok = [response isKindOfClass:NSHTTPURLResponse.class], restart = NO;
    uint32_t statusCode = 0;
    const BOOL ranged = rangeOffset > 0;
    if (!ok) restart = ranged;
    NSString *validator = nil;
    if (ok) {
        NSHTTPURLResponse *http = (NSHTTPURLResponse *)response;
        statusCode = http.statusCode > 0 ? (uint32_t)http.statusCode : 0;
        ok = http.statusCode == (ranged ? 206 : 200);
        /* Any answer to a ranged request other than the exact 206 (200 for a changed object or no range support, 416, 403,
         * 412, 501, 5xx, a redirect) is a restart, never a transient failure: replaying the same range would be refused
         * the same way for ever, while a restart discards the partial and downloads the artifact from zero. Only transport
         * errors stay FAILED. */
        if (ranged && http.statusCode != 206) restart = YES;
        for (id key in http.allHeaderFields) {
            if (![key isKindOfClass:NSString.class]) { ok = NO; restart = restart || ranged; break; }
            if ([(NSString *)key caseInsensitiveCompare:@"Content-Encoding"] == NSOrderedSame) {
                id value = http.allHeaderFields[key];
                if (![value isKindOfClass:NSString.class] ||
                    [(NSString *)value caseInsensitiveCompare:@"identity"] != NSOrderedSame) { ok = NO; restart = restart || ranged; }
            }
        }
        int64_t declared = response.expectedContentLength;
        if (declared >= 0 && (bounded ? (uint64_t)declared > expected : (uint64_t)declared != expected)) {
            ok = NO;
            restart = restart || (ranged && http.statusCode == 206);
        }
        validator = responseValidator(http);
        if (ok && ranged) {
            NSString *range = [NSString stringWithFormat:@"bytes %llu-%llu/%llu", rangeOffset, totalSize - 1, totalSize];
            if (![[http valueForHTTPHeaderField:@"Content-Range"] isEqualToString:range] ||
                !validator || ![validator isEqualToString:requestValidator]) { ok = NO; restart = YES; }
        }
    }
    pthread_mutex_lock(&mutex);
    struct timespec now;
    if (terminal == ZR_HTTP_PENDING && ![self liveAt:&now]) { terminal = ZR_HTTP_FAILED; noteFailure(self, ZR_HTTP_FAILURE_TIMEOUT, 0); }
    if (terminal != ZR_HTTP_PENDING || accepted) { ok = NO; restart = NO; }
    if (ok) {
        accepted = YES;
        NSData *bytes = [validator dataUsingEncoding:NSASCIIStringEncoding];
        if (bytes.length <= sizeof validatorBytes) { memcpy(validatorBytes, bytes.bytes, bytes.length); validatorLength = bytes.length; }
    }
    else if (terminal == ZR_HTTP_PENDING) {
        terminal = restart ? ZR_HTTP_RESTART : ZR_HTTP_FAILED;
        if (!restart) noteFailure(self, ZR_HTTP_FAILURE_RESPONSE, statusCode);
    }
    pthread_cond_broadcast(&changed);
    zrSignalWake(self);
    pthread_mutex_unlock(&mutex);
    completion(ok ? NSURLSessionResponseAllow : NSURLSessionResponseCancel);
}
- (void)acceptBytes:(NSData *)data {
    __attribute__((objc_precise_lifetime)) ZRHttpSource *keepAlive = self;
    (void)keepAlive;
    const size_t length = data.length;
    pthread_mutex_lock(&mutex);
    struct timespec now;
    if (terminal == ZR_HTTP_PENDING && ![self liveAt:&now]) { terminal = ZR_HTTP_FAILED; noteFailure(self, ZR_HTTP_FAILURE_TIMEOUT, 0); }
    if (terminal == ZR_HTTP_PENDING && (!accepted ||
        (uint64_t)length > expected - received)) {
        terminal = accepted && rangeOffset > 0 ? ZR_HTTP_RESTART : ZR_HTTP_FAILED;
        if (terminal == ZR_HTTP_FAILED) noteFailure(self, ZR_HTTP_FAILURE_RESPONSE, 0);
    }
    size_t offset = 0;
    while (terminal == ZR_HTTP_PENDING && offset < length) {
        struct timespec stallDeadline;
        if (used == ZR_HTTP_QUEUE && (![self liveAt:&now] || !addSeconds(now, 60, &stallDeadline))) {
            terminal = ZR_HTTP_FAILED;
            noteFailure(self, ZR_HTTP_FAILURE_TIMEOUT, 0);
        }
        while (terminal == ZR_HTTP_PENDING && used == ZR_HTTP_QUEUE) {
#ifdef ZR_HTTP_TESTING
            producerWaiting = YES;
            pthread_cond_broadcast(&changed);
#endif
            if (![self liveAt:&now] || !before(now, stallDeadline)) { terminal = ZR_HTTP_FAILED; noteFailure(self, ZR_HTTP_FAILURE_TIMEOUT, 0); break; }
            struct timespec waitUntil = before(stallDeadline, deadline) ? stallDeadline : deadline;
            struct timespec waitRemaining = remaining(now, waitUntil);
#ifdef ZR_HTTP_TESTING
            lastWait = waitRemaining;
            waitCount++;
            pthread_cond_broadcast(&changed);
            int waitResult = forceTimeout ? ETIMEDOUT : controlledWait ? pthread_cond_wait(&changed, &mutex) : pthread_cond_timedwait_relative_np(&changed, &mutex, &waitRemaining);
#else
            int waitResult = pthread_cond_timedwait_relative_np(&changed, &mutex, &waitRemaining);
#endif
#ifdef ZR_HTTP_TESTING
            producerWaiting = NO;
#endif
            if (waitResult != 0) {
                if (terminal == ZR_HTTP_PENDING) { terminal = ZR_HTTP_FAILED; noteFailure(self, ZR_HTTP_FAILURE_TIMEOUT, 0); }
                break;
            }
        }
        if (terminal != ZR_HTTP_PENDING) break;
        if (![self liveAt:&now]) { terminal = ZR_HTTP_FAILED; noteFailure(self, ZR_HTTP_FAILURE_TIMEOUT, 0); break; }
        size_t tail = (head + used) % ZR_HTTP_QUEUE;
        size_t amount = length - offset;
        if (amount > ZR_HTTP_QUEUE - used) amount = ZR_HTTP_QUEUE - used;
        if (amount > ZR_HTTP_QUEUE - tail) amount = ZR_HTTP_QUEUE - tail;
        memcpy(queue + tail, (const uint8_t *)data.bytes + offset, amount);
        used += amount;
        received += amount;
        offset += amount;
        pthread_cond_broadcast(&changed);
        zrSignalWake(self);
    }
    BOOL fail = terminal == ZR_HTTP_FAILED || terminal == ZR_HTTP_RESTART;
    pthread_mutex_unlock(&mutex);
    if (fail) [task cancel];
}
- (void)URLSession:(NSURLSession *)s dataTask:(NSURLSessionDataTask *)t didReceiveData:(NSData *)data {
    __attribute__((objc_precise_lifetime)) ZRHttpSource *keepAlive = self;
    (void)keepAlive;
    (void)s; (void)t;
    [self acceptBytes:data];
}
- (void)URLSession:(NSURLSession *)s task:(NSURLSessionTask *)t didCompleteWithError:(NSError *)error {
    __attribute__((objc_precise_lifetime)) ZRHttpSource *keepAlive = self;
    (void)keepAlive;
    (void)t;
    pthread_mutex_lock(&mutex);
    taskDone = YES;
    if (terminal == ZR_HTTP_PENDING) {
        struct timespec now;
        const BOOL live = [self liveAt:&now];
        terminal = !error && accepted && (bounded || received == expected) && live ? ZR_HTTP_EOF : ZR_HTTP_FAILED;
        if (terminal == ZR_HTTP_FAILED) {
            if (error) noteFailure(self, classifyError(error), 0);
            else noteFailure(self, live ? ZR_HTTP_FAILURE_RESPONSE : ZR_HTTP_FAILURE_TIMEOUT, 0);
        }
    }
    BOOL shouldInvalidate = !invalidationStarted;
    invalidationStarted = YES;
    pthread_cond_broadcast(&changed);
    zrSignalWake(self);
    pthread_mutex_unlock(&mutex);
    if (shouldInvalidate) [s finishTasksAndInvalidate];
}
- (void)URLSession:(NSURLSession *)s didBecomeInvalidWithError:(NSError *)error {
    __attribute__((objc_precise_lifetime)) ZRHttpSource *keepAlive = self;
    (void)keepAlive;
    (void)s;
    pthread_mutex_lock(&mutex);
    struct timespec now;
    if ((error || (terminal == ZR_HTTP_EOF && ![self liveAt:&now])) && terminal != ZR_HTTP_CANCELLED && terminal != ZR_HTTP_RESTART) {
        terminal = ZR_HTTP_FAILED;
        noteFailure(self, error ? classifyError(error) : ZR_HTTP_FAILURE_TIMEOUT, 0);
    }
    invalidated = YES;
    pthread_cond_broadcast(&changed);
    zrSignalWake(self);
#ifdef ZR_HTTP_TESTING
    if (pauseInvalidation) {
        invalidationPaused = YES;
        pthread_cond_broadcast(&changed);
        while (pauseInvalidation) pthread_cond_wait(&changed, &mutex);
    }
#endif
    pthread_mutex_unlock(&mutex);
}
@end

int zr_http_start(const uint8_t *bytes, size_t length, uint64_t size, uint32_t deadline, zr_http_source **out) {
    return zr_http_start_range(bytes, length, size, deadline, 0, NULL, 0, out);
}
int zr_http_start_range(const uint8_t *bytes, size_t length, uint64_t size, uint32_t deadline,
                        uint64_t offset, const uint8_t *validatorBytes, size_t validatorLength, zr_http_source **out) {
    BOOL bounded = (size & (1ull << 63)) != 0;
    size &= ~(1ull << 63);
    if (out) *out = NULL;
    if (!out || !bytes || length == 0 || length > 8192 || size > ZR_HTTP_MAX_SIZE || deadline == 0 || deadline > 86400)
        return ZR_HTTP_INVALID;
    NSString *validator = nil;
    if (offset != 0) {
        if (bounded || offset >= size || !validatorBytes || validatorLength == 0 || validatorLength > ZR_HTTP_VALIDATOR_MAX) return ZR_HTTP_INVALID;
        validator = [[NSString alloc] initWithBytes:validatorBytes length:validatorLength encoding:NSASCIIStringEncoding];
        if (!validator || !validatorText(validator)) return ZR_HTTP_INVALID;
    }
    @autoreleasepool {
        NSString *string = [[NSString alloc] initWithBytes:bytes length:length encoding:NSUTF8StringEncoding];
        NSURLComponents *parts = string ? [NSURLComponents componentsWithString:string] : nil;
        if (!parts || ![parts.scheme.lowercaseString isEqualToString:@"https"] || !parts.host.length ||
            parts.user != nil || parts.password != nil || parts.fragment != nil || !parts.URL)
            return ZR_HTTP_INVALID;
        if (!pinImage()) return ZR_HTTP_FAILED;
        ZRHttpSource *owner = [[ZRHttpSource alloc] initWithSize:size deadline:deadline];
        if (!owner) return ZR_HTTP_FAILED;
        owner->bounded = bounded;
        owner->totalSize = size;
        owner->rangeOffset = offset;
        owner->requestValidator = validator;
        owner->expected = size - offset;
#ifdef ZR_HTTP_TESTING
        if (suppressNetwork) { testSource = owner; *out = (zr_http_source *)CFBridgingRetain(owner); return ZR_HTTP_DATA; }
#endif
        NSURLSessionConfiguration *config = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        config.URLCache = nil;
        config.URLCredentialStorage = nil;
        config.HTTPCookieStorage = nil;
        config.HTTPShouldSetCookies = NO;
        config.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        config.timeoutIntervalForRequest = 60;
        config.timeoutIntervalForResource = deadline;
        NSOperationQueue *queue = [[NSOperationQueue alloc] init];
        queue.maxConcurrentOperationCount = 1;
        owner->session = [NSURLSession sessionWithConfiguration:config delegate:owner delegateQueue:queue];
        if (!owner->session) return ZR_HTTP_FAILED;
        NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:parts.URL];
        request.HTTPMethod = @"GET";
        [request setValue:@"identity" forHTTPHeaderField:@"Accept-Encoding"];
        if (offset != 0) {
            [request setValue:[NSString stringWithFormat:@"bytes=%llu-", offset] forHTTPHeaderField:@"Range"];
            [request setValue:validator forHTTPHeaderField:@"If-Range"];
        }
        owner->task = [owner->session dataTaskWithRequest:request];
        *out = (zr_http_source *)CFBridgingRetain(owner);
        if (owner->task) [owner->task resume];
        else {
            pthread_mutex_lock(&owner->mutex);
            owner->terminal = ZR_HTTP_FAILED;
            owner->taskDone = YES;
            owner->invalidationStarted = YES;
            pthread_mutex_unlock(&owner->mutex);
            [owner->session invalidateAndCancel];
        }
        return ZR_HTTP_DATA;
    }
}
int zr_http_read(zr_http_source *source, uint8_t *out, size_t capacity, size_t *count) {
    if (count) *count = 0;
    if (!source || !out || !count || capacity == 0 || capacity > ZR_HTTP_CHUNK) return ZR_HTTP_INVALID;
    ZRHttpSource *owner = (__bridge ZRHttpSource *)source;
    pthread_mutex_lock(&owner->mutex);
    struct timespec now;
    BOOL timedOut = !owner->invalidated && (owner->terminal == ZR_HTTP_PENDING || owner->terminal == ZR_HTTP_EOF) && ![owner liveAt:&now];
    if (timedOut) {
        owner->terminal = ZR_HTTP_FAILED;
        noteFailure(owner, ZR_HTTP_FAILURE_TIMEOUT, 0);
        pthread_cond_broadcast(&owner->changed);
    }
    int result = owner->terminal;
    if ((result == ZR_HTTP_PENDING || result == ZR_HTTP_EOF) && owner->used) {
        size_t amount = owner->used < capacity ? owner->used : capacity;
        if (amount > ZR_HTTP_QUEUE - owner->head) amount = ZR_HTTP_QUEUE - owner->head;
        memcpy(out, owner->queue + owner->head, amount);
        owner->head = (owner->head + amount) % ZR_HTTP_QUEUE;
        owner->used -= amount;
        *count = amount;
        result = ZR_HTTP_DATA;
        if (owner->used == 0 && owner->terminal == ZR_HTTP_PENDING) zrDrainWake(owner);
        pthread_cond_broadcast(&owner->changed);
    } else if (result == ZR_HTTP_EOF && !owner->invalidated) {
        zrDrainWake(owner);
        result = ZR_HTTP_PENDING;
    } else if (result == ZR_HTTP_PENDING) {
        zrDrainWake(owner);
    }
    pthread_mutex_unlock(&owner->mutex);
    if (timedOut) [owner->task cancel];
    return result;
}
int zr_http_validator(zr_http_source *source, uint8_t *out, size_t capacity, size_t *len) {
    if (len) *len = 0;
    if (!source || !out || !len || capacity != ZR_HTTP_VALIDATOR_MAX) return ZR_HTTP_INVALID;
    ZRHttpSource *owner = (__bridge ZRHttpSource *)source;
    pthread_mutex_lock(&owner->mutex);
    memcpy(out, owner->validatorBytes, owner->validatorLength);
    *len = owner->validatorLength;
    pthread_mutex_unlock(&owner->mutex);
    return ZR_HTTP_DATA;
}
int zr_http_failure(zr_http_source *source, uint32_t *reason, uint32_t *status) {
    if (reason) *reason = ZR_HTTP_FAILURE_UNKNOWN;
    if (status) *status = 0;
    if (!source || !reason || !status) return ZR_HTTP_INVALID;
    ZRHttpSource *owner = (__bridge ZRHttpSource *)source;
    pthread_mutex_lock(&owner->mutex);
    *reason = (uint32_t)owner->failReason;
    *status = owner->failStatus;
    pthread_mutex_unlock(&owner->mutex);
    return ZR_HTTP_DATA;
}
void zr_http_cancel(zr_http_source *source) {
    if (!source) return;
    ZRHttpSource *owner = (__bridge ZRHttpSource *)source;
    pthread_mutex_lock(&owner->mutex);
    if (owner->terminal == ZR_HTTP_PENDING || owner->terminal == ZR_HTTP_EOF) owner->terminal = ZR_HTTP_CANCELLED;
    BOOL shouldInvalidate = !owner->invalidationStarted;
    owner->invalidationStarted = YES;
    pthread_cond_broadcast(&owner->changed);
    zrSignalWake(owner);
    pthread_mutex_unlock(&owner->mutex);
    if (shouldInvalidate) [owner->session invalidateAndCancel];
}
int zr_http_wake_fd(zr_http_source *source) {
    if (!source) return -1;
    ZRHttpSource *owner = (__bridge ZRHttpSource *)source;
    return owner->wakeReadFd;
}
int zr_http_destroy(zr_http_source *source) {
    if (!source) return ZR_HTTP_INVALID;
    ZRHttpSource *owner = (__bridge ZRHttpSource *)source;
    pthread_mutex_lock(&owner->mutex);
    BOOL done = owner->taskDone && owner->invalidated;
    int result = owner->terminal;
    pthread_mutex_unlock(&owner->mutex);
    if (!done) return ZR_HTTP_PENDING;
    CFBridgingRelease((void *)source);
    return result;
}

#ifdef ZR_HTTP_TESTING
/* The update Zig tests exercise the real ABI/registry/start path without opening a socket. */
@interface ZRHttpTestSession : NSObject
- (void)finishTasksAndInvalidate;
@end
@implementation ZRHttpTestSession
- (void)finishTasksAndInvalidate {}
@end
void zr_http_test_begin(void) { suppressNetwork = YES; }
int zr_http_test_complete(void) {
    @autoreleasepool {
        suppressNetwork = NO;
        ZRHttpSource *owner = testSource;
        if (!owner || !owner->bounded || owner->expected != 5) return 0;
        NSHTTPURLResponse *response = [[NSHTTPURLResponse alloc] initWithURL:[NSURL URLWithString:@"https://unit.invalid/metadata"] statusCode:200 HTTPVersion:@"HTTP/1.1" headerFields:@{ @"Content-Length": @"3" }];
        NSURLSession *session = (NSURLSession *)(id)[ZRHttpTestSession new];
        NSURLSessionDataTask *task = (NSURLSessionDataTask *)(id)[NSObject new];
        __block BOOL accepted = NO;
        [owner URLSession:session dataTask:task didReceiveResponse:response completionHandler:^(NSURLSessionResponseDisposition disposition) { accepted = disposition == NSURLSessionResponseAllow; }];
        if (!accepted) return 0;
        [owner acceptBytes:[NSData dataWithBytes:"abc" length:3]];
        [owner URLSession:session task:task didCompleteWithError:nil];
        [owner URLSession:session didBecomeInvalidWithError:nil];
        return 1;
    }
}
#endif
