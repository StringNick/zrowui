// Main-thread-only AVAudioPlayer owner. No blocks, timers, dispatch jobs or JS callbacks survive teardown.
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>

static Class za_player_class(void) {
    static Class cls;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_LAZY | RTLD_LOCAL))
            cls = NSClassFromString(@"AVAudioPlayer");
    });
    return cls;
}

typedef void (*za_sink)(void *, uint64_t, uint64_t, uint32_t);
@interface ZRAudioDelegate : NSObject
@property(nonatomic, assign) za_sink sink;
@property(nonatomic, assign) void *user;
@property(nonatomic) uint64_t handle;
@property(nonatomic) uint64_t generation;
@end
@implementation ZRAudioDelegate
- (void)audioPlayerDidFinishPlaying:(AVAudioPlayer *)player successfully:(BOOL)success {
    (void)player;
    if (self.sink) self.sink(self.user, self.handle, self.generation, success ? 1 : 2);
}
- (void)audioPlayerDecodeErrorDidOccur:(AVAudioPlayer *)player error:(NSError *)error {
    (void)player; (void)error;
    if (self.sink) self.sink(self.user, self.handle, self.generation, 2);
}
@end
@interface ZRAudio : NSObject
@property(nonatomic, strong) AVAudioPlayer *player;
@property(nonatomic, strong) ZRAudioDelegate *callback;
@property(nonatomic, strong) NSData *bytes;
@end
@implementation ZRAudio
@end

__attribute__((visibility("hidden"))) int za_new(const uint8_t *bytes, uint32_t len, void **out) {
    @autoreleasepool {
        if (![NSThread isMainThread] || !out || !bytes || !len) return -1;
        *out = NULL;
        ZRAudio *owner = [ZRAudio new];
        if (!owner) return -10;
        owner.bytes = [[NSData alloc] initWithBytes:bytes length:len];
        if (!owner.bytes) return -10;
        Class player_cls = za_player_class();
        if (!player_cls) return -8;
        NSError *error = nil;
        owner.player = [[player_cls alloc] initWithData:owner.bytes error:&error];
        if (!owner.player || error) return -8;
        // No prepareToPlay: create only decodes, and never starts playback/hardware deliberately.
        *out = (__bridge_retained void *)owner;
        return 0;
    }
}
__attribute__((visibility("hidden"))) void za_invalidate(void *raw) {
    if (!raw) return;
    ZRAudio *owner = (__bridge ZRAudio *)raw;
    owner.callback.sink = NULL;
    owner.callback.user = NULL;
    owner.player.delegate = nil;
    owner.callback = nil;
}
__attribute__((visibility("hidden"))) int za_play(void *raw, uint64_t handle, uint64_t generation, za_sink sink, void *user) {
    @autoreleasepool {
        ZRAudio *owner = (__bridge ZRAudio *)raw;
        za_invalidate(raw);
        ZRAudioDelegate *callback = [ZRAudioDelegate new];
        if (!callback) return -10;
        callback.handle = handle; callback.generation = generation; callback.sink = sink; callback.user = user;
        owner.callback = callback;
        owner.player.delegate = callback;
        if (owner.player.currentTime >= owner.player.duration) owner.player.currentTime = 0;
        if (![owner.player play]) { za_invalidate(raw); return -8; }
        return 0;
    }
}
__attribute__((visibility("hidden"))) void za_pause(void *raw) {
    [((__bridge ZRAudio *)raw).player pause];
}
__attribute__((visibility("hidden"))) void za_stop(void *raw) {
    if (!raw) return;
    ZRAudio *owner = (__bridge ZRAudio *)raw;
    za_invalidate(raw);
    [owner.player stop];
    owner.player.currentTime = 0;
}
__attribute__((visibility("hidden"))) void za_set(void *raw, uint32_t op, float value) {
    ZRAudio *owner = (__bridge ZRAudio *)raw;
    if (op == 5) owner.player.volume = value;
    else if (op == 6) owner.player.pan = value;
    else if (op == 7) owner.player.numberOfLoops = value != 0 ? -1 : 0;
}
__attribute__((visibility("hidden"))) void za_free(void *raw) {
    if (!raw) return;
    za_stop(raw);
    ZRAudio *owner = (__bridge_transfer ZRAudio *)raw;
    owner.player = nil;
    owner.bytes = nil;
}
