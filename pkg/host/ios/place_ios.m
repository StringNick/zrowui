// Where the device is: once, or while the app is on the screen.
#import "zh_ios.h"

#if !ZH_USE_PLACE
uint64_t zh_ios_place_caps(void) { return 0; }
bool zh_ios_place(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
#else
#import <CoreLocation/CoreLocation.h>

uint64_t zh_ios_place_caps(void) { return ZH_CAN_LOCATION; }

static CLLocationAccuracy accuracy(bool exact) { return exact && ZH_USE_EXACT_LOCATION ? kCLLocationAccuracyBest : kCLLocationAccuracyReduced; }

static NSDictionary *at(CLLocation *l) {
    return @{ @"latitude" : @(l.coordinate.latitude), @"longitude" : @(l.coordinate.longitude), @"within_m" : @(l.horizontalAccuracy), @"at_ms" : @((int64_t)(l.timestamp.timeIntervalSince1970 * 1000)) };
}

static CLLocation *good(NSArray<CLLocation *> *all) {
    // A negative radius means the place is not one.
    for (CLLocation *l in all.reverseObjectEnumerator) if (l.horizontalAccuracy >= 0) return l;
    return nil;
}

// Everything on the main thread, which has the run loop the system answers on. One of these for each place that is asked once, and one that watches.
@interface ZhPlace : NSObject <CLLocationManagerDelegate>
@property (nonatomic) CLLocationManager *manager;
@property (nonatomic, copy) zh_answer once;
@property (nonatomic) bool watching;
@end

static NSMutableSet<ZhPlace *> *g_once;  // nobody else holds them until the answer
static ZhPlace *g_watch;

@implementation ZhPlace
- (instancetype)initExact:(bool)exact {
    if (!(self = [super init])) return nil;
    self.manager = [CLLocationManager new];
    self.manager.desiredAccuracy = accuracy(exact);
    self.manager.delegate = self;
    return self;
}
- (void)end:(uint32_t)status with:(id)reply {
    zh_answer done = self.once;
    self.once = nil;
    [g_once removeObject:self];
    if (done) done(status, reply);
}
- (void)locationManager:(CLLocationManager *)m didUpdateLocations:(NSArray<CLLocation *> *)all {
    (void)m;
    CLLocation *l = good(all);
    if (self.watching) { if (l) zh_apple_event(@"Location", @{ @"at" : at(l) }); }
    else if (l) [self end:ZH_ANSWER_OK with:@{ @"Location" : @{ @"at" : at(l) } }];
}
- (void)locationManager:(CLLocationManager *)m didFailWithError:(NSError *)e {
    (void)m;
    // While it watches, "not known yet" is no end: it goes on looking. A permission that is gone is told as a change of the permission.
    if (self.watching) return;
    if ([e.domain isEqualToString:kCLErrorDomain] && e.code == kCLErrorDenied) [self end:ZH_ANSWER_DENIED with:nil];
    else [self end:ZH_ANSWER_FAILED with:@"the place is not known"];
}
- (void)away { [self.manager stopUpdatingLocation]; }
- (void)back { [self.manager startUpdatingLocation]; }
@end

bool zh_ios_place(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"Locate"]) {
        bool exact = [a[@"exact"] boolValue];
        zh_apple_when(@"Location", done, ^{
            ZhPlace *p = [[ZhPlace alloc] initExact:exact];
            p.once = done;
            if (!g_once) g_once = [NSMutableSet set];
            [g_once addObject:p];
            [p.manager requestLocation];
        });
        return true;
    }
    if ([op isEqualToString:@"WatchLocation"]) {
        bool exact = [a[@"exact"] boolValue];
        zh_apple_when(@"Location", done, ^{
            [g_watch away];
            if (g_watch) [NSNotificationCenter.defaultCenter removeObserver:g_watch];
            g_watch = [[ZhPlace alloc] initExact:exact];
            g_watch.watching = true;
            NSNotificationCenter *n = NSNotificationCenter.defaultCenter;
            [n addObserver:g_watch selector:@selector(away) name:UIApplicationDidEnterBackgroundNotification object:nil];
            [n addObserver:g_watch selector:@selector(back) name:UIApplicationWillEnterForegroundNotification object:nil];
            [g_watch back];
            done(ZH_ANSWER_OK, nil);
        });
        return true;
    }
    if ([op isEqualToString:@"StopLocation"]) {
        [g_watch away];
        if (g_watch) [NSNotificationCenter.defaultCenter removeObserver:g_watch];
        g_watch = nil;
        done(ZH_ANSWER_OK, nil);
        return true;
    }
    return false;
}
#endif
