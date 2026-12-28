// Media domain player (media.h): AVPlayer + AVPlayerItem (+ AVPlayerItemVideoOutput for video). Polling only: nothing calls back into Zig.
// CoreMedia and CoreVideo are not linked: every C function from them is bound once with dlopen/dlsym (`zrm_bind_cm`); their headers are
// imported for types only. `nm -u` of this object must show no CM*/CV*/kCM*/kCV* import.
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "media.h"

#define ZRM_HIDDEN __attribute__((visibility("hidden")))

// ---- CoreMedia / CoreVideo binding -------------------------------------------------------------------------------------------------

static struct {
    int ok;
    Float64 (*time_get_seconds)(CMTime);
    CMTime (*time_make_with_seconds)(Float64, int32_t);
    CVReturn (*pb_lock)(CVPixelBufferRef, CVPixelBufferLockFlags);
    CVReturn (*pb_unlock)(CVPixelBufferRef, CVPixelBufferLockFlags);
    void *(*pb_base)(CVPixelBufferRef);
    size_t (*pb_bytes_per_row)(CVPixelBufferRef);
    size_t (*pb_width)(CVPixelBufferRef);
    size_t (*pb_height)(CVPixelBufferRef);
    NSString *pixel_format_key;
    Class av_asset, av_item, av_output, av_player;
    NSString *end_note, *pitch_spectral, *pitch_varispeed, *av_err_domain;
} zrm_cm;

static void zrm_bind_once(void *unused) {
    (void)unused;
    void *cm = dlopen("/System/Library/Frameworks/CoreMedia.framework/CoreMedia", RTLD_LAZY | RTLD_LOCAL);
    void *cv = dlopen("/System/Library/Frameworks/CoreVideo.framework/CoreVideo", RTLD_LAZY | RTLD_LOCAL);
    void *av = dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_LAZY | RTLD_LOCAL);
    if (!cm || !cv || !av) return;
    zrm_cm.time_get_seconds = (Float64(*)(CMTime))dlsym(cm, "CMTimeGetSeconds");
    zrm_cm.time_make_with_seconds = (CMTime(*)(Float64, int32_t))dlsym(cm, "CMTimeMakeWithSeconds");
    zrm_cm.pb_lock = (CVReturn(*)(CVPixelBufferRef, CVPixelBufferLockFlags))dlsym(cv, "CVPixelBufferLockBaseAddress");
    zrm_cm.pb_unlock = (CVReturn(*)(CVPixelBufferRef, CVPixelBufferLockFlags))dlsym(cv, "CVPixelBufferUnlockBaseAddress");
    zrm_cm.pb_base = (void *(*)(CVPixelBufferRef))dlsym(cv, "CVPixelBufferGetBaseAddress");
    zrm_cm.pb_bytes_per_row = (size_t(*)(CVPixelBufferRef))dlsym(cv, "CVPixelBufferGetBytesPerRow");
    zrm_cm.pb_width = (size_t(*)(CVPixelBufferRef))dlsym(cv, "CVPixelBufferGetWidth");
    zrm_cm.pb_height = (size_t(*)(CVPixelBufferRef))dlsym(cv, "CVPixelBufferGetHeight");
    CFStringRef *key = (CFStringRef *)dlsym(cv, "kCVPixelBufferPixelFormatTypeKey");
    zrm_cm.pixel_format_key = (key && *key) ? (__bridge NSString *)*key : @"PixelFormatType";
    zrm_cm.av_asset = NSClassFromString(@"AVURLAsset");
    zrm_cm.av_item = NSClassFromString(@"AVPlayerItem");
    zrm_cm.av_output = NSClassFromString(@"AVPlayerItemVideoOutput");
    zrm_cm.av_player = NSClassFromString(@"AVPlayer");
    NSString *__unsafe_unretained *sp;
    sp = (NSString *__unsafe_unretained *)dlsym(av, "AVPlayerItemDidPlayToEndTimeNotification");
    zrm_cm.end_note = (sp && *sp) ? *sp : @"AVPlayerItemDidPlayToEndTimeNotification";
    sp = (NSString *__unsafe_unretained *)dlsym(av, "AVAudioTimePitchAlgorithmSpectral");
    zrm_cm.pitch_spectral = (sp && *sp) ? *sp : @"AVAudioTimePitchAlgorithmSpectral";
    sp = (NSString *__unsafe_unretained *)dlsym(av, "AVAudioTimePitchAlgorithmVarispeed");
    zrm_cm.pitch_varispeed = (sp && *sp) ? *sp : @"AVAudioTimePitchAlgorithmVarispeed";
    sp = (NSString *__unsafe_unretained *)dlsym(av, "AVFoundationErrorDomain");
    zrm_cm.av_err_domain = (sp && *sp) ? *sp : @"AVFoundationErrorDomain";
    zrm_cm.ok = zrm_cm.time_get_seconds && zrm_cm.time_make_with_seconds && zrm_cm.pb_lock && zrm_cm.pb_unlock && zrm_cm.pb_base &&
                zrm_cm.pb_bytes_per_row && zrm_cm.pb_width && zrm_cm.pb_height &&
                zrm_cm.av_asset && zrm_cm.av_item && zrm_cm.av_output && zrm_cm.av_player;
}

