// The app, its one window, touches and frames on iOS. UIKit has the main thread, the app runs on its own (`zh_start_app`).
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#include "zh_ios.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// The library of the app: its `main`, and what a thread that Blood did not start has to call around it.
extern int32_t zrowui_app_main(void);
extern int32_t zapp_thread_enter(void);
extern void zapp_thread_leave(void);

@interface ZhView : UIView
@property (nonatomic) CAMetalLayer *metalLayer;
@property (nonatomic) CALayer *idleLayer;
@property (atomic) id<MTLDevice> gpuDevice;
@property (nonatomic) MTLPixelFormat layerFormat;
@property (nonatomic) BOOL layerFramebufferOnly;
@property (nonatomic) BOOL layerOpaque;
@property (atomic) double cachedPeriod;
@property (atomic) BOOL inBackground;
@property (atomic) BOOL ticking;
@property (atomic) BOOL parked;
@property (nonatomic) CADisplayLink *link;
@property (nonatomic) ZhTextInput *input;
@property (nonatomic) ZhAxTree *tree;
@property (nonatomic) NSMapTable<UITouch *, NSNumber *> *fingers;
@property (nonatomic) uint32_t nextFinger;
@property (nonatomic) CGFloat keyboard;
@property (nonatomic) BOOL asked;            // something reads the accessible tree
@property (nonatomic) BOOL opened;
@property (nonatomic) uint32_t animTicks;
- (void)onFrame:(CADisplayLink *)link;
- (void)ensureMetalLayer;
@end

@interface ZhController : UIViewController
@property (nonatomic) UIStatusBarStyle bars;
@end

// The way back: a finger that comes in from the left edge, sideways. `UIScreenEdgePanGestureRecognizer` goes by a mark of the touch that is not on
// one that a test sends.
@interface ZhBackPan : UIPanGestureRecognizer <UIGestureRecognizerDelegate>
@end
@implementation ZhBackPan
- (BOOL)gestureRecognizer:(UIGestureRecognizer *)g shouldReceiveTouch:(UITouch *)t { return [t locationInView:g.view].x <= 24; }
- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)g {
    CGPoint v = [(UIPanGestureRecognizer *)g velocityInView:g.view];
    return v.x > 0 && v.x > fabs(v.y);
}
@end

static ZhView *g_view;
static ZhController *g_controller;
static UIWindow *g_window;
static ZhBackPan *g_back;

UIView *zh_ios_view(void) { return g_view; }
id zh_ios_gpu_device(void) { return g_view.gpuDevice; }
ZhTextInput *zh_ios_input(void) { return g_view.input; }
UIViewController *zh_ios_controller(void) { return g_controller; }
UIViewController *zh_ios_front(void) {
    UIViewController *c = g_controller;
    while (c.presentedViewController && !c.presentedViewController.isBeingDismissed) c = c.presentedViewController;
    return c;
}

static uint64_t ns_of(NSTimeInterval t) { return (uint64_t)(t * 1e9); }
static void life(uint32_t what) { zh_push(0, ZH_EV_LIFE, &what, 1, NULL, 0, 0, NULL, 0); }

void zh_ios_put_screen(void) {
    ZhView *v = g_view;
    if (!v || v.bounds.size.width <= 0) return;
    CGFloat scale = (v.window ? v.window.screen : UIScreen.mainScreen).scale;
    zh_ios_camera_turned();
    zh_ios_motion_turned();
    UITraitCollection *t = v.traitCollection;
    UIEdgeInsets safe = v.safeAreaInsets;
    zh_screen_info s = {
        .w_px = (uint32_t)llround(v.bounds.size.width * scale), .h_px = (uint32_t)llround(v.bounds.size.height * scale), .scale = (float)scale,
        .safe = { (float)safe.top, (float)safe.right, (float)safe.bottom, (float)safe.left }, .keyboard = (float)v.keyboard,
        .text_scale = (float)([UIFontMetrics.defaultMetrics scaledValueForValue:100 compatibleWithTraitCollection:t] / 100),
        .flags = ZH_SCREEN_TOUCH,
    };
    if (t.userInterfaceStyle == UIUserInterfaceStyleDark) s.flags |= ZH_SCREEN_DARK;
    if (t.accessibilityContrast == UIAccessibilityContrastHigh) s.flags |= ZH_SCREEN_CONTRAST;
    if (t.legibilityWeight == UILegibilityWeightBold) s.flags |= ZH_SCREEN_BOLD_TEXT;
    if (UIAccessibilityIsReduceMotionEnabled()) s.flags |= ZH_SCREEN_REDUCED_MOTION;
    if (v.asked || UIAccessibilityIsVoiceOverRunning() || UIAccessibilityIsSwitchControlRunning()) s.flags |= ZH_SCREEN_AX_ON;
    if (t.layoutDirection == UITraitEnvironmentLayoutDirectionRightToLeft) s.flags |= ZH_SCREEN_RTL;
    zh_put_screen(ZH_FIRST, &s);
}

