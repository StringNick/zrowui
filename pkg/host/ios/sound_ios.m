// The microphone: into a file, or into words. One use at a time. It ends when the app leaves the screen, and what was taken till then is kept.
#import "zh_ios.h"

#if !ZH_USE_MICROPHONE
uint64_t zh_ios_sound_caps(void) { return 0; }
bool zh_ios_sound(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
#else
#import <AVFoundation/AVFoundation.h>
#if ZH_USE_SPEECH
#import <Speech/Speech.h>
#endif

// The simulator would listen to the room of whoever builds the app. Started with ZROWUI_TEST_SPEECH=<sound file> it hears that file and no microphone, and only on the device.
static NSString *test_speech(void) {
#if TARGET_OS_SIMULATOR
    return NSProcessInfo.processInfo.environment[@"ZROWUI_TEST_SPEECH"];
#else
    return nil;
#endif
}

uint64_t zh_ios_sound_caps(void) {
    if (!test_speech() && !AVAudioSession.sharedInstance.inputAvailable) return 0;
    uint64_t caps = ZH_CAN_RECORD_SOUND;
#if ZH_USE_SPEECH
    if ([SFSpeechRecognizer new]) caps |= ZH_CAN_SPEECH_TO_TEXT;
#endif
    return caps;
}

// What a meter shows: 0 is silence, 1 as loud as it gets. An ear hears in decibels too.
static double meter(double db) { return MAX(0, MIN(1, (db + 50) / 50)); }

static void say(NSString *what) { zh_apple_event(@"Sound", @{ @"state" : what }); }
static void say_level(double level, double seconds) { zh_apple_event(@"Sound", @{ @"state" : @{ @"Level" : @{ @"level" : @(level), @"seconds" : @(seconds) } } }); }

static bool open_session(NSError **e) {
    AVAudioSession *s = AVAudioSession.sharedInstance;
    return [s setCategory:AVAudioSessionCategoryRecord mode:AVAudioSessionModeDefault options:AVAudioSessionCategoryOptionAllowBluetoothHFP error:e] && [s setActive:YES error:e];
}

// Everything on the main thread; the sound itself is taken by the system.
@interface ZhSound : NSObject <AVAudioRecorderDelegate>
@property (nonatomic, copy) zh_answer done;
@property (nonatomic) AVAudioRecorder *recorder;
@property (nonatomic) double max_s;
@property (nonatomic) NSTimer *meterTimer;
#if ZH_USE_SPEECH
@property (nonatomic) AVAudioEngine *engine;
@property (nonatomic) SFSpeechRecognizer *listener;
@property (nonatomic) SFSpeechAudioBufferRecognitionRequest *request;
@property (nonatomic) SFSpeechRecognitionTask *task;
@property (nonatomic, copy) NSString *before;      // sentences that are settled
@property (nonatomic, copy) NSString *last;
@property (nonatomic) bool settled;                // `last` will not change any more
@property (nonatomic) NSTimer *quiet;
@property (nonatomic) CFTimeInterval begun;
#endif
@end

static ZhSound *g_sound;

@implementation ZhSound
- (instancetype)init {
    if (!(self = [super init])) return nil;
    NSNotificationCenter *n = NSNotificationCenter.defaultCenter;
    [n addObserver:self selector:@selector(interrupted:) name:AVAudioSessionInterruptionNotification object:nil];
    [n addObserver:self selector:@selector(away) name:UIApplicationDidEnterBackgroundNotification object:nil];
    return self;
}
- (void)dealloc { [NSNotificationCenter.defaultCenter removeObserver:self]; }

- (void)answer:(uint32_t)status with:(id)reply {
    zh_answer done = self.done;
    if (!done) return;
    self.done = nil;
    [self.meterTimer invalidate];
    if (g_sound == self) g_sound = nil;
    if (!test_speech()) [AVAudioSession.sharedInstance setActive:NO withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation error:NULL];
    done(status, reply);
}

- (void)away { [self end:true]; }

- (void)interrupted:(NSNotification *)n {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self.done) return;
        if ([n.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue] == AVAudioSessionInterruptionTypeBegan) {
            say(@"Interrupted");
            // Words are not taken up again in the middle; a file is.
            if (!self.recorder) [self end:true];
            else [self.recorder pause];
            return;
        }
        if (!self.recorder) return;
        NSError *e = nil;
        if (open_session(&e) && [self run]) say(@"Resumed");
        else [self end:true];
    });
}

// ---- Into a file ----

- (bool)run { return self.max_s > 0 ? [self.recorder recordForDuration:MAX(0.1, self.max_s - self.recorder.currentTime)] : [self.recorder record]; }

