// Short sounds with no wait: AVAudioPlayer holds the main thread for 10 to 30 ms at every play, so interface sounds go through one AVAudioEngine
// with voices that are always ready. Every call returns at once; the engine, its buffers and its restarts live on one serial queue.
#import <AVFoundation/AVFoundation.h>
#import <CoreAudio/CoreAudio.h>
#include <dlfcn.h>
#include <stdint.h>
#include <string.h>

static struct {
    Class engine, format, player, buffer, eq, effect, mixer;
    NSString *config_change_note;
    OSStatus (*ca_get_prop)(AudioObjectID, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32 *, void *);
    bool ready;
} g_sb_av;

static bool sb_ensure_av(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *av = dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_LAZY | RTLD_LOCAL);
        void *ca = dlopen("/System/Library/Frameworks/CoreAudio.framework/CoreAudio", RTLD_LAZY | RTLD_LOCAL);
        if (av) {
            g_sb_av.engine = NSClassFromString(@"AVAudioEngine");
            g_sb_av.format = NSClassFromString(@"AVAudioFormat");
            g_sb_av.player = NSClassFromString(@"AVAudioPlayerNode");
            g_sb_av.buffer = NSClassFromString(@"AVAudioPCMBuffer");
            g_sb_av.eq = NSClassFromString(@"AVAudioUnitEQ");
            g_sb_av.effect = NSClassFromString(@"AVAudioUnitEffect");
            g_sb_av.mixer = NSClassFromString(@"AVAudioMixerNode");
            NSString *__unsafe_unretained *np = (NSString *__unsafe_unretained *)dlsym(av, "AVAudioEngineConfigurationChangeNotification");
            g_sb_av.config_change_note = (np && *np) ? *np : @"AVAudioEngineConfigurationChangeNotification";
        }
        if (ca) g_sb_av.ca_get_prop = dlsym(ca, "AudioObjectGetPropertyData");
        g_sb_av.ready = g_sb_av.engine && g_sb_av.format && g_sb_av.player && g_sb_av.buffer && g_sb_av.eq && g_sb_av.effect && g_sb_av.mixer;
    });
    return g_sb_av.ready;
}

enum { VOICES = 10, SLOTS = 192, IDLE_S = 4 };
static const double kRate = 44100.0;

@interface ZRSoundBank : NSObject {
@public
    dispatch_queue_t queue;
    AVAudioEngine *engine;
    AVAudioFormat *format;
    AVAudioPlayerNode *voices[VOICES];
    AVAudioPCMBuffer *sounds[SLOTS];
    AVAudioUnitEQ *eq;
    id observer;
    uint32_t next;
    uint64_t plays;
    bool broken;  // could not start; tried again when the output changes
    bool closed;
}
@end
@implementation ZRSoundBank
@end

// The speakers of a Mac have no lows and a hole where a click has its body; headphones have neither, but sit in the ear all day.
static bool on_own_speakers(void) {
    if (!g_sb_av.ca_get_prop) return false;
    AudioObjectPropertyAddress at = { kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioDeviceID dev = 0;
    UInt32 size = sizeof dev;
    if (g_sb_av.ca_get_prop(kAudioObjectSystemObject, &at, 0, NULL, &size, &dev) != noErr || !dev) return false;
    UInt32 how = 0;
    size = sizeof how;
    at.mSelector = kAudioDevicePropertyTransportType;
    if (g_sb_av.ca_get_prop(dev, &at, 0, NULL, &size, &how) != noErr || how != kAudioDeviceTransportTypeBuiltIn) return false;
    UInt32 source = 0;
    size = sizeof source;
    at.mSelector = kAudioDevicePropertyDataSource;
    at.mScope = kAudioObjectPropertyScopeOutput;
    // Older Macs have the headphone jack as another source of the same device.
    if (g_sb_av.ca_get_prop(dev, &at, 0, NULL, &size, &source) != noErr) return true;
    return source != 'hdpn';
}

static void set_band(AVAudioUnitEQ *eq, NSUInteger i, AVAudioUnitEQFilterType type, float hz, float width, float gain) {
    AVAudioUnitEQFilterParameters *b = eq.bands[i];
    b.filterType = type;
    b.frequency = hz;
    b.bandwidth = width;
    b.gain = gain;
    b.bypass = NO;
}

static void tune(ZRSoundBank *b) {
    bool own = on_own_speakers();
    set_band(b->eq, 0, AVAudioUnitEQFilterTypeHighPass, 90, 0.5f, 0);
    set_band(b->eq, 1, AVAudioUnitEQFilterTypeLowPass, own ? 14000 : 12000, 0.5f, 0);
    if (own) set_band(b->eq, 2, AVAudioUnitEQFilterTypeParametric, 2800, 1.4f, 2.5f);
    else set_band(b->eq, 2, AVAudioUnitEQFilterTypeHighShelf, 8000, 0.5f, -1.5f);
}

// On the queue. The graph is made at the first sound, so a silent app opens no audio device.
static bool running(ZRSoundBank *b) {
    if (b->closed || b->broken) return false;
    @try {
        if (!b->engine) {
            if (!sb_ensure_av()) { b->broken = true; return false; }
            b->engine = [g_sb_av.engine new];
            b->eq = [[g_sb_av.eq alloc] initWithNumberOfBands:3];
            AudioComponentDescription d = { kAudioUnitType_Effect, kAudioUnitSubType_PeakLimiter, kAudioUnitManufacturer_Apple, 0, 0 };
            AVAudioUnitEffect *limit = [[g_sb_av.effect alloc] initWithAudioComponentDescription:d];
            AVAudioMixerNode *mix = [g_sb_av.mixer new];
            [b->engine attachNode:mix];
            [b->engine attachNode:b->eq];
            [b->engine attachNode:limit];
            for (int i = 0; i < VOICES; i++) {
                b->voices[i] = [g_sb_av.player new];
                [b->engine attachNode:b->voices[i]];
                [b->engine connect:b->voices[i] to:mix format:b->format];
            }
            [b->engine connect:mix to:b->eq format:b->format];
            [b->engine connect:b->eq to:limit format:b->format];
            [b->engine connect:limit to:b->engine.mainMixerNode format:b->format];
        }
        if (!b->engine.isRunning) {
            tune(b);
            [b->engine prepare];
            NSError *err = nil;
            if (![b->engine startAndReturnError:&err]) { b->broken = true; return false; }
            for (int i = 0; i < VOICES; i++) [b->voices[i] play];
        }
        return true;
    } @catch (NSException *e) {
        (void)e;
        b->broken = true;
        return false;
    }
}

uint64_t zmb_bank_new(void) {
    @autoreleasepool {
        if (!sb_ensure_av()) return 0;
        ZRSoundBank *b = [ZRSoundBank new];
        dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0);
        b->queue = dispatch_queue_create("dev.zrowui.sounds", attr);
        b->format = [[g_sb_av.format alloc] initStandardFormatWithSampleRate:kRate channels:2];
        __weak ZRSoundBank *weak = b;
        // Headphones went in or out: the engine has stopped itself.
        b->observer = [NSNotificationCenter.defaultCenter addObserverForName:g_sb_av.config_change_note object:nil queue:nil usingBlock:^(NSNotification *n) {
            ZRSoundBank *s = weak;
            if (!s) return;
            id from = n.object;
            dispatch_async(s->queue, ^{ if (from == s->engine) s->broken = false; });
        }];
        return (uint64_t)(uintptr_t)(__bridge_retained void *)b;
    }
}

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