// ---- The view ----

@interface ZhDisplayLinkProxy : NSObject
@property (nonatomic, weak) ZhView *owner;
@end

@implementation ZhDisplayLinkProxy
- (void)onFrame:(CADisplayLink *)link {
    ZhView *o = self.owner;
    if (o) [o onFrame:link];
}
@end

static _Atomic uint64_t g_park_gen = 0;
static _Atomic uint32_t g_unpark_pending = 0;

static BOOL ios_idle_park_enabled(void) {
    static int s_enabled = -1;
    if (s_enabled < 0) {
        const char *env = getenv("ZROWUI_IOS_IDLE_PARK");
        s_enabled = (env && strcmp(env, "0") == 0) ? 0 : 1;
    }
    return s_enabled != 0;
}

@implementation ZhView

- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.multipleTouchEnabled = YES;
    self.layerFormat = MTLPixelFormatBGRA8Unorm;
    self.layerOpaque = YES;
    self.layerFramebufferOnly = YES;
    self.metalLayer = [CAMetalLayer layer];
    self.metalLayer.frame = self.bounds;
    self.metalLayer.opaque = YES;
    [self.layer insertSublayer:self.metalLayer atIndex:0];
    self.fingers = [NSMapTable strongToStrongObjectsMapTable];
    self.tree = [ZhAxTree new];
    self.input = [[ZhTextInput alloc] initWithFrame:self.bounds];
    self.input.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    self.input.userInteractionEnabled = NO;
    [self addSubview:self.input];
    NSNotificationCenter *c = NSNotificationCenter.defaultCenter;
    [c addObserver:self selector:@selector(keyboardMoves:) name:UIKeyboardWillChangeFrameNotification object:nil];
    [c addObserver:self selector:@selector(keyboardMoves:) name:UIKeyboardWillHideNotification object:nil];
    for (NSNotificationName n in @[ UIAccessibilityReduceMotionStatusDidChangeNotification, UIAccessibilityVoiceOverStatusDidChangeNotification,
                                    UIAccessibilitySwitchControlStatusDidChangeNotification ])
        [c addObserver:self selector:@selector(looksChanged) name:n object:nil];
    [self registerForTraitChanges:@[ UITraitUserInterfaceStyle.class, UITraitPreferredContentSizeCategory.class, UITraitLegibilityWeight.class, UITraitAccessibilityContrast.class,
                                     UITraitLayoutDirection.class ]
                       withAction:@selector(looksChanged)];
    return self;
}

- (void)looksChanged { zh_ios_put_screen(); }
- (void)safeAreaInsetsDidChange { [super safeAreaInsetsDidChange]; zh_ios_put_screen(); }

- (void)configureMetalLayer:(CAMetalLayer *)l {
    CGFloat scale = self.window ? self.window.screen.scale : (self.contentScaleFactor > 0 ? self.contentScaleFactor : UIScreen.mainScreen.scale);
    l.device = self.gpuDevice;
    l.pixelFormat = self.layerFormat;
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (srgb) {
        l.colorspace = srgb;
        CGColorSpaceRelease(srgb);
    }
    l.framebufferOnly = self.layerFramebufferOnly;
    l.maximumDrawableCount = 2;
    l.opaque = self.layerOpaque;
    l.presentsWithTransaction = NO;
    l.frame = self.bounds;
    l.contentsScale = scale;
    CGSize px = CGSizeMake(llround(self.bounds.size.width * scale), llround(self.bounds.size.height * scale));
    if (px.width >= 1 && px.height >= 1) l.drawableSize = px;
}

