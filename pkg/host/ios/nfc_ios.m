// NFC tags. What the bytes of a record mean is told in nfc.blood.
#import "zh_ios.h"

#if !ZH_USE_NFC
uint64_t zh_ios_nfc_caps(void) { return 0; }
bool zh_ios_nfc(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
#else
#import <CoreNFC/CoreNFC.h>

// The simulator has no radio. Started with ZROWUI_TEST_NFC=1 it meets a made-up tag instead, which goes the same way as a real one after it was found.
// `locked`: nobody can write it; `lost`: it is taken away the first time; `none`: there is none.
static NSString *pretended(void) {
#if TARGET_OS_SIMULATOR
    return NSProcessInfo.processInfo.environment[@"ZROWUI_TEST_NFC"];
#else
    return nil;
#endif
}

uint64_t zh_ios_nfc_caps(void) { return pretended() || NFCTagReaderSession.readingAvailable ? ZH_CAN_NFC : 0; }

static NSArray *numbers(NSData *d) {
    NSMutableArray *out = [NSMutableArray arrayWithCapacity:d.length];
    const uint8_t *b = d.bytes;
    for (NSUInteger i = 0; i < d.length; i++) [out addObject:@(b[i])];
    return out;
}

static NSData *bytes_of(NSArray *numbers) {
    NSMutableData *out = [NSMutableData dataWithLength:numbers.count];
    uint8_t *b = out.mutableBytes;
    for (NSUInteger i = 0; i < numbers.count; i++) b[i] = [numbers[i] unsignedCharValue];
    return out;
}

static NSString *hex(NSData *d) {
    NSMutableString *out = [NSMutableString string];
    const uint8_t *b = d.bytes;
    for (NSUInteger i = 0; i < d.length; i++) [out appendFormat:@"%02x", b[i]];
    return out;
}

static NFCNDEFPayload *record(NFCTypeNameFormat format, NSData *type, NSData *payload) {
    return [[NFCNDEFPayload alloc] initWithFormat:format type:type identifier:NSData.data payload:payload];
}

// Nil when a type is longer than its length, which is one byte, can tell.
static NFCNDEFMessage *message_of(NSArray *records) {
    NSMutableArray *out = [NSMutableArray array];
    for (NSDictionary *r in records) {
        if ([r[@"kind"] count] > 255) return nil;
        [out addObject:record([r[@"format"] unsignedCharValue], bytes_of(r[@"kind"]), bytes_of(r[@"payload"]))];
    }
    // An empty tag has one record with nothing in it.
    if (!out.count) [out addObject:record(NFCTypeNameFormatEmpty, NSData.data, NSData.data)];
    return [[NFCNDEFMessage alloc] initWithNDEFRecords:out];
}

static NSArray *records_of(NFCNDEFMessage *m) {
    NSMutableArray *out = [NSMutableArray array];
    for (NFCNDEFPayload *p in m.records) {
        if (p.typeNameFormat != NFCTypeNameFormatEmpty) [out addObject:@{ @"format" : @(p.typeNameFormat), @"kind" : numbers(p.type), @"payload" : numbers(p.payload) }];
    }
    return out;
}

#if TARGET_OS_SIMULATOR
@interface ZhPretendedTag : NSObject <NFCNDEFTag>
@property (nonatomic) NFCNDEFMessage *holds;
@property (nonatomic) bool lost;
@end
@implementation ZhPretendedTag
+ (instancetype)only {
    static ZhPretendedTag *tag;
    if (tag) return tag;
    tag = [ZhPretendedTag new];
    tag.lost = [pretended() isEqualToString:@"lost"];
    tag.holds = [[NFCNDEFMessage alloc] initWithNDEFRecords:@[
        record(NFCTypeNameFormatNFCWellKnown, [@"T" dataUsingEncoding:NSUTF8StringEncoding], [@"\x02" "enThe agents of the studio" dataUsingEncoding:NSUTF8StringEncoding]),
        record(NFCTypeNameFormatNFCWellKnown, [@"U" dataUsingEncoding:NSUTF8StringEncoding], [@"\x04" "example.com/studio" dataUsingEncoding:NSUTF8StringEncoding]),
    ]];
    return tag;
}
- (BOOL)isAvailable { return YES; }
- (NSError *)trouble {
    if (!self.lost) return nil;
    self.lost = false;
    return [NSError errorWithDomain:NFCErrorDomain code:NFCReaderTransceiveErrorTagConnectionLost userInfo:nil];
}
- (void)queryNDEFStatusWithCompletionHandler:(void (^)(NFCNDEFStatus, NSUInteger, NSError *))then {
    then([pretended() isEqualToString:@"locked"] ? NFCNDEFStatusReadOnly : NFCNDEFStatusReadWrite, 137, nil);
}
- (void)readNDEFWithCompletionHandler:(void (^)(NFCNDEFMessage *, NSError *))then {
    NSError *e = [self trouble];
    then(e ? nil : self.holds, e);
}
- (void)writeNDEF:(NFCNDEFMessage *)m completionHandler:(void (^)(NSError *))then {
    NSError *e = [self trouble];
    if (!e) self.holds = m;
    then(e);
}
- (void)writeLockWithCompletionHandler:(void (^)(NSError *))then { then(nil); }
- (id)copyWithZone:(NSZone *)z { (void)z; return self; }
+ (BOOL)supportsSecureCoding { return YES; }
- (void)encodeWithCoder:(NSCoder *)c { (void)c; }
- (instancetype)initWithCoder:(NSCoder *)c { (void)c; return [self init]; }
@end
#endif

// One ask, and the sheet of the system while it is up. Everything on the main thread; the radio works in another process.
@interface ZhNfc : NSObject <NFCTagReaderSessionDelegate>
@property (nonatomic) NFCTagReaderSession *session;
@property (nonatomic, copy) zh_answer done;
@property (nonatomic) NSString *hint, *end;
// What is to be written, nil to read.
@property (nonatomic) NFCNDEFMessage *message;
@property (nonatomic) bool lost;
@property (nonatomic) int busy;
@end

// The sheet of the one before has to be gone before the next can come.
static ZhNfc *g_now, *g_next;

@implementation ZhNfc

- (bool)answer:(uint32_t)status with:(id)reply {
    zh_answer done = self.done;
    self.done = nil;
    if (done) done(status, reply);
    return done != nil;
}

- (void)start {
    if (pretended()) {
        [self look];
        // The time a real session has.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ if (self.done) [self over:NFCReaderSessionInvalidationErrorSessionTimeout why:nil]; });
        return;
    }
    self.session = [[NFCTagReaderSession alloc] initWithPollingOption:NFCPollingISO14443 | NFCPollingISO15693 delegate:self queue:dispatch_get_main_queue()];
    if (!self.session) { [self answer:ZH_ANSWER_UNAVAILABLE with:nil]; [self gone]; return; }
    self.session.alertMessage = self.hint;
    [self.session beginSession];
}

// Looks for a tag, or for the same one again.
- (void)look {
    if (self.session) { [self.session restartPolling]; return; }
#if TARGET_OS_SIMULATOR
    if ([pretended() isEqualToString:@"none"]) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        const uint8_t uid[] = { 0x04, 0xa2, 0x5b, 0x1c, 0x6f, 0x61, 0x80 };
        if (self.done) [self meet:ZhPretendedTag.only uid:[NSData dataWithBytes:uid length:sizeof uid]];
    });
