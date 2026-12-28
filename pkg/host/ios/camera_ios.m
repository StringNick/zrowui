// The camera of `zrowui_ui.camera_view` (`HostAsk.CameraRun` and its like), and the one the scanner looks through.
#import "zh_ios.h"

#if !ZH_USE_CAMERA
uint64_t zh_ios_camera_caps(void) { return 0; }
bool zh_ios_camera(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
void zh_ios_camera_turned(void) {}
#else
#import <Accelerate/Accelerate.h>
#import <CoreVideo/CoreVideo.h>
#import <QuartzCore/QuartzCore.h>

static AVCaptureDevice *device_at(bool front) {
    return [AVCaptureDevice defaultDeviceWithDeviceType:AVCaptureDeviceTypeBuiltInWideAngleCamera mediaType:AVMediaTypeVideo position:front ? AVCaptureDevicePositionFront : AVCaptureDevicePositionBack];
}

// The simulator has no camera. Started with ZROWUI_TEST_CAMERA=1 it gets a test picture instead, which goes the same way as one of a camera.
static bool test_picture(void) {
#if TARGET_OS_SIMULATOR
    return getenv("ZROWUI_TEST_CAMERA") != NULL;
#else
    return false;
#endif
}

uint64_t zh_ios_camera_caps(void) { return test_picture() || device_at(false) || device_at(true) ? ZH_CAN_LIVE_CAMERA : 0; }

static const double LONGEST_ZOOM = 10;

@interface ZhCamera (Own)
@property (nonatomic, readonly) dispatch_queue_t queue;
@property (nonatomic, readonly) double zoomMax;
@property (nonatomic, readonly) bool hasTorch;
- (void)turn:(UIInterfaceOrientation)way;
- (void)photo:(zh_answer)done;
- (void)focusAt:(CGPoint)p in:(CGSize)box done:(zh_answer)done;
@end

@interface ZhCamera () <AVCaptureVideoDataOutputSampleBufferDelegate, AVCaptureMetadataOutputObjectsDelegate, AVCapturePhotoCaptureDelegate>
@end

@implementation ZhCamera {
    dispatch_queue_t _q;
    NSDictionary *_camera;
    UIInterfaceOrientation _way;
    AVCaptureDevice *_device;
    AVCaptureVideoDataOutput *_pictures;
    AVCaptureMetadataOutput *_codes;
    AVCapturePhotoOutput *_photos;
    AVCaptureDeviceRotationCoordinator *_level;
    NSMutableDictionary<NSNumber *, zh_answer> *_shots;
    NSString *_code;
    CFTimeInterval _codeAt;
    dispatch_source_t _test;
}

- (instancetype)init {
    if (!(self = [super init])) return nil;
    _q = dispatch_queue_create("zrowui.camera", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    _session = [AVCaptureSession new];
    _shots = [NSMutableDictionary dictionary];
    NSNotificationCenter *n = NSNotificationCenter.defaultCenter;
    [n addObserver:self selector:@selector(interrupted:) name:AVCaptureSessionWasInterruptedNotification object:_session];
    [n addObserver:self selector:@selector(resumed:) name:AVCaptureSessionInterruptionEndedNotification object:_session];
    [n addObserver:self selector:@selector(broke:) name:AVCaptureSessionRuntimeErrorNotification object:_session];
    [n addObserver:self selector:@selector(moved:) name:AVCaptureDeviceSubjectAreaDidChangeNotification object:nil];
    return self;
}

- (void)dealloc { [NSNotificationCenter.defaultCenter removeObserver:self]; }

- (void)say:(NSString *)why { if (self.onState) self.onState(why); }

- (void)run:(NSDictionary *)camera way:(UIInterfaceOrientation)way {
    dispatch_async(_q, ^{
        bool other = !self->_camera || ![self->_camera[@"side"] isEqual:camera[@"side"]];
        self->_camera = camera;
        self->_way = way;
        if (test_picture()) { [self runTest]; [self say:nil]; return; }
        if (other && ![self build]) { self->_camera = nil; [self say:@"Unavailable"]; return; }
        [self adjust];
        if (!self.session.running) [self.session startRunning];
        [self say:nil];
    });
}

- (void)stop {
    dispatch_async(_q, ^{
        self->_camera = nil;
        self->_code = nil;
        if (self->_test) { dispatch_source_cancel(self->_test); self->_test = nil; }
        if (self.session.running) [self.session stopRunning];
        for (zh_answer done in self->_shots.allValues) done(ZH_ANSWER_CANCELLED, nil);
        [self->_shots removeAllObjects];
    });
}

- (void)turn:(UIInterfaceOrientation)way { dispatch_async(_q, ^{ if (!self->_camera || way == self->_way) return; self->_way = way; [self adjust]; [self say:nil]; }); }

// ---- On the queue ----

- (bool)front { return [_camera[@"side"] isEqual:@"Front"]; }

- (bool)build {
    AVCaptureDevice *d = device_at(self.front);
    AVCaptureDeviceInput *in = d ? [AVCaptureDeviceInput deviceInputWithDevice:d error:NULL] : nil;
    AVCaptureSession *s = self.session;
    [s beginConfiguration];
    for (AVCaptureInput *old in s.inputs) [s removeInput:old];
    bool ok = in && [s canAddInput:in];
    if (ok) [s addInput:in];
    if (ok && !s.outputs.count) {
        // Photos as large as the camera makes them, pictures as large as the screen.
        if ([s canSetSessionPreset:AVCaptureSessionPresetPhoto]) s.sessionPreset = AVCaptureSessionPresetPhoto;
        if (self.onPicture) {
            _pictures = [AVCaptureVideoDataOutput new];
            _pictures.videoSettings = @{ (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA), (id)kCVPixelBufferMetalCompatibilityKey : @YES };
            [_pictures setSampleBufferDelegate:self queue:_q];
            if ([s canAddOutput:_pictures]) [s addOutput:_pictures];
            _photos = [AVCapturePhotoOutput new];
            if ([s canAddOutput:_photos]) [s addOutput:_photos];
        }
        _codes = [AVCaptureMetadataOutput new];
        [_codes setMetadataObjectsDelegate:self queue:_q];
        if ([s canAddOutput:_codes]) [s addOutput:_codes];
    }
    _device = ok ? d : nil;
    _level = ok ? [[AVCaptureDeviceRotationCoordinator alloc] initWithDevice:d previewLayer:nil] : nil;
    [s commitConfiguration];
    return ok;
}

- (void)adjust {
    AVCaptureConnection *c = [_pictures connectionWithMediaType:AVMediaTypeVideo];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    // The way the window stands and not the device: with the rotation locked these are two. The angles of the coordinator only know the device.
    if (c.supportsVideoOrientation) c.videoOrientation = (AVCaptureVideoOrientation)(_way ?: UIInterfaceOrientationPortrait);
#pragma clang diagnostic pop
    if (c.supportsVideoMirroring) { c.automaticallyAdjustsVideoMirroring = NO; c.videoMirrored = self.front; }
    bool codes = [_camera[@"codes"] boolValue] && [_codes.availableMetadataObjectTypes containsObject:AVMetadataObjectTypeQRCode];
    NSArray *types = codes ? @[ AVMetadataObjectTypeQRCode ] : @[];
    if (![_codes.metadataObjectTypes isEqual:types]) _codes.metadataObjectTypes = types;
    if (![_device lockForConfiguration:NULL]) return;
    _device.videoZoomFactor = MAX(_device.minAvailableVideoZoomFactor, MIN([_camera[@"zoom"] doubleValue], self.zoomMax));
    AVCaptureTorchMode light = [_camera[@"torch"] boolValue] ? AVCaptureTorchModeOn : AVCaptureTorchModeOff;
    if (_device.hasTorch && [_device isTorchModeSupported:light]) _device.torchMode = light;
    [_device unlockForConfiguration];
}

- (dispatch_queue_t)queue { return _q; }
- (double)zoomMax { return _device ? MIN(_device.maxAvailableVideoZoomFactor, LONGEST_ZOOM) : 1; }
- (bool)hasTorch { return _device.hasTorch; }

- (void)photo:(zh_answer)done {
    dispatch_async(_q, ^{
        AVCaptureConnection *c = [self->_photos connectionWithMediaType:AVMediaTypeVideo];
        if (!self->_camera || !self.session.running || !c.active) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
        CGFloat angle = self->_level.videoRotationAngleForHorizonLevelCapture;
        if ([c isVideoRotationAngleSupported:angle]) c.videoRotationAngle = angle;
        AVCapturePhotoSettings *s = [AVCapturePhotoSettings photoSettingsWithFormat:@{ AVVideoCodecKey : AVVideoCodecTypeJPEG }];
        self->_shots[@(s.uniqueID)] = done;
        [self->_photos capturePhotoWithSettings:s delegate:self];
    });
}

- (void)captureOutput:(AVCapturePhotoOutput *)o didFinishProcessingPhoto:(AVCapturePhoto *)photo error:(NSError *)e {
    (void)o;
    NSData *jpeg = e ? nil : photo.fileDataRepresentation;
    int64_t which = photo.resolvedSettings.uniqueID;
    dispatch_async(_q, ^{
        zh_answer done = self->_shots[@(which)];
        if (!done) return;
        [self->_shots removeObjectForKey:@(which)];
        NSURL *to = zh_apple_place(@"photo.jpg");
        NSError *no = e;
        if (jpeg && to && [jpeg writeToURL:to options:0 error:&no]) done(ZH_ANSWER_OK, @{ @"Files" : @{ @"files" : @[ zh_apple_file(to) ] } });
        else done(ZH_ANSWER_FAILED, no.localizedDescription ?: @"the camera gave no picture");
    });
}

- (void)focusAt:(CGPoint)p in:(CGSize)box done:(zh_answer)done {
    dispatch_async(_q, ^{
        NSDictionary *size = self->_pictures.videoSettings;
        double w = [size[(id)kCVPixelBufferWidthKey] doubleValue], h = [size[(id)kCVPixelBufferHeightKey] doubleValue];
        AVCaptureDevice *d = self->_device;
        bool can = d.focusPointOfInterestSupported || d.exposurePointOfInterestSupported;
        if (!self->_camera || !can || w <= 0 || h <= 0 || box.width <= 0 || box.height <= 0 || ![d lockForConfiguration:NULL]) { done(ZH_ANSWER_UNAVAILABLE, nil); return; }
        // The picture covers its box.
        double scale = MAX(box.width / w, box.height / h);
        CGRect at = CGRectMake((p.x - box.width / 2) / scale + w / 2 - 1, (p.y - box.height / 2) / scale + h / 2 - 1, 2, 2);
        CGRect r = [self->_pictures metadataOutputRectOfInterestForRect:at];
        CGPoint to = CGPointMake(MIN(MAX(CGRectGetMidX(r), 0), 1), MIN(MAX(CGRectGetMidY(r), 0), 1));
        if (d.focusPointOfInterestSupported && [d isFocusModeSupported:AVCaptureFocusModeAutoFocus]) { d.focusPointOfInterest = to; d.focusMode = AVCaptureFocusModeAutoFocus; }
        if (d.exposurePointOfInterestSupported && [d isExposureModeSupported:AVCaptureExposureModeContinuousAutoExposure]) {
            d.exposurePointOfInterest = to;
            d.exposureMode = AVCaptureExposureModeContinuousAutoExposure;
        }
        d.subjectAreaChangeMonitoringEnabled = YES;
        [d unlockForConfiguration];
        done(ZH_ANSWER_OK, nil);
    });
}

// What was tapped is not there any more: it looks for itself again.
- (void)moved:(NSNotification *)n {
    dispatch_async(_q, ^{
        AVCaptureDevice *d = self->_device;
        if (n.object != d || ![d lockForConfiguration:NULL]) return;
        CGPoint middle = CGPointMake(0.5, 0.5);
        if (d.focusPointOfInterestSupported) d.focusPointOfInterest = middle;
        if ([d isFocusModeSupported:AVCaptureFocusModeContinuousAutoFocus]) d.focusMode = AVCaptureFocusModeContinuousAutoFocus;
        if (d.exposurePointOfInterestSupported) { d.exposurePointOfInterest = middle; d.exposureMode = AVCaptureExposureModeContinuousAutoExposure; }
        d.subjectAreaChangeMonitoringEnabled = NO;
        [d unlockForConfiguration];
    });
}

- (void)interrupted:(NSNotification *)n { (void)n; dispatch_async(_q, ^{ if (self->_camera) [self say:@"Interrupted"]; }); }
- (void)resumed:(NSNotification *)n { (void)n; dispatch_async(_q, ^{ if (self->_camera) [self say:nil]; }); }
- (void)broke:(NSNotification *)n {
    NSError *e = n.userInfo[AVCaptureSessionErrorKey];
    dispatch_async(_q, ^{
        if (!self->_camera) return;
        if (e.code == AVErrorMediaServicesWereReset) { [self.session startRunning]; return; }
        NSLog(@"zrowui: the camera stopped: %@", e);
        self->_camera = nil;
        [self say:@"Failed"];
    });
}

- (void)captureOutput:(AVCaptureOutput *)o didOutputSampleBuffer:(CMSampleBufferRef)b fromConnection:(AVCaptureConnection *)c {
    (void)o; (void)c;
    CVPixelBufferRef picture = CMSampleBufferGetImageBuffer(b);
    if (picture && _camera && self.onPicture) self.onPicture(picture);
}

- (void)captureOutput:(AVCaptureOutput *)o didOutputMetadataObjects:(NSArray<__kindof AVMetadataObject *> *)found fromConnection:(AVCaptureConnection *)c {
    (void)o; (void)c;
    if (!_camera) return;
    for (AVMetadataObject *m in found) {
        NSString *s = [m isKindOfClass:AVMetadataMachineReadableCodeObject.class] ? ((AVMetadataMachineReadableCodeObject *)m).stringValue : nil;
        if (!s) continue;
        CFTimeInterval now = CACurrentMediaTime();
        bool same = [s isEqualToString:_code] && now - _codeAt < 2;
        _code = s;
        _codeAt = now;
        if (!same && self.onCode) self.onCode(s);
        return;
    }
}

// ---- The test picture ----

// Four colors in the corners, red at the top left, and a mark that goes round: it shows which way up it stands, whether it is mirrored and that it moves.
- (void)testPicture:(int)n {
    bool across = UIInterfaceOrientationIsLandscape(_way);
    size_t w = across ? 640 : 480, h = across ? 480 : 640;
    CVPixelBufferRef p = NULL;
    NSDictionary *how = @{ (id)kCVPixelBufferMetalCompatibilityKey : @YES, (id)kCVPixelBufferIOSurfacePropertiesKey : @{} };
    if (CVPixelBufferCreate(NULL, w, h, kCVPixelFormatType_32BGRA, (__bridge CFDictionaryRef)how, &p) != kCVReturnSuccess) return;
    CVPixelBufferLockBaseAddress(p, 0);
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
    CGContextRef c = CGBitmapContextCreate(CVPixelBufferGetBaseAddress(p), w, h, 8, CVPixelBufferGetBytesPerRow(p), rgb, kCGImageAlphaPremultipliedFirst | (uint32_t)kCGBitmapByteOrder32Little);
    CGContextTranslateCTM(c, 0, (CGFloat)h);
    CGContextScaleCTM(c, 1, -1);
    if (self.front) { CGContextTranslateCTM(c, (CGFloat)w, 0); CGContextScaleCTM(c, -1, 1); }
    const CGFloat colors[4][3] = { { 0.8, 0.2, 0.2 }, { 0.2, 0.7, 0.3 }, { 0.2, 0.4, 0.9 }, { 0.9, 0.7, 0.2 } };
    for (int i = 0; i < 4; i++) {
        CGContextSetRGBFillColor(c, colors[i][0], colors[i][1], colors[i][2], 1);
        CGContextFillRect(c, CGRectMake((i & 1) * w / 2.0, (i >> 1) * h / 2.0, w / 2.0, h / 2.0));
    }
    double turn = n / 30.0 * M_PI, r = 120;
    CGContextSetRGBFillColor(c, 1, 1, 1, 1);
    CGContextFillEllipseInRect(c, CGRectMake(w / 2.0 + cos(turn) * r - 24, h / 2.0 + sin(turn) * r - 24, 48, 48));
    CGContextRelease(c);
    CGColorSpaceRelease(rgb);
    CVPixelBufferUnlockBaseAddress(p, 0);
    if (self.onPicture) self.onPicture(p);
    CVPixelBufferRelease(p);
}

- (void)runTest {
    if (_test) return;
    __block int n = 0;
    _test = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, _q);
    dispatch_source_set_timer(_test, DISPATCH_TIME_NOW, NSEC_PER_SEC / 30, NSEC_PER_MSEC);
    __weak ZhCamera *me = self;
    dispatch_source_set_event_handler(_test, ^{ [me testPicture:n++]; });
    dispatch_resume(_test);
}
@end

// ---- The one of the app's view ----

static ZhCamera *g_camera;
static NSDictionary *g_wanted;   // main thread: what the app wants to run now
static bool g_held;
// On the queue of the camera.
static CVMetalTextureCacheRef g_textures;
static size_t g_w, g_h;
static int g_longest;
static NSString *g_said;

UIInterfaceOrientation zh_ios_way(void) {
    UIWindowScene *s = zh_ios_view().window.windowScene;
    return s ? s.interfaceOrientation : UIInterfaceOrientationPortrait;
}

static void drop_picture(zh_picture *p) {
    CFRelease(p->live[0]);
    CFRelease(p->live[1]);
}

// A small copy for a thread of the app that waits for one.
static void copy_frame(CVPixelBufferRef b) {
    if (!g_longest || !zh_wants_frame()) return;
    double scale = MIN(1, (double)g_longest / MAX(g_w, g_h));
    vImage_Buffer to = { .width = MAX(1, (vImagePixelCount)lround(g_w * scale)), .height = MAX(1, (vImagePixelCount)lround(g_h * scale)) };
    to.rowBytes = to.width * 4;
    to.data = malloc(to.rowBytes * to.height);
    CVPixelBufferLockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
    vImage_Buffer from = { .data = CVPixelBufferGetBaseAddress(b), .width = g_w, .height = g_h, .rowBytes = CVPixelBufferGetBytesPerRow(b) };
    const uint8_t rgba[4] = { 2, 1, 0, 3 };
    if (to.data && vImageScale_ARGB8888(&from, &to, NULL, kvImageNoFlags) == kvImageNoError && vImagePermuteChannels_ARGB8888(&to, &to, rgba, kvImageNoFlags) == kvImageNoError)
        zh_put_frame(to.data, (uint32_t)to.width, (uint32_t)to.height);
    CVPixelBufferUnlockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
    free(to.data);
}

static void say_running(void) {
    if (!g_w) return;
    NSString *now = [NSString stringWithFormat:@"%zu %zu %f %d", g_w, g_h, g_camera.zoomMax, g_camera.hasTorch];
    if ([now isEqualToString:g_said]) return;
    g_said = now;
    zh_apple_event(@"Camera", @{ @"state" : @{ @"Running" : @{ @"w" : @(g_w), @"h" : @(g_h), @"zoom_max" : @(g_camera.zoomMax), @"torch" : g_camera.hasTorch ? @YES : @NO } } });
}

static void show(CVPixelBufferRef b, id<MTLDevice> gpu) {
    if (!gpu) return;
    if (!g_textures && CVMetalTextureCacheCreate(NULL, NULL, gpu, NULL, &g_textures) != kCVReturnSuccess) return;
    size_t w = CVPixelBufferGetWidth(b), h = CVPixelBufferGetHeight(b);
    CVMetalTextureRef held = NULL;
    if (CVMetalTextureCacheCreateTextureFromImage(NULL, g_textures, b, NULL, MTLPixelFormatBGRA8Unorm, w, h, 0, &held) != kCVReturnSuccess) return;
    id<MTLTexture> t = CVMetalTextureGetTexture(held);
    if (!t) { CFRelease(held); return; }
    g_w = w;
    g_h = h;
    say_running();
    zh_picture p = { .live = { (void *)CFBridgingRetain(t), (void *)held }, .w = (uint32_t)w, .h = (uint32_t)h, .drop = drop_picture };
    zh_put_picture(&p);
    copy_frame(b);
}

static ZhCamera *the_camera(void) {
    if (g_camera) return g_camera;
    g_camera = [ZhCamera new];
    g_camera.onPicture = ^(CVPixelBufferRef b) {
        id<MTLDevice> gpu = ((CAMetalLayer *)zh_ios_view().layer).device;
        show(b, gpu);
    };
    g_camera.onCode = ^(NSString *s) { zh_apple_event(@"Code", @{ @"text" : s }); };
    g_camera.onState = ^(NSString *why) {
        // The first picture says that it runs, and how large it is.
        if (!why) { say_running(); return; }
        g_said = nil;
        zh_apple_event(@"Camera", @{ @"state" : @{ @"Stopped" : @{ @"why" : why } } });
    };
    return g_camera;
}

static void go(void) {
    if (!g_wanted || g_held) return;
    [the_camera() run:g_wanted way:zh_ios_way()];
}

static void halt(void) {
    ZhCamera *c = g_camera;
    [c stop];
    if (c) dispatch_async(c.queue, ^{
        g_w = g_h = 0;
        g_said = nil;
        if (g_textures) {
            CVMetalTextureCacheFlush(g_textures, 0);
            CFRelease(g_textures);
            g_textures = NULL;
        }
    });
}

void zh_ios_camera_hold(bool on) {
    g_held = on;
    if (on) halt(); else go();
}

void zh_ios_camera_turned(void) { if (g_wanted && !g_held) [g_camera turn:zh_ios_way()]; }

bool zh_ios_camera(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"CameraRun"]) {
        NSDictionary *want = a[@"camera"];
        g_wanted = want;
        if (!zh_ios_camera_caps()) { done(ZH_ANSWER_UNAVAILABLE, nil); return true; }
        zh_apple_when(@"Camera", done, ^{
            // The view may have left while the question was on the screen.
            if (g_wanted == want) {
                int longest = [want[@"frames"] intValue];
                dispatch_async(the_camera().queue, ^{ g_longest = longest; });
                go();
            }
            done(ZH_ANSWER_OK, nil);
        });
        return true;
    }
    if ([op isEqualToString:@"CameraStop"]) { g_wanted = nil; halt(); done(ZH_ANSWER_OK, nil); return true; }
    if ([op isEqualToString:@"CameraPhoto"]) { if (g_wanted && g_camera) [g_camera photo:done]; else done(ZH_ANSWER_UNAVAILABLE, nil); return true; }
    if ([op isEqualToString:@"CameraFocus"]) {
        CGPoint p = CGPointMake([a[@"x"] doubleValue], [a[@"y"] doubleValue]);
        if (g_wanted && g_camera) [g_camera focusAt:p in:CGSizeMake([a[@"w"] doubleValue], [a[@"h"] doubleValue]) done:done]; else done(ZH_ANSWER_UNAVAILABLE, nil);
        return true;
    }
    return false;
}
#endif
