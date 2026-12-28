// How the device is held and moved, and the steps of the person.
#import "zh_ios.h"

#if !ZH_USE_MOTION
uint64_t zh_ios_motion_caps(void) { return 0; }
bool zh_ios_motion(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
void zh_ios_motion_turned(void) {}
#else
#import <CoreMotion/CoreMotion.h>
#import <os/lock.h>

// The simulator has neither sensors nor steps. Started with ZROWUI_TEST_MOTION=1 it gets a movement that is always the same, which goes the same way as one
// of a hand, and a step every half second.
static bool made_up(void) {
#if TARGET_OS_SIMULATOR
    return getenv("ZROWUI_TEST_MOTION") != NULL;
#else
    return false;
#endif
}

static CMMotionManager *manager(void) {
    static CMMotionManager *m;
    if (!m) m = [CMMotionManager new];
    return m;
}

uint64_t zh_ios_motion_caps(void) {
    if (made_up()) return ZH_CAN_MOTION | ZH_CAN_STEPS;
    return (manager().deviceMotionAvailable ? ZH_CAN_MOTION : 0) | (CMPedometer.isStepCountingAvailable ? ZH_CAN_STEPS : 0);
}

// The readings come on a queue of their own. What the main thread changes under the lock they see at once: nothing is pushed after `StopMotion` is answered.
static os_unfair_lock g_lock = OS_UNFAIR_LOCK_INIT;
static uint32_t g_run, g_turn, g_steps_run;

static uint32_t g_hz;  // 0: nobody wants to know
static dispatch_source_t g_hand;
static bool g_away;

static uint32_t next(uint32_t *run) {
    os_unfair_lock_lock(&g_lock);
    uint32_t n = ++*run;
    os_unfair_lock_unlock(&g_lock);
    return n;
}

// ---- How it is held ----

static void read_out(uint32_t run, double at_s, const float *v, size_t n) {
    os_unfair_lock_lock(&g_lock);
    if (run == g_run) zh_motion_read(ZH_MOTION_APPLE, g_turn, (uint64_t)(at_s * 1e9), v, n);
    os_unfair_lock_unlock(&g_lock);
}

// Rocks to all sides, turns slowly against the clock and is pushed to the right and back: the numbers that Core Motion would have for it.
static void move_by_hand(uint32_t run, double t) {
    double pitch = 0.6 + 0.4 * sin(t), roll = 0.5 * sin(t * 1.7), yaw = 0.2 * t, dp = 0.4 * cos(t), dr = 0.85 * cos(t * 1.7), dy = 0.2;
    double cp = cos(pitch), sp = sin(pitch), cr = cos(roll), sr = sin(roll);
    double a = cos(yaw / 2), b = sin(yaw / 2), c = cos(roll / 2), d = sin(roll / 2), e = cos(pitch / 2), f = sin(pitch / 2);
    float q[4] = { (float)(a * c * f - b * d * e), (float)(a * d * e + b * c * f), (float)(b * c * e - a * d * f), (float)(a * c * e + b * d * f) };
    float v[17] = { (float)sr, (float)(-cr * sp), (float)(-cr * cp), (float)(-0.2 * sin(t * 3)), 0, 0,
                    (float)(dp - dy * sr), (float)(dr * cp + dy * cr * sp), (float)(-dr * sp + dy * cr * cp) };
    memcpy(v + 9, q, sizeof q);
    memcpy(v + 13, q, sizeof q);
    read_out(run, t, v, 17);
}

static void rest(void) {
    next(&g_run);
    if (g_hand) dispatch_source_cancel(g_hand);
    g_hand = nil;
    [manager() stopDeviceMotionUpdates];
}

static void go(void) {
    if (!g_hz || g_away) return;
    rest();
    uint32_t run = g_run;
    if (made_up()) {
        g_hand = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
        dispatch_source_set_timer(g_hand, DISPATCH_TIME_NOW, NSEC_PER_SEC / g_hz, 0);
        static double began;
        if (!began) began = CACurrentMediaTime();
        dispatch_source_set_event_handler(g_hand, ^{ move_by_hand(run, CACurrentMediaTime() - began); });
        dispatch_resume(g_hand);
        return;
    }
    static NSOperationQueue *q;
    if (!q) { q = [NSOperationQueue new]; q.maxConcurrentOperationCount = 1; }
    bool north = CMMotionManager.availableAttitudeReferenceFrames & CMAttitudeReferenceFrameXMagneticNorthZVertical;
    CMMotionManager *m = manager();
    m.deviceMotionUpdateInterval = 1.0 / g_hz;
    [m startDeviceMotionUpdatesUsingReferenceFrame:north ? CMAttitudeReferenceFrameXMagneticNorthZVertical : CMAttitudeReferenceFrameXArbitraryZVertical toQueue:q
                                       withHandler:^(CMDeviceMotion *d, NSError *e) {
        (void)e;
        if (!d) return;
        CMAcceleration g = d.gravity, u = d.userAcceleration;
        CMRotationRate r = d.rotationRate;
        CMQuaternion a = d.attitude.quaternion;
        float v[17] = { (float)g.x, (float)g.y, (float)g.z, (float)u.x, (float)u.y, (float)u.z, (float)r.x, (float)r.y, (float)r.z, (float)a.x, (float)a.y, (float)a.z, (float)a.w,
                        (float)a.x, (float)a.y, (float)a.z, (float)a.w };
        read_out(run, d.timestamp, v, north ? 17 : 13);
    }];
}

void zh_ios_motion_turned(void) {
    uint32_t turn = 0;
    // The landscape of the window has its name from where the home button is.
    switch (zh_ios_view().window.windowScene.interfaceOrientation) {
        case UIInterfaceOrientationLandscapeRight: turn = 1; break;
        case UIInterfaceOrientationPortraitUpsideDown: turn = 2; break;
        case UIInterfaceOrientationLandscapeLeft: turn = 3; break;
        default: break;
    }
    os_unfair_lock_lock(&g_lock);
    g_turn = turn;
    os_unfair_lock_unlock(&g_lock);
}

static void watch(uint32_t hz) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSNotificationCenter *n = NSNotificationCenter.defaultCenter;
        [n addObserverForName:UIApplicationDidEnterBackgroundNotification object:nil queue:nil usingBlock:^(NSNotification *x) { (void)x; g_away = true; rest(); }];
        [n addObserverForName:UIApplicationWillEnterForegroundNotification object:nil queue:nil usingBlock:^(NSNotification *x) { (void)x; g_away = false; go(); }];
        // From then on by the notices: while the app comes back its state is still that of the background.
        g_away = UIApplication.sharedApplication.applicationState == UIApplicationStateBackground;
    });
    rest();
    g_hz = zh_motion_begin(hz);
    go();
}