// Main thread only. Creates a fresh CAMetalLayer below any parked idleLayer so unpark never flashes black.
- (void)ensureMetalLayer {
    atomic_store(&g_unpark_pending, 0);
    if (self.metalLayer) return;
    if (!self.opened || self.inBackground || !self.gpuDevice) return;
    atomic_fetch_add(&g_park_gen, 1);
    CAMetalLayer *ml = [CAMetalLayer layer];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [self configureMetalLayer:ml];
    [self.layer insertSublayer:ml atIndex:0];
    [CATransaction commit];
    [CATransaction flush];
    self.metalLayer = ml;
    self.parked = NO;
    zh_put_surface(ZH_FIRST, (__bridge void *)ml, ZH_SURFACE_METAL);
}

- (void)layoutSubviews {
    [super layoutSubviews];
    if (self.opened && !self.inBackground && !self.metalLayer) [self ensureMetalLayer];
    CAMetalLayer *l = self.metalLayer;
    CGFloat scale = self.window ? self.window.screen.scale : 1;
    NSInteger maxHz = (self.window ? self.window.screen : UIScreen.mainScreen).maximumFramesPerSecond;
    self.cachedPeriod = maxHz > 0 ? 1.0 / (double)maxHz : 0.0;
    self.contentScaleFactor = scale;
    if (!l) {
        if (self.idleLayer) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            self.idleLayer.frame = self.bounds;
            self.idleLayer.contentsScale = scale;
            [CATransaction commit];
        }
        zh_ios_put_screen();
        return;
    }
    CGSize px = CGSizeMake(llround(self.bounds.size.width * scale), llround(self.bounds.size.height * scale));
    BOOL turned = self.opened && !CGSizeEqualToSize(l.drawableSize, px);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    l.frame = self.bounds;
    l.contentsScale = scale;
    if (px.width >= 1 && px.height >= 1) l.drawableSize = px;
    [CATransaction commit];
    zh_ios_put_screen();
    // The rotation shows the old and the new picture over each other: the new one has to be there when it begins.
    if (turned && !self.inBackground) zh_wait_presented(ZH_FIRST, (uint32_t)px.width, (uint32_t)px.height, 120);
}

- (void)keyboardMoves:(NSNotification *)n {
    if (self.opened && !self.inBackground && !self.metalLayer) [self ensureMetalLayer];
    CGRect to = [n.userInfo[UIKeyboardFrameEndUserInfoKey] CGRectValue];
    CGRect over = CGRectIntersection(self.bounds, [self convertRect:to fromCoordinateSpace:self.window.screen.coordinateSpace]);
    BOOL hides = [n.name isEqualToString:UIKeyboardWillHideNotification] || CGRectIsNull(over);
    // A keyboard that floats covers no edge.
    CGFloat covers = hides || CGRectGetMaxY(over) < CGRectGetMaxY(self.bounds) - 1 ? 0 : over.size.height;
    if (covers == self.keyboard) return;
    self.keyboard = covers;
    zh_ios_put_screen();
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self.link invalidate];
    self.link = nil;
}

- (void)onFrame:(CADisplayLink *)link {
    // Direct-to-Display 120 Hz ProMotion has a 2-VSync (~16.8 ms) presentation pipeline, which
    // needs 3 drawables during sustained >60 Hz animation. Wait for 3 consecutive DisplayLink ticks
    // (~25 ms) before promoting 2 -> 3 so 1-2 frame settles (e.g. layout/scroll_end on 30 Hz pages)
    // and 60 Hz screens stay at 2 drawables (-14 MB on 3x phones).
    if (self.animTicks < 3) {
        self.animTicks++;
        if (self.animTicks == 3) {
            NSInteger maxHz = (self.window ? self.window.screen : UIScreen.mainScreen).maximumFramesPerSecond;
            if (maxHz > 60) {
                CAMetalLayer *l = self.metalLayer;
                if (l && l.maximumDrawableCount < 3) {
                    [CATransaction begin];
                    [CATransaction setDisableActions:YES];
                    l.maximumDrawableCount = 3;
                    [CATransaction commit];
                }
            }
        }
    }
    zh_push_frame(ZH_FIRST, (float)(link.duration * 1000));
}