static int zrm_bind_cm(void) {
    static dispatch_once_t once;
    dispatch_once_f(&once, NULL, zrm_bind_once);
    return zrm_cm.ok;
}

// CMTime constants built by hand (kCMTimeZero and friends would be CoreMedia data imports).
static CMTime zrm_time_zero(void) {
    CMTime t;
    memset(&t, 0, sizeof t);
    t.value = 0;
    t.timescale = 1;
    t.flags = kCMTimeFlags_Valid;
    t.epoch = 0;
    return t;
}

static int zrm_time_numeric(CMTime t) {
    return (t.flags & (kCMTimeFlags_Valid | kCMTimeFlags_ImpliedValueFlagsMask)) == kCMTimeFlags_Valid;
}

static double zrm_seconds(CMTime t) {
    if (!zrm_time_numeric(t)) return NAN;
    double s = zrm_cm.time_get_seconds(t);
    return isfinite(s) ? s : NAN;
}

// ---- player ------------------------------------------------------------------------------------------------------------------------

ZRM_HIDDEN @interface ZRMPlayer : NSObject
@property(nonatomic, strong) AVPlayer *player;
@property(nonatomic, strong) AVPlayerItem *item;
@property(nonatomic, strong) AVURLAsset *asset;
@property(nonatomic, strong) AVPlayerItemVideoOutput *output;
@property(nonatomic, strong) id endObserver;
@property(nonatomic) float rate;
@property(nonatomic) int isFile;
@end
@implementation ZRMPlayer {
  @public
    _Atomic int ended;
    _Atomic uint32_t seek_seq;
    _Atomic uint32_t seek_ack;
    CVPixelBufferRef pending;  // a copied frame not yet delivered (the caller's buffer was short)
}
@end

static ZRMPlayer *zrm_p(zrm_player *p) { return (__bridge ZRMPlayer *)(void *)p; }