- (void)record {
    NSError *e = nil;
    NSURL *to = zh_apple_place(@"sound.m4a");
    NSDictionary *how = @{ AVFormatIDKey : @(kAudioFormatMPEG4AAC), AVSampleRateKey : @44100, AVNumberOfChannelsKey : @1, AVEncoderAudioQualityKey : @(AVAudioQualityHigh) };
    if (to && open_session(&e)) self.recorder = [[AVAudioRecorder alloc] initWithURL:to settings:how error:&e];
    self.recorder.delegate = self;
    self.recorder.meteringEnabled = YES;
    if (!self.recorder || ![self run]) {
        [self answer:ZH_ANSWER_FAILED with:e.localizedDescription ?: @"the microphone does not start"];
        return;
    }
    __weak ZhSound *me = self;
    self.meterTimer = [NSTimer scheduledTimerWithTimeInterval:1 / 15.0 repeats:YES block:^(NSTimer *t) {
        AVAudioRecorder *r = me.recorder;
        if (!r) { [t invalidate]; return; }
        if (!r.recording) return;
        [r updateMeters];
        say_level(meter([r averagePowerForChannel:0]), r.currentTime);
    }];
}

- (void)audioRecorderDidFinishRecording:(AVAudioRecorder *)r successfully:(BOOL)ok {
    if (ok) [self answer:ZH_ANSWER_OK with:@{ @"Files" : @{ @"files" : @[ zh_apple_file(r.url) ] } }];
    else [self answer:ZH_ANSWER_FAILED with:@"the recording broke off"];
}

- (void)end:(bool)keep {
    if (!self.done) return;
    // The answer lets go of the last one who holds it.
    __attribute__((objc_precise_lifetime)) ZhSound *hold = self;
    (void)hold;
    if (!keep) {
        [self answer:ZH_ANSWER_CANCELLED with:nil];
        [self.recorder stop];
        [self.recorder deleteRecording];
#if ZH_USE_SPEECH
        [self hush];
        [self.task cancel];
#endif
        return;
    }
    if (self.recorder) {
        [self.recorder stop];
        // After an interruption the system does not say that it has finished.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [self audioRecorderDidFinishRecording:self.recorder successfully:YES]; });
        return;
    }
#if ZH_USE_SPEECH
    [self hush];
    [self.request endAudio];
    // The last words may take a moment. Without them there is what was heard before.
    __weak ZhSound *me = self;
    self.quiet = [NSTimer scheduledTimerWithTimeInterval:3 repeats:NO block:^(NSTimer *t) { (void)t; [me heardAll]; }];
#endif
}

#if ZH_USE_SPEECH
// ---- Into words ----

- (void)hush {
    [self.quiet invalidate];
    if (!self.engine) return;
    [self.engine.inputNode removeTapOnBus:0];
    [self.engine stop];
    self.engine = nil;
}

- (NSString *)words { return !self.before.length ? self.last ?: @"" : !self.last.length ? self.before : [NSString stringWithFormat:@"%@ %@", self.before, self.last]; }

- (void)heardAll {
    [self hush];
    [self.task cancel];
    [self answer:ZH_ANSWER_OK with:@{ @"Text" : @{ @"text" : self.words } }];
}

- (void)take:(SFSpeechRecognitionResult *)r {
    NSString *now = r.bestTranscription.formattedString;
    // After a pause some versions of the system begin again with an empty line instead of going on.
    NSString *head = [self.last substringToIndex:MIN(self.last.length, 6)];
    if (self.settled && self.last.length && !(head.length && [now hasPrefix:head])) { self.before = self.words; self.last = @""; }
    if (now.length) self.last = now;
    self.settled = r.speechRecognitionMetadata != nil;
}

- (void)listen:(NSString *)language only:(bool)device max:(double)max_s {
    self.listener = language.length ? [[SFSpeechRecognizer alloc] initWithLocale:[NSLocale localeWithLocaleIdentifier:language]] : [SFSpeechRecognizer new];
    if (!self.listener.available || (device && !self.listener.supportsOnDeviceRecognition)) { [self answer:ZH_ANSWER_UNAVAILABLE with:nil]; return; }
    self.request = [SFSpeechAudioBufferRecognitionRequest new];
    self.request.shouldReportPartialResults = YES;
    self.request.requiresOnDeviceRecognition = self.listener.supportsOnDeviceRecognition;
    self.request.addsPunctuation = YES;
    self.request.taskHint = SFSpeechRecognitionTaskHintDictation;
    self.begun = CACurrentMediaTime();
    NSError *e = nil;
    if (![self hearInto:self.request error:&e]) { [self hush]; [self answer:ZH_ANSWER_FAILED with:e.localizedDescription ?: @"the microphone does not start"]; return; }
    __weak ZhSound *me = self;
    self.task = [self.listener recognitionTaskWithRequest:self.request resultHandler:^(SFSpeechRecognitionResult *r, NSError *wrong) {
        dispatch_async(dispatch_get_main_queue(), ^{
            ZhSound *s = me;
            if (!s.done) return;
            if (r) { [s take:r]; zh_apple_event(@"Heard", @{ @"text" : s.words }); }
            // An error with words before it is an end like any other, and that nothing was said is no error.
            bool nothing = [wrong.domain isEqualToString:@"kAFAssistantErrorDomain"] && wrong.code == 1110;
            if (r.final || (wrong && (nothing || s.words.length))) { [s heardAll]; return; }
            if (wrong) { [s hush]; [s answer:ZH_ANSWER_FAILED with:wrong.localizedDescription]; return; }
            if (!s.engine && !test_speech()) return;
            // Who has said something and is quiet now has finished.
            [s.quiet invalidate];
            s.quiet = [NSTimer scheduledTimerWithTimeInterval:2.5 repeats:NO block:^(NSTimer *t) { (void)t; [me end:true]; }];
        });
    }];
    if (max_s > 0) self.meterTimer = [NSTimer scheduledTimerWithTimeInterval:max_s repeats:NO block:^(NSTimer *t) { (void)t; [me end:true]; }];
}