- (void)tick:(BOOL)on {
    self.ticking = on;
    if (on && self.opened && !self.inBackground && !self.metalLayer) [self ensureMetalLayer];
    if (!on) {
        self.animTicks = 0;
        if (self.opened) {
            CAMetalLayer *l = self.metalLayer;
            if (l && l.maximumDrawableCount > 2) {
                [CATransaction begin];
                [CATransaction setDisableActions:YES];
                l.maximumDrawableCount = 2;
                [CATransaction commit];
            }
        }
    }
    if (!self.link) {
        if (!on) return;
        ZhDisplayLinkProxy *proxy = [ZhDisplayLinkProxy new];
        proxy.owner = self;
        self.link = [CADisplayLink displayLinkWithTarget:proxy selector:@selector(onFrame:)];
        float hz = (float)(self.window ? self.window.screen : UIScreen.mainScreen).maximumFramesPerSecond;
        if (hz >= 60) self.link.preferredFrameRateRange = CAFrameRateRangeMake(hz >= 120 ? hz : 60, hz, hz);
        [self.link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    }
    self.link.paused = !on;
}

// ---- Fingers ----

- (void)give:(NSSet<UITouch *> *)touches as:(uint32_t)what {
    for (UITouch *t in touches) {
        NSNumber *id_ = [self.fingers objectForKey:t];
        if (!id_) {
            if (what != ZH_TOUCH_DOWN) continue;
            id_ = @(++self.nextFinger);
            [self.fingers setObject:id_ forKey:t];
        }
        CGPoint p = [t locationInView:self];
        CGFloat force = t.maximumPossibleForce > 0 ? t.force / t.maximumPossibleForce : 0;
        zh_push_touch(ZH_FIRST, what, id_.unsignedIntValue, (float)p.x, (float)p.y, (float)force, ns_of(t.timestamp));
        if (what == ZH_TOUCH_UP || what == ZH_TOUCH_CANCEL) [self.fingers removeObjectForKey:t];
    }
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event { (void)event; if (self.opened && !self.inBackground && !self.metalLayer) [self ensureMetalLayer]; [self give:touches as:ZH_TOUCH_DOWN]; }
- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event { (void)event; [self give:touches as:ZH_TOUCH_MOVE]; }
- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event { (void)event; [self give:touches as:ZH_TOUCH_UP]; }
- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event { (void)event; [self give:touches as:ZH_TOUCH_CANCEL]; }

- (void)goBack:(ZhBackPan *)pan {
    CGFloat w = MAX(self.bounds.size.width, 1), x = [pan translationInView:self].x;
    float at[3] = { (float)MIN(MAX(x / w, 0), 1), (float)x, 0 };
    uint32_t phase = ZH_BACK_PROGRESS;
    if (pan.state == UIGestureRecognizerStateBegan) phase = ZH_BACK_BEGIN;
    else if (pan.state == UIGestureRecognizerStateEnded) phase = at[0] > 0.4f || [pan velocityInView:self].x > 500 ? ZH_BACK_COMMIT : ZH_BACK_CANCEL;
    else if (pan.state != UIGestureRecognizerStateChanged) phase = ZH_BACK_CANCEL;
    zh_push(ZH_FIRST, ZH_EV_BACK, &phase, 1, at, 3, 0, NULL, 0);
}

// ---- Keys of a keyboard on a desk ----

- (BOOL)canBecomeFirstResponder { return YES; }
// What the field has not taken goes on to the system, which types it: taken here it would count as done.
- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event { if (self.opened && !self.inBackground && !self.metalLayer) [self ensureMetalLayer]; if (self.input.isFirstResponder || !zh_ios_keys(presses, YES, NO)) [super pressesBegan:presses withEvent:event]; }
- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event { if (self.input.isFirstResponder || !zh_ios_keys(presses, NO, NO)) [super pressesEnded:presses withEvent:event]; }

// ---- VoiceOver ----

- (BOOL)isAccessibilityElement { return NO; }
- (NSArray *)accessibilityElements {
    // Nobody walks the tree for nothing: from the first question on the app keeps it up to date.
    if (!self.asked) { self.asked = YES; zh_ios_put_screen(); }
    return [self.tree elementsIn:self];
}
- (NSInteger)accessibilityElementCount { return (NSInteger)self.accessibilityElements.count; }
- (id)accessibilityElementAtIndex:(NSInteger)i { NSArray *all = self.accessibilityElements; return i >= 0 && (NSUInteger)i < all.count ? all[(NSUInteger)i] : nil; }
- (NSInteger)indexOfAccessibilityElement:(id)e { return (NSInteger)[self.accessibilityElements indexOfObject:e]; }

@end

static NSString *key_name(UIKey *k) {
    switch (k.keyCode) {
        case UIKeyboardHIDUsageKeyboardReturnOrEnter: case UIKeyboardHIDUsageKeypadEnter: return @"Enter";
        case UIKeyboardHIDUsageKeyboardEscape: return @"Escape";
        case UIKeyboardHIDUsageKeyboardDeleteOrBackspace: return @"Backspace";
        case UIKeyboardHIDUsageKeyboardDeleteForward: return @"Delete";
        case UIKeyboardHIDUsageKeyboardTab: return @"Tab";
        case UIKeyboardHIDUsageKeyboardLeftArrow: return @"ArrowLeft";
        case UIKeyboardHIDUsageKeyboardRightArrow: return @"ArrowRight";
        case UIKeyboardHIDUsageKeyboardUpArrow: return @"ArrowUp";
        case UIKeyboardHIDUsageKeyboardDownArrow: return @"ArrowDown";
        case UIKeyboardHIDUsageKeyboardHome: return @"Home";
        case UIKeyboardHIDUsageKeyboardEnd: return @"End";
        case UIKeyboardHIDUsageKeyboardPageUp: return @"PageUp";
        case UIKeyboardHIDUsageKeyboardPageDown: return @"PageDown";
        default: return nil;
    }
}

BOOL zh_ios_keys(NSSet<UIPress *> *presses, BOOL down, BOOL typing) {
    BOOL all = presses.count > 0;
    for (UIPress *p in presses) {
        UIKey *k = p.key;
        NSString *name = k ? key_name(k) : nil;
        UIKeyModifierFlags f = k.modifierFlags;
        // Typed letters reach a field as text. With Command or Control they are a shortcut.
        BOOL chord = (f & (UIKeyModifierCommand | UIKeyModifierControl)) != 0;
        // Command+V goes to the system, which calls `paste:`: so it does not ask whether the app may read what was copied.
        if (typing && (f & UIKeyModifierCommand) && [k.charactersIgnoringModifiers.lowercaseString isEqualToString:@"v"]) { all = NO; continue; }
        if (k && !name && (!typing || chord) && k.charactersIgnoringModifiers.length) name = k.charactersIgnoringModifiers.lowercaseString;
        if (!name) { all = NO; continue; }
        uint32_t u[3] = { down, 0, 0 };
        if (f & UIKeyModifierShift) u[1] |= ZH_MOD_SHIFT;
        if (f & UIKeyModifierControl) u[1] |= ZH_MOD_CONTROL;
        if (f & UIKeyModifierAlternate) u[1] |= ZH_MOD_ALT;
        if (f & UIKeyModifierCommand) u[1] |= ZH_MOD_META;
        NSData *d = [name dataUsingEncoding:NSUTF8StringEncoding];
        zh_push(ZH_FIRST, ZH_EV_KEY, u, 3, NULL, 0, ns_of(p.timestamp), d.bytes, d.length);
    }
    return all;
}

@implementation ZhController
- (void)loadView { self.view = g_view; }
- (UIStatusBarStyle)preferredStatusBarStyle { return self.bars; }
- (UIInterfaceOrientationMask)supportedInterfaceOrientations { return UIInterfaceOrientationMaskAll; }
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeNone; }
@end

// ---- What Blood calls, on the thread of the app ----

static void on_main(dispatch_block_t work) { dispatch_async(dispatch_get_main_queue(), work); }

static void show_ground(uint32_t rgb) {
    CGFloat r = (rgb & 255u) / 255.0, g = ((rgb >> 8) & 255u) / 255.0, b = ((rgb >> 16) & 255u) / 255.0;
    UIColor *ground = [UIColor colorWithRed:r green:g blue:b alpha:1];
    // Do not set g_view.backgroundColor on a CAMetalLayer-backed UIView: UIKit flips
    // CAMetalLayer.opaque to NO, which disqualifies Direct-to-Display scanout.
    g_window.backgroundColor = ground;
    // Words of the status bar that can be read on the ground of the app.
    g_controller.bars = 0.299 * r + 0.587 * g + 0.114 * b < 0.5 ? UIStatusBarStyleLightContent : UIStatusBarStyleDarkContent;
    [g_controller setNeedsStatusBarAppearanceUpdate];
}

static void ios_ground(uint32_t win, uint32_t rgb) { (void)win; on_main(^{ show_ground(rgb); }); }

static int32_t ios_park(uint32_t win, uint64_t iosurface, uint32_t w, uint32_t h, uint32_t mode) {
    (void)win; (void)w; (void)h;
    if (mode == 3u) return ios_idle_park_enabled() ? 1 : 0;
    if (mode == 1u) {
        if (atomic_exchange(&g_unpark_pending, 1) != 0) return 1;
        dispatch_async(dispatch_get_main_queue(), ^{
            atomic_store(&g_unpark_pending, 0);
            if (g_view && g_view.opened && !g_view.inBackground) [g_view ensureMetalLayer];
        });
        return 1;
    }
    if (mode == 2u) {
        uint64_t gen = atomic_load(&g_park_gen);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!g_view || atomic_load(&g_park_gen) != gen || !g_view.metalLayer || !g_view.idleLayer) return;
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            CALayer *old = g_view.idleLayer;
            g_view.idleLayer = nil;
            old.contents = nil;
            [old removeFromSuperlayer];
            [CATransaction commit];
            [CATransaction flush];
        });
        return 1;
    }
    if (mode == 0u) {
        if (!iosurface) return 0;
        IOSurfaceRef surf = (IOSurfaceRef)(uintptr_t)iosurface;
        uint64_t gen = atomic_load(&g_park_gen);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!g_view || atomic_load(&g_park_gen) != gen || !g_view.opened || g_view.inBackground || g_view.ticking || !g_view.metalLayer) {
                CFRelease(surf);
                // Guarantee the app thread receives a live CAMetalLayer because it already released the previous one.
                if (g_view && g_view.opened && !g_view.inBackground) {
                    if (g_view.metalLayer) zh_put_surface(ZH_FIRST, (__bridge void *)g_view.metalLayer, ZH_SURFACE_METAL);
                    else [g_view ensureMetalLayer];
                }
                return;
            }
            CAMetalLayer *ml = g_view.metalLayer;
            CALayer *il = g_view.idleLayer ? g_view.idleLayer : [CALayer layer];
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            il.opaque = g_view.layerOpaque;
            il.frame = g_view.bounds;
            il.contentsScale = ml.contentsScale;
            il.contents = (__bridge id)surf;
            if (!il.superlayer) [g_view.layer insertSublayer:il above:ml];
            [ml removeFromSuperlayer];
            g_view.metalLayer = nil;
            g_view.idleLayer = il;
            g_view.parked = YES;
            [CATransaction commit];
            [CATransaction flush];
            CFRelease(surf);
        });
        return 1;
    }
    return 0;
}