ZRM_HIDDEN int zrm_player_open(const uint8_t *uri, uint32_t len, const uint8_t *headers, uint32_t headers_len, uint32_t header_count,
                               int video, zrm_player **out) {
    @autoreleasepool {
        if (!out || !uri || !len || (header_count && !headers)) return ZRM_INVALID;
        *out = NULL;
        if (!zrm_bind_cm()) return ZRM_UNAVAILABLE;
        NSString *text = [[NSString alloc] initWithBytes:uri length:len encoding:NSUTF8StringEncoding];
        if (!text) return ZRM_INVALID;
        NSURL *url = [text hasPrefix:@"/"] ? [NSURL fileURLWithPath:text] : [NSURL URLWithString:text];
        if (!url) return ZRM_INVALID;

        NSMutableDictionary *options = [NSMutableDictionary dictionary];
        if (header_count) {
            NSMutableDictionary *fields = [NSMutableDictionary dictionaryWithCapacity:header_count];
            uint32_t at = 0;
            for (uint32_t i = 0; i < header_count; i++) {
                NSString *pair[2];
                for (int k = 0; k < 2; k++) {
                    const uint8_t *start = headers + at;
                    const uint8_t *nul = at < headers_len ? memchr(start, 0, headers_len - at) : NULL;
                    if (!nul) return ZRM_INVALID;
                    pair[k] = [[NSString alloc] initWithBytes:start length:(NSUInteger)(nul - start) encoding:NSUTF8StringEncoding];
                    if (!pair[k]) return ZRM_INVALID;
                    at += (uint32_t)(nul - start) + 1;
                }
                if (!pair[0].length) return ZRM_INVALID;
                fields[pair[0]] = pair[1];
            }
            // AVURLAssetHTTPHeaderFieldsKey; its value is its name (literal keeps older SDKs building).
            options[@"AVURLAssetHTTPHeaderFieldsKey"] = fields;
        }

        ZRMPlayer *owner = [ZRMPlayer new];
        if (!owner) return ZRM_FAILED;
        owner.rate = 1.0f;
        owner.isFile = url.isFileURL ? 1 : 0;
        owner.asset = [zrm_cm.av_asset URLAssetWithURL:url options:options];
        if (!owner.asset) return ZRM_FAILED;
        owner.item = [zrm_cm.av_item playerItemWithAsset:owner.asset];
        if (!owner.item) return ZRM_FAILED;
        if (video) {
            NSDictionary *attrs = @{zrm_cm.pixel_format_key : @(kCVPixelFormatType_32BGRA)};
            owner.output = [[zrm_cm.av_output alloc] initWithPixelBufferAttributes:attrs];
            if (!owner.output) return ZRM_FAILED;
            [owner.item addOutput:owner.output];
        }
        owner.player = [zrm_cm.av_player playerWithPlayerItem:owner.item];
        if (!owner.player) return ZRM_FAILED;
        owner.player.actionAtItemEnd = AVPlayerActionAtItemEndPause;
        __weak ZRMPlayer *weak = owner;
        owner.endObserver = [[NSNotificationCenter defaultCenter] addObserverForName:zrm_cm.end_note
                                                                              object:owner.item
                                                                               queue:nil
                                                                          usingBlock:^(NSNotification *note) {
                                                                              (void)note;
                                                                              ZRMPlayer *strong = weak;
                                                                              if (strong) atomic_store(&strong->ended, 1);
                                                                          }];
        *out = (zrm_player *)(__bridge_retained void *)owner;
        return ZRM_OK;
    }
}

ZRM_HIDDEN void zrm_player_release(zrm_player *p) {
    if (!p) return;
    @autoreleasepool {
        ZRMPlayer *owner = (__bridge_transfer ZRMPlayer *)(void *)p;
        if (owner.endObserver) [[NSNotificationCenter defaultCenter] removeObserver:owner.endObserver];
        owner.endObserver = nil;
        [owner.player pause];
        if (owner.output) [owner.item removeOutput:owner.output];
        [owner.player replaceCurrentItemWithPlayerItem:nil];
        if (owner->pending) {
            CFRelease(owner->pending);
            owner->pending = NULL;
        }
        owner.output = nil;
        owner.player = nil;
        owner.item = nil;
        owner.asset = nil;
    }
}

ZRM_HIDDEN void zrm_player_play(zrm_player *p, float rate) {
    if (!p) return;
    ZRMPlayer *owner = zrm_p(p);
    if (rate > 0 && isfinite(rate)) owner.rate = rate;
    atomic_store(&owner->ended, 0);
    owner.player.rate = owner.rate;
}

ZRM_HIDDEN void zrm_player_pause(zrm_player *p) {
    if (!p) return;
    [zrm_p(p).player pause];
}

ZRM_HIDDEN void zrm_player_seek(zrm_player *p, double seconds, int exact) {
    if (!p || !isfinite(seconds)) return;
    ZRMPlayer *owner = zrm_p(p);
    if (seconds < 0) seconds = 0;
    CMTime t = zrm_cm.time_make_with_seconds(seconds, 1000000);
    uint32_t seq = atomic_fetch_add(&owner->seek_seq, 1) + 1;
    atomic_store(&owner->ended, 0);
    __weak ZRMPlayer *weak = owner;
    void (^done)(BOOL) = ^(BOOL finished) {
        (void)finished;
        ZRMPlayer *strong = weak;
        if (!strong) return;
        uint32_t cur = atomic_load(&strong->seek_seq);
        if (seq == cur) atomic_store(&strong->seek_ack, seq);
    };
    if (exact) {
        CMTime zero = zrm_time_zero();
        [owner.player seekToTime:t toleranceBefore:zero toleranceAfter:zero completionHandler:done];
    } else {
        [owner.player seekToTime:t completionHandler:done];
    }
}