- (bool)hearInto:(SFSpeechAudioBufferRecognitionRequest *)request error:(NSError **)e {
    CFTimeInterval begun = self.begun;
    __block CFTimeInterval told = 0;
    void (^took)(AVAudioPCMBuffer *) = ^(AVAudioPCMBuffer *b) {
        [request appendAudioPCMBuffer:b];
        CFTimeInterval now = CACurrentMediaTime();
        if (now - told < 1 / 15.0 || !b.floatChannelData || !b.frameLength) return;
        told = now;
        double sum = 0;
        for (AVAudioFrameCount i = 0; i < b.frameLength; i++) sum += (double)b.floatChannelData[0][i] * b.floatChannelData[0][i];
        say_level(meter(10 * log10(sum / b.frameLength + 1e-9)), now - begun);
    };
    if (test_speech()) {
        AVAudioFile *f = [[AVAudioFile alloc] initForReading:[NSURL fileURLWithPath:test_speech()] error:e];
        if (!f) return false;
        // As fast as somebody speaks.
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            while (f.framePosition < f.length) {
                AVAudioPCMBuffer *b = [[AVAudioPCMBuffer alloc] initWithPCMFormat:f.processingFormat frameCapacity:(AVAudioFrameCount)(f.processingFormat.sampleRate / 10)];
                if (![f readIntoBuffer:b error:NULL] || !b.frameLength) break;
                took(b);
                [NSThread sleepForTimeInterval:0.1];
            }
        });
        return true;
    }
    if (!open_session(e)) return false;
    self.engine = [AVAudioEngine new];
    AVAudioFormat *format = [self.engine.inputNode outputFormatForBus:0];
    if (format.sampleRate <= 0 || !format.channelCount) return false;
    [self.engine.inputNode installTapOnBus:0 bufferSize:1024 format:format block:^(AVAudioPCMBuffer *b, AVAudioTime *when) { (void)when; took(b); }];
    // Another microphone was plugged in: the engine has stopped.
    NSNotificationCenter *n = NSNotificationCenter.defaultCenter;
    [n addObserver:self selector:@selector(otherMicrophone:) name:AVAudioEngineConfigurationChangeNotification object:self.engine];
    return [self.engine startAndReturnError:e];
}

- (void)otherMicrophone:(NSNotification *)n {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!self.done || n.object != self.engine) return;
        [self hush];
        NSError *e = nil;
        if (![self hearInto:self.request error:&e]) [self end:true];
    });
}
#endif
@end

bool zh_ios_sound(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"StopSound"]) {
        bool some = g_sound != nil;
        [g_sound end:[a[@"keep"] boolValue]];
        done(ZH_ANSWER_OK, some ? nil : @"Missing");
        return true;
    }
    bool file = [op isEqualToString:@"RecordSound"];
    if (!file && ![op isEqualToString:@"Listen"]) return false;
    double max_s = [a[@"max_s"] doubleValue];
    zh_apple_when(@"Microphone", done, ^{
        if (file) {
            if (g_sound) { done(ZH_ANSWER_FAILED, @"the microphone is in use"); return; }
            // No room of anybody is recorded on a computer that builds the app.
            if (test_speech()) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
            g_sound = [ZhSound new];
            g_sound.done = done;
            g_sound.max_s = max_s;
            [g_sound record];
            return;
        }
#if ZH_USE_SPEECH
        zh_apple_when(@"Speech", done, ^{
            if (g_sound) { done(ZH_ANSWER_FAILED, @"the microphone is in use"); return; }
            g_sound = [ZhSound new];
            g_sound.done = done;
            [g_sound listen:a[@"language"] only:[a[@"device_only"] boolValue] || test_speech() max:max_s];
        });
#else
        done(ZH_ANSWER_UNAVAILABLE, nil);
#endif
    });
    return true;
}
#endif