static int32_t ios_open(uint32_t win, const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device) {
    (void)title; (void)w; (void)h;
    __block int32_t rc = ZH_UNAVAILABLE;
    void (^work)(void) = ^{
        if (g_view.opened) return;
        g_view.gpuDevice = gpu_device ? (__bridge id<MTLDevice>)gpu_device : MTLCreateSystemDefaultDevice();
        g_view.layerFormat = MTLPixelFormatBGRA8Unorm;
        g_view.layerFramebufferOnly = (flags & 1u) == 0;
        g_view.layerOpaque = YES;
        g_view.inBackground = (UIApplication.sharedApplication.applicationState == UIApplicationStateBackground);
        if (!g_view.metalLayer) {
            g_view.metalLayer = [CAMetalLayer layer];
            [g_view.layer insertSublayer:g_view.metalLayer atIndex:0];
        }
        [g_view configureMetalLayer:g_view.metalLayer];
        show_ground(bg_rgb);
        g_view.opened = YES;
        if (!g_view.inBackground) zh_put_surface(win, (__bridge void *)g_view.metalLayer, ZH_SURFACE_METAL);
        rc = ZH_OK;
    };
    if (NSThread.isMainThread) work();
    else dispatch_sync(dispatch_get_main_queue(), work);
    return rc;
}