#endif
}

- (void)again {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2), dispatch_get_main_queue(), ^{ if (self.done) [self look]; });
}

- (void)close {
    if (self.session) [self.session invalidateSession];
    else [self gone];
}

- (void)gone {
    self.session = nil;
    if (g_now != self) return;
    g_now = g_next;
    g_next = nil;
    [g_now start];
}

- (void)give:(NFCNDEFMessage *)m uid:(NSData *)uid room:(NSUInteger)room writable:(bool)writable {
    if (self.end.length) self.session.alertMessage = self.end;
    [self answer:ZH_ANSWER_OK with:@{ @"Nfc" : @{ @"tag" : @{ @"id" : hex(uid), @"writable" : @(writable), @"room" : @(room), @"records" : records_of(m) } } }];
    [self close];
}

- (void)refuse:(NSString *)why {
    [self answer:ZH_ANSWER_FAILED with:why];
    if (self.session) [self.session invalidateSessionWithErrorMessage:why];
    else [self gone];
}

- (void)meet:(id<NFCNDEFTag>)tag uid:(NSData *)uid {
    void (^away)(void) = ^{ self.lost = true; [self again]; };
    [tag queryNDEFStatusWithCompletionHandler:^(NFCNDEFStatus status, NSUInteger room, NSError *e) {
        if (!self.done) return;
        if (e) { away(); return; }
        bool holds = status != NFCNDEFStatusNotSupported, writable = status == NFCNDEFStatusReadWrite;
        if (!self.message) {
            if (!holds) { [self give:nil uid:uid room:0 writable:false]; return; }
            [tag readNDEFWithCompletionHandler:^(NFCNDEFMessage *m, NSError *e) {
                if (!self.done) return;
                if (e && e.code != NFCNdefReaderSessionErrorZeroLengthMessage) { away(); return; }
                [self give:m uid:uid room:room writable:writable];
            }];
            return;
        }
        if (!holds) { [self refuse:@"this tag cannot hold records"]; return; }
        if (!writable) { [self refuse:@"this tag is locked"]; return; }
        if (self.message.length > room) { [self refuse:[NSString stringWithFormat:@"this tag is too small: %lu bytes for %lu", (unsigned long)room, (unsigned long)self.message.length]]; return; }
        [tag writeNDEF:self.message completionHandler:^(NSError *e) {
            if (!self.done) return;
            if (e.code == NFCNdefReaderSessionErrorTagNotWritable) [self refuse:@"this tag is locked"];
            else if (e.code == NFCNdefReaderSessionErrorTagSizeTooSmall) [self refuse:@"this tag is too small"];
            else if (e) away();
            else [self give:self.message uid:uid room:room writable:true];
        }];
    }];
}