ZRM_HIDDEN void zrm_player_set_volume(zrm_player *p, float volume) {
    if (!p || !isfinite(volume)) return;
    zrm_p(p).player.volume = volume < 0 ? 0 : volume > 1 ? 1 : volume;
}

ZRM_HIDDEN void zrm_player_set_muted(zrm_player *p, int muted) {
    if (!p) return;
    zrm_p(p).player.muted = muted ? YES : NO;
}

ZRM_HIDDEN void zrm_player_set_rate(zrm_player *p, float rate) {
    if (!p || !(rate > 0) || !isfinite(rate)) return;
    ZRMPlayer *owner = zrm_p(p);
    owner.rate = rate;
    if (owner.player.rate != 0) owner.player.rate = rate;
}

ZRM_HIDDEN void zrm_player_set_preserves_pitch(zrm_player *p, int on) {
    if (!p) return;
    zrm_p(p).item.audioTimePitchAlgorithm = on ? zrm_cm.pitch_spectral : zrm_cm.pitch_varispeed;
}

static uint32_t zrm_error_kind(ZRMPlayer *owner, NSError *error) {
    if (!error) return ZRM_ERROR_FAILED;
    // Walk the underlying-error chain: AVFoundation wraps URL errors.
    for (NSError *e = error; e; e = e.userInfo[NSUnderlyingErrorKey]) {
        if ([e.domain isEqualToString:NSURLErrorDomain]) {
            switch (e.code) {
            case NSURLErrorFileDoesNotExist:
            case NSURLErrorFileIsDirectory:
            case NSURLErrorNoPermissionsToReadFile: return ZRM_ERROR_FAILED;
            case NSURLErrorCannotDecodeRawData:
            case NSURLErrorCannotDecodeContentData:
            case NSURLErrorCannotParseResponse: return ZRM_ERROR_DECODE;
            default: return ZRM_ERROR_NETWORK;
            }
        }
        if ([e.domain isEqualToString:zrm_cm.av_err_domain]) {
            switch (e.code) {
            case AVErrorContentIsProtected:
            case AVErrorContentIsNotAuthorized:
            case AVErrorApplicationIsNotAuthorized:
            case AVErrorNoLongerPlayable: return ZRM_ERROR_PROTECTED;
            case AVErrorDecodeFailed:
            case AVErrorFailedToParse:
            case AVErrorDecoderTemporarilyUnavailable: return ZRM_ERROR_DECODE;
            case AVErrorFileFormatNotRecognized:
            case AVErrorDecoderNotFound:
            case AVErrorFormatUnsupported:
            case AVErrorUnsupportedOutputSettings: return ZRM_ERROR_NOT_SUPPORTED;
            case AVErrorServerIncorrectlyConfigured: return ZRM_ERROR_NETWORK;
            default: break;
            }
        }
    }
    // A local asset that failed for another reason: protected content (FairPlay) is cheap to ask about once loading ended.
    if (owner.isFile) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        if (owner.asset.hasProtectedContent) return ZRM_ERROR_PROTECTED;
#pragma clang diagnostic pop
    }
    return ZRM_ERROR_FAILED;
}