// The app may open its window again: a benchmark does it for each of its scenarios.
static void ios_close(uint32_t win) {
    (void)win;
    void (^work)(void) = ^{
        atomic_fetch_add(&g_park_gen, 1);
        atomic_store(&g_unpark_pending, 0);
        g_view.opened = NO;
        g_view.parked = NO;
        [g_view tick:NO];
        if (g_view.idleLayer) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            CALayer *old = g_view.idleLayer;
            g_view.idleLayer = nil;
            old.contents = nil;
            [old removeFromSuperlayer];
            [CATransaction commit];
        }
    };
    if (NSThread.isMainThread) work();
    else dispatch_sync(dispatch_get_main_queue(), work);
}

static void ios_frames(uint32_t win, int on) { (void)win; on_main(^{ [g_view tick:on != 0]; }); }

static void ios_editor(uint32_t win, const zh_editor *e) {
    (void)win;
    zh_editor copy = *e;
    NSData *text = [NSData dataWithBytes:e->text length:e->text_len];
    on_main(^{
        zh_editor now = copy;
        now.text = text.bytes;
        [g_view.input takeEditor:&now];
    });
}

static void ios_back(uint32_t win, int on) { (void)win; on_main(^{ g_back.enabled = on != 0; }); }

static void ios_ax(uint32_t win, const uint8_t *packed, size_t len, const uint32_t *dropped, size_t dropped_count, int layout_changed, uint32_t focus_index, uint32_t focus_generation) {
    (void)win; (void)dropped; (void)dropped_count; (void)focus_index; (void)focus_generation;
    NSData *d = [NSData dataWithBytes:packed length:len];
    on_main(^{
        [g_view.tree takePacked:d];
        if (layout_changed) UIAccessibilityPostNotification(UIAccessibilityLayoutChangedNotification, nil);
    });
}