// ---- Steps ----

static CMPedometer *g_steps;
static dispatch_source_t g_walk;

static CMPedometer *asking(void) {
    static CMPedometer *p;
    if (!p) p = [CMPedometer new];
    return p;
}

NSString *zh_ios_motion_state(void) {
    if (!(zh_ios_motion_caps() & ZH_CAN_STEPS)) return @"Unavailable";
    switch (CMPedometer.authorizationStatus) {
        case CMAuthorizationStatusNotDetermined: return @"Unasked";
        case CMAuthorizationStatusAuthorized: return @"Allowed";
        case CMAuthorizationStatusRestricted: return @"Forbidden";
        default: return @"Blocked";
    }
}

// There is no call for the question alone: the first look at the steps brings it up, and is answered when the person has.
void zh_ios_motion_question(dispatch_block_t then) {
    NSDate *now = [NSDate date];
    [asking() queryPedometerDataFromDate:[now dateByAddingTimeInterval:-1] toDate:now withHandler:^(CMPedometerData *d, NSError *e) { (void)d; (void)e; then(); }];
}

static void stop_steps(void) {
    next(&g_steps_run);
    if (g_walk) dispatch_source_cancel(g_walk);
    g_walk = nil;
    [g_steps stopPedometerUpdates];
    g_steps = nil;
}

static void walked(uint32_t run, uint32_t count) {
    os_unfair_lock_lock(&g_lock);
    static uint32_t of, told;
    if (of != run) { of = run; told = 0; }
    if (run == g_steps_run && count > told) { told = count; zh_apple_event(@"Steps", @{ @"count" : @(count) }); }
    os_unfair_lock_unlock(&g_lock);
}

static void walk(uint32_t run) {
    NSDate *from = [NSDate date];
    if (made_up()) {
        g_walk = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_timer(g_walk, DISPATCH_TIME_NOW, NSEC_PER_SEC / 2, 0);
        dispatch_source_set_event_handler(g_walk, ^{ walked(run, (uint32_t)(-from.timeIntervalSinceNow * 2)); });
        dispatch_resume(g_walk);
        return;
    }
    g_steps = [CMPedometer new];
    [g_steps startPedometerUpdatesFromDate:from withHandler:^(CMPedometerData *d, NSError *e) { (void)e; if (d) walked(run, d.numberOfSteps.unsignedIntValue); }];
}

static void count(double from_ms, double until_ms, zh_answer done) {
    if (made_up()) { done(ZH_ANSWER_OK, @{ @"Steps" : @{ @"count" : @((uint32_t)MIN(MAX(until_ms - from_ms, 0) / 500, UINT32_MAX)) } }); return; }
    if (until_ms <= from_ms) { done(ZH_ANSWER_OK, @{ @"Steps" : @{ @"count" : @0 } }); return; }
    [asking() queryPedometerDataFromDate:[NSDate dateWithTimeIntervalSince1970:from_ms / 1000] toDate:[NSDate dateWithTimeIntervalSince1970:until_ms / 1000]
                            withHandler:^(CMPedometerData *d, NSError *e) {
        if (d) done(ZH_ANSWER_OK, @{ @"Steps" : @{ @"count" : @(d.numberOfSteps.unsignedIntValue) } });
        else done(ZH_ANSWER_FAILED, e.localizedDescription ?: @"the steps are not known");
    }];
}

bool zh_ios_motion(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"WatchMotion"]) { done(ZH_ANSWER_OK, nil); watch([a[@"hz"] unsignedIntValue]); return true; }
    if ([op isEqualToString:@"StopMotion"]) { rest(); g_hz = 0; done(ZH_ANSWER_OK, nil); return true; }
    if ([op isEqualToString:@"WatchSteps"]) {
        stop_steps();
        uint32_t run = g_steps_run;
        zh_apple_when(@"Motion", done, ^{
            // Another ask may have come while the question was on the screen.
            if (run != g_steps_run) { done(ZH_ANSWER_CANCELLED, nil); return; }
            walk(run);
            done(ZH_ANSWER_OK, nil);
        });
        return true;
    }
    if ([op isEqualToString:@"StopSteps"]) { stop_steps(); done(ZH_ANSWER_OK, nil); return true; }
    if ([op isEqualToString:@"CountSteps"]) {
        double from = [a[@"from_ms"] doubleValue], until = [a[@"until_ms"] doubleValue];
        zh_apple_when(@"Motion", done, ^{ count(from, until, done); });
        return true;
    }
    return false;
}
#endif