ZRM_HIDDEN void zrm_player_poll(zrm_player *p, zrm_poll *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->duration = -1;
    if (!p) {
        out->state = ZRM_STATE_FAILED;
        out->error = ZRM_ERROR_FAILED;
        return;
    }
    @autoreleasepool {
        ZRMPlayer *owner = zrm_p(p);
        AVPlayer *player = owner.player;
        AVPlayerItem *item = owner.item;

        double position = zrm_seconds(item.currentTime);
        out->position = isfinite(position) && position > 0 ? position : 0;
        double duration = zrm_seconds(item.duration);  // indefinite (live) or invalid (unknown) -> NAN
        out->duration = isfinite(duration) && duration >= 0 ? duration : -1;

        if (owner.output) {
            CGSize size = item.presentationSize;
            if (size.width > 0 && size.height > 0) {
                out->width = (uint32_t)lround(size.width);
                out->height = (uint32_t)lround(size.height);
            }
        }
        NSArray<NSValue *> *ranges = item.loadedTimeRanges;
        uint32_t n = 0;
        for (NSValue *v in ranges) {
            if (n >= ZRM_MAX_BUFFERED) break;
            CMTimeRange r = v.CMTimeRangeValue;
            double start = zrm_seconds(r.start), length = zrm_seconds(r.duration);
            if (!isfinite(start) || !isfinite(length)) continue;
            out->buffered[2 * n] = start;
            out->buffered[2 * n + 1] = start + length;
            n++;
        }
        out->buffered_count = n;

        if (item.status == AVPlayerItemStatusFailed || player.status == AVPlayerStatusFailed) {
            out->state = ZRM_STATE_FAILED;
            out->error = zrm_error_kind(owner, item.error ?: player.error);
            return;
        }
        if (item.status != AVPlayerItemStatusReadyToPlay) {
            out->state = ZRM_STATE_LOADING;
            return;
        }
        uint32_t pending = atomic_load(&owner->seek_seq) != atomic_load(&owner->seek_ack) ? 1 : 0;
        out->seek_pending = pending;
        AVPlayerTimeControlStatus control = player.timeControlStatus;
        if (control == AVPlayerTimeControlStatusPlaying) {
            out->state = ZRM_STATE_PLAYING;
        } else if (control == AVPlayerTimeControlStatusWaitingToPlayAtSpecifiedRate) {
            out->state = ZRM_STATE_BUFFERING;
        } else {
            int at_end = !pending && out->duration > 0 && out->position >= out->duration - 1e-3;
            if (at_end) atomic_store(&owner->ended, 1);
            out->state = atomic_load(&owner->ended) ? ZRM_STATE_ENDED : ZRM_STATE_READY;
        }
    }
}

ZRM_HIDDEN int zrm_player_frame(zrm_player *p, uint8_t *out, uint32_t cap, uint32_t *w, uint32_t *h) {
    if (!p) return -1;
    ZRMPlayer *owner = zrm_p(p);
    AVPlayerItemVideoOutput *output = owner.output;
    if (!output) return -1;
    CVPixelBufferRef buffer = owner->pending;
    owner->pending = NULL;
    if (!buffer) {
        CMTime now = owner.item.currentTime;
        if (!zrm_time_numeric(now) || ![output hasNewPixelBufferForItemTime:now]) return 0;
        buffer = [output copyPixelBufferForItemTime:now itemTimeForDisplay:NULL];
        if (!buffer) return 0;
    }
    size_t width = zrm_cm.pb_width(buffer), height = zrm_cm.pb_height(buffer);
    if (!width || !height || width > UINT32_MAX / 4 || height > UINT32_MAX / 4) {
        CFRelease(buffer);
        return 0;
    }
    if (w) *w = (uint32_t)width;
    if (h) *h = (uint32_t)height;
    if (!out || (uint64_t)width * height * 4 > cap) {
        owner->pending = buffer;  // keep it for the retry with a bigger buffer
        return 2;
    }
    if (zrm_cm.pb_lock(buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        CFRelease(buffer);
        return 0;
    }
    const uint8_t *base = zrm_cm.pb_base(buffer);
    size_t stride = zrm_cm.pb_bytes_per_row(buffer);
    int ok = base && stride >= width * 4;
    if (ok) {
        for (size_t y = 0; y < height; y++) {
            const uint8_t *src = base + y * stride;
            uint8_t *dst = out + y * width * 4;
            for (size_t x = 0; x < width; x++) {
                // BGRA -> RGBA; video is opaque, so straight == premultiplied.
                dst[4 * x + 0] = src[4 * x + 2];
                dst[4 * x + 1] = src[4 * x + 1];
                dst[4 * x + 2] = src[4 * x + 0];
                dst[4 * x + 3] = 255;
            }
        }
    }
    zrm_cm.pb_unlock(buffer, kCVPixelBufferLock_ReadOnly);
    CFRelease(buffer);
    return ok ? 1 : 0;
}

ZRM_HIDDEN uint32_t zrm_loaded_images(void) {
    uint32_t bits = 0;
    uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (!name) continue;
        if (strstr(name, "/CoreMedia.framework/")) bits |= 1u << 0;
        if (strstr(name, "/CoreVideo.framework/")) bits |= 1u << 1;
        if (strstr(name, "/MediaPlayer.framework/")) bits |= 1u << 2;
    }
    return bits;
}