static zh_system g_ios = {
    .open = ios_open, .close = ios_close, .frames = ios_frames, .editor = ios_editor, .back = ios_back, .ground = ios_ground, .ax = ios_ax, .ask = zh_apple_ask, .info = zh_apple_info,
    .park = ios_park,
};

// ---- The app ----

static void app_ended(int32_t code) {
    // Nothing would be left on the screen but its ground.
    NSLog(@"zrowui: the app ended with %d", code);
    exit(code ? 1 : 0);
}

static void take_links(NSSet<UIOpenURLContext *> *urls) {
    BOOL any = NO;
    for (UIOpenURLContext *c in urls) {
        if (zh_ios_live_tap(c.URL)) continue;
        NSData *d = [NSJSONSerialization dataWithJSONObject:@{ @"Link" : @{ @"url" : c.URL.absoluteString } } options:0 error:NULL];
        zh_push_system(d.bytes, d.length);
        any = YES;
    }
    if (any && g_view && g_view.opened && !g_view.inBackground && !g_view.metalLayer) [g_view ensureMetalLayer];
}

// The app starts with its window. A button of a notice and a message from a server start it without one; the window comes later or never.
static void start_app(void) {
    static BOOL started;
    if (started) return;
    started = YES;
    g_ios.uses = zh_apple_uses();
    g_ios.caps = zh_apple_caps() | ZH_CAN_SOFT_KEYBOARD | ZH_CAN_LINKS | ZH_CAN_EDIT_MENU;
    zh_register(&g_ios);
    zh_start_app(zrowui_app_main, zapp_thread_enter, zapp_thread_leave, app_ended);
}

@interface ZhScene : UIResponder <UIWindowSceneDelegate>
@property (nonatomic) UIWindow *window;
@end

