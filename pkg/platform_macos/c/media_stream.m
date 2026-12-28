// Media domain PCM push stream (media.h): AVAudioEngine + AVAudioPlayerNode. Each write is copied into its own AVAudioPCMBuffer (the
// engine's standard non-interleaved float format) and scheduled; its completion handler (data played back) adds the frame count to an
// atomic counter the Zig table reads for back-pressure. The handler retains the stream object, never touches anything else, and stops
// counting once `closed` is set by release.
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>

#include "media.h"

static struct {
    Class format, engine, node, buffer;
    bool ready;
} zrm_av;

static bool zrm_bind_av(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (!dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_LAZY | RTLD_LOCAL)) return;
        zrm_av.format = NSClassFromString(@"AVAudioFormat");
        zrm_av.engine = NSClassFromString(@"AVAudioEngine");
        zrm_av.node = NSClassFromString(@"AVAudioPlayerNode");
        zrm_av.buffer = NSClassFromString(@"AVAudioPCMBuffer");
        zrm_av.ready = zrm_av.format && zrm_av.engine && zrm_av.node && zrm_av.buffer;
    });
    return zrm_av.ready;
}

#define ZRM_HIDDEN __attribute__((visibility("hidden")))

ZRM_HIDDEN @interface ZRMStream : NSObject
@property(nonatomic, strong) AVAudioEngine *engine;
@property(nonatomic, strong) AVAudioPlayerNode *node;
@property(nonatomic, strong) AVAudioFormat *format;
@property(nonatomic) uint32_t channels;
@property(nonatomic) int started;
@end
@implementation ZRMStream {
  @public
    _Atomic uint64_t played;
    _Atomic int closed;
}
@end

static ZRMStream *zrm_s(zrm_stream *s) { return (__bridge ZRMStream *)(void *)s; }

ZRM_HIDDEN int zrm_stream_open(uint32_t sample_rate, uint32_t channels, zrm_stream **out) {
    @autoreleasepool {
        if (!out) return ZRM_INVALID;
        *out = NULL;
        if (sample_rate < 8000 || sample_rate > 192000 || (channels != 1 && channels != 2)) return ZRM_INVALID;
        if (!zrm_bind_av()) return ZRM_FAILED;
        ZRMStream *owner = [ZRMStream new];
        if (!owner) return ZRM_FAILED;
        owner.channels = channels;
        owner.format = [[zrm_av.format alloc] initStandardFormatWithSampleRate:(double)sample_rate channels:channels];
        owner.engine = [zrm_av.engine new];
        owner.node = [zrm_av.node new];
        if (!owner.format || !owner.engine || !owner.node) return ZRM_FAILED;
        [owner.engine attachNode:owner.node];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"  // the error-returning replacements are macOS 27+
        [owner.engine connect:owner.node to:owner.engine.mainMixerNode format:owner.format];
#pragma clang diagnostic pop
        [owner.engine prepare];
        *out = (zrm_stream *)(__bridge_retained void *)owner;
        return ZRM_OK;
    }
}

ZRM_HIDDEN void zrm_stream_release(zrm_stream *s) {
    if (!s) return;
    @autoreleasepool {
        ZRMStream *owner = (__bridge_transfer ZRMStream *)(void *)s;
        atomic_store(&owner->closed, 1);
        [owner.node stop];  // fires the remaining completion handlers; `closed` keeps them from counting
        [owner.engine stop];
        [owner.engine detachNode:owner.node];
        owner.node = nil;
        owner.engine = nil;
    }
}

ZRM_HIDDEN int zrm_stream_write(zrm_stream *s, const float *interleaved, size_t float_len, uint32_t frames) {
    if (!s || (frames && !interleaved)) return ZRM_FAILED;
    if (!frames) return ZRM_OK;
    @autoreleasepool {
        ZRMStream *owner = zrm_s(s);
        if (atomic_load(&owner->closed)) return ZRM_FAILED;
        uint32_t channels = owner.channels;
        if (channels == 0 || (size_t)frames > float_len / (size_t)channels) return ZRM_INVALID;
        AVAudioPCMBuffer *buffer = [[zrm_av.buffer alloc] initWithPCMFormat:owner.format frameCapacity:frames];
        if (!buffer || !buffer.floatChannelData) return ZRM_FAILED;
        buffer.frameLength = frames;
        float *const *data = buffer.floatChannelData;
        for (uint32_t c = 0; c < channels; c++) {
            float *dst = data[c];
            for (uint32_t i = 0; i < frames; i++) dst[i] = interleaved[(size_t)i * channels + c];
        }
        if (!owner.started) {
            NSError *error = nil;
            if (![owner.engine startAndReturnError:&error]) return ZRM_FAILED;
        }
        ZRMStream *strong = owner;  // the handler's only reference
        uint64_t count = frames;
        [owner.node scheduleBuffer:buffer
                completionCallbackType:AVAudioPlayerNodeCompletionDataPlayedBack
                     completionHandler:^(AVAudioPlayerNodeCompletionCallbackType type) {
                         (void)type;
                         if (!atomic_load(&strong->closed)) atomic_fetch_add(&strong->played, count);
                     }];
        if (!owner.started) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"  // the error-returning replacements are macOS 27+
            [owner.node play];
#pragma clang diagnostic pop
            owner.started = 1;
        }
        return ZRM_OK;
    }
}

ZRM_HIDDEN uint64_t zrm_stream_played_frames(zrm_stream *s) {
    if (!s) return 0;
    return atomic_load(&zrm_s(s)->played);
}

ZRM_HIDDEN void zrm_stream_set_volume(zrm_stream *s, float volume) {
    if (!s || !isfinite(volume)) return;
    zrm_s(s).node.volume = volume < 0 ? 0 : volume > 1 ? 1 : volume;
}