// A 44-byte-header PCM16 WAV of 44.1 kHz, one or two channels. Copies it; 0 when it is taken.
int32_t zmb_bank_load(uint64_t bank, uint32_t slot, const uint8_t *wav, size_t len) {
    if (!bank || slot >= SLOTS || !wav || len <= 44 || memcmp(wav, "RIFF", 4) || memcmp(wav + 36, "data", 4)) return -1;
    uint16_t channels = rd16(wav + 22);
    if (rd16(wav + 20) != 1 || rd16(wav + 34) != 16 || channels < 1 || channels > 2 || rd32(wav + 24) != (uint32_t)kRate) return -2;
    size_t bytes = rd32(wav + 40);
    if (bytes > len - 44) bytes = len - 44;
    @autoreleasepool {
        ZRSoundBank *b = (__bridge ZRSoundBank *)(void *)(uintptr_t)bank;
        NSData *data = [NSData dataWithBytes:wav + 44 length:bytes];
        dispatch_async(b->queue, ^{
            if (b->closed) return;
            AVAudioFrameCount n = (AVAudioFrameCount)(data.length / (2u * channels));
            AVAudioPCMBuffer *buf = n ? [[g_sb_av.buffer alloc] initWithPCMFormat:b->format frameCapacity:n] : nil;
            if (!buf) return;
            buf.frameLength = n;
            const int16_t *in = data.bytes;
            for (AVAudioFrameCount i = 0; i < n; i++) {
                buf.floatChannelData[0][i] = in[i * channels] / 32768.0f;
                buf.floatChannelData[1][i] = in[i * channels + channels - 1u] / 32768.0f;
            }
            b->sounds[slot] = buf;
        });
        return 0;
    }
}

// `pan` from -1 to 1. A slot with nothing in it is silent.
void zmb_bank_play(uint64_t bank, uint32_t slot, float gain, float pan) {
    if (!bank || slot >= SLOTS || !(gain > 0.0f)) return;
    ZRSoundBank *b = (__bridge ZRSoundBank *)(void *)(uintptr_t)bank;
    dispatch_async(b->queue, ^{
        AVAudioPCMBuffer *buf = b->sounds[slot];
        if (!buf || !running(b)) return;
        AVAudioPlayerNode *v = b->voices[b->next++ % VOICES];
        uint64_t mine = ++b->plays;
        @try {
            v.volume = gain > 1.0f ? 1.0f : gain;
            v.pan = pan < -1.0f ? -1.0f : pan > 1.0f ? 1.0f : pan;
            [v scheduleBuffer:buf atTime:nil options:AVAudioPlayerNodeBufferInterrupts completionHandler:nil];
            if (!v.isPlaying) [v play];
        } @catch (NSException *e) { (void)e; }
        // An engine that runs keeps the audio device awake.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, IDLE_S * NSEC_PER_SEC), b->queue, ^{
            if (!b->closed && b->plays == mine) [b->engine pause];
        });
    });
}

// Waits for what was asked before. What has been played, for tests; -1 when the output could not be opened.
int64_t zmb_bank_plays(uint64_t bank) {
    if (!bank) return -1;
    ZRSoundBank *b = (__bridge ZRSoundBank *)(void *)(uintptr_t)bank;
    __block int64_t n = 0;
    dispatch_sync(b->queue, ^{ n = b->broken ? -1 : (int64_t)b->plays; });
    return n;
}

void zmb_bank_free(uint64_t bank) {
    if (!bank) return;
    ZRSoundBank *b = (__bridge_transfer ZRSoundBank *)(void *)(uintptr_t)bank;
    [NSNotificationCenter.defaultCenter removeObserver:b->observer];
    b->observer = nil;
    dispatch_sync(b->queue, ^{
        b->closed = true;
        [b->engine stop];
        b->engine = nil;
        for (int i = 0; i < SLOTS; i++) b->sounds[i] = nil;
    });
}