@implementation ZhScene
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
    (void)session;
    if (g_window || ![scene isKindOfClass:UIWindowScene.class]) return;
    UIWindowScene *ws = (UIWindowScene *)scene;
    g_window = self.window = [[UIWindow alloc] initWithWindowScene:ws];
    g_window.rootViewController = g_controller;
    [g_window makeKeyAndVisible];
    [g_view becomeFirstResponder];
    [g_view layoutIfNeeded];
    zh_ios_put_screen();
    take_links(options.URLContexts);
    start_app();
}
- (void)scene:(UIScene *)scene openURLContexts:(NSSet<UIOpenURLContext *> *)urls { (void)scene; take_links(urls); }
// From one side to the other nothing of the view changes, but the camera and the motion are turned.
- (void)windowScene:(UIWindowScene *)scene didUpdateCoordinateSpace:(id<UICoordinateSpace>)before interfaceOrientation:(UIInterfaceOrientation)way traitCollection:(UITraitCollection *)traits {
    (void)scene; (void)before; (void)way; (void)traits;
    zh_ios_put_screen();
}
- (void)sceneDidBecomeActive:(UIScene *)scene { (void)scene; life(ZH_LIFE_ACTIVE); zh_apple_permission_look(); }
- (void)sceneWillResignActive:(UIScene *)scene { (void)scene; life(ZH_LIFE_INACTIVE); }
- (void)sceneDidEnterBackground:(UIScene *)scene {
    (void)scene;
    g_view.inBackground = YES;
    life(ZH_LIFE_BACKGROUND);
    // Work for the GPU from here on would end the process. The app has also heard of the background when this comes back.
    if (g_view.opened) zh_take_surface(ZH_FIRST, 2000);
}
- (void)sceneWillEnterForeground:(UIScene *)scene {
    (void)scene;
    g_view.inBackground = NO;
    life(ZH_LIFE_FOREGROUND);
    zh_ios_put_screen();
    if (g_view.opened) {
        if (g_view.metalLayer) zh_put_surface(ZH_FIRST, (__bridge void *)g_view.metalLayer, ZH_SURFACE_METAL);
        else [g_view ensureMetalLayer];
    }
}
@end

@interface ZhAppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation ZhAppDelegate
- (BOOL)application:(UIApplication *)app didFinishLaunchingWithOptions:(NSDictionary *)options {
    (void)options;
    zh_apple_notices_start();
    zh_ios_live_start();
    g_view = [[ZhView alloc] initWithFrame:UIScreen.mainScreen.bounds];
    g_controller = [ZhController new];
    g_back = [[ZhBackPan alloc] initWithTarget:g_view action:@selector(goBack:)];
    g_back.delegate = g_back;
    g_back.maximumNumberOfTouches = 1;
    g_back.enabled = NO;
    [g_view addGestureRecognizer:g_back];
    zh_ios_put_screen();
    if (app.applicationState == UIApplicationStateBackground) start_app();
    return YES;
}
#if ZH_USE_PUSH
- (void)application:(UIApplication *)app didRegisterForRemoteNotificationsWithDeviceToken:(NSData *)token { (void)app; zh_apple_push_token(token); }
- (void)application:(UIApplication *)app didFailToRegisterForRemoteNotificationsWithError:(NSError *)e { (void)app; zh_apple_push_failed(e); }
- (void)application:(UIApplication *)app didReceiveRemoteNotification:(NSDictionary *)payload fetchCompletionHandler:(void (^)(UIBackgroundFetchResult))done {
    // One that is seen comes through the center of notices; this one only wakes the app (`content-available`).
    if (app.applicationState != UIApplicationStateActive || !payload[@"aps"][@"alert"]) zh_apple_push(payload, false);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ done(UIBackgroundFetchResultNewData); });
}
#endif
- (UISceneConfiguration *)application:(UIApplication *)app configurationForConnectingSceneSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
    (void)app; (void)options;
    UISceneConfiguration *c = [[UISceneConfiguration alloc] initWithName:nil sessionRole:session.role];
    c.delegateClass = ZhScene.class;
    return c;
}
- (void)applicationDidReceiveMemoryWarning:(UIApplication *)app { (void)app; life(ZH_LIFE_MEMORY_LOW); }
@end

int main(int argc, char **argv) {
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, NSStringFromClass(ZhAppDelegate.class)); }
}