- (void)tagReaderSession:(NFCTagReaderSession *)s didDetectTags:(NSArray<__kindof id<NFCTag>> *)tags {
    // Of several nobody knows which one is meant: it goes on when one is left.
    if (tags.count != 1) { [self again]; return; }
    id<NFCTag> t = tags[0];
    id<NFCNDEFTag> tag = nil;
    NSData *uid = nil;
    if (t.type == NFCTagTypeMiFare) { tag = t.asNFCMiFareTag; uid = t.asNFCMiFareTag.identifier; }
    else if (t.type == NFCTagTypeISO7816Compatible) { tag = t.asNFCISO7816Tag; uid = t.asNFCISO7816Tag.identifier; }
    else if (t.type == NFCTagTypeISO15693) { tag = t.asNFCISO15693Tag; uid = t.asNFCISO15693Tag.identifier; }
    if (!tag) { [self again]; return; }
    [s connectToTag:t completionHandler:^(NSError *e) {
        if (e) { self.lost = true; [self again]; }
        else if (self.done) [self meet:tag uid:uid];
    }];
}

- (void)tagReaderSession:(NFCTagReaderSession *)s didInvalidateWithError:(NSError *)e { (void)s; [self over:e.code why:e.localizedDescription]; }

- (void)over:(NSInteger)code why:(NSString *)why {
    if (self.done && code == NFCReaderSessionInvalidationErrorSystemIsBusy && self.busy++ < 5) {
        // The sheet of the session before goes slowly.
        self.session = nil;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ if (self.done) [self start]; });
        return;
    }
    if (code == NFCReaderSessionInvalidationErrorSessionTimeout && self.lost) [self answer:ZH_ANSWER_FAILED with:@"the tag was taken away too soon"];
    else if (code == NFCReaderSessionInvalidationErrorUserCanceled || code == NFCReaderSessionInvalidationErrorSessionTimeout || code == NFCReaderSessionInvalidationErrorSessionTerminatedUnexpectedly) [self answer:ZH_ANSWER_CANCELLED with:nil];
    else if (code == NFCReaderErrorRadioDisabled) [self answer:ZH_ANSWER_DENIED with:nil];
    // A build that is signed without `com.apple.developer.nfc.readersession.formats` ends here.
    else [self answer:ZH_ANSWER_FAILED with:why];
    [self gone];
}
@end

static void stop(void) {
    [g_next answer:ZH_ANSWER_CANCELLED with:nil];
    g_next = nil;
    if ([g_now answer:ZH_ANSWER_CANCELLED with:nil]) [g_now close];
}

bool zh_ios_nfc(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"NfcStop"]) { stop(); done(ZH_ANSWER_OK, nil); return true; }
    bool writes = [op isEqualToString:@"NfcWrite"];
    if (!writes && ![op isEqualToString:@"NfcRead"]) return false;
    ZhNfc *n = [ZhNfc new];
    if (writes && !(n.message = message_of(a[@"records"]))) { done(ZH_ANSWER_FAILED, @"the type of a record is too long"); return true; }
    n.done = done;
    n.hint = a[@"hint"];
    n.end = a[@"done"];
    stop();
    if (g_now) { g_next = n; return true; }
    g_now = n;
    [n start];
    return true;
}
#endif
