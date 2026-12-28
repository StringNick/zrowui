// Live activities and widgets: the way to ZrowLiveApp.swift, which only an app with `mobile.live` or `mobile.widgets` in zrowui.pack.json has in it.
#import "zh_ios.h"

#if !ZH_LIVE
uint64_t zh_ios_live_caps(void) { return 0; }
bool zh_ios_live(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
void zh_ios_live_start(void) {}
bool zh_ios_live_tap(NSURL *url) { (void)url; return false; }
#else
@interface ZhLive : NSObject
@property (class, nonatomic, copy) void (^event)(NSString *json);
+ (void)start;
+ (void)show:(NSDictionary *)live done:(zh_answer)done;
+ (void)end:(NSString *)id_ keep:(double)keep done:(zh_answer)done;
+ (void)widget:(NSDictionary *)card done:(zh_answer)done;
@end

uint64_t zh_ios_live_caps(void) { return (ZH_LIVE & 1 ? ZH_CAN_LIVE : 0) | (ZH_LIVE & 2 ? ZH_CAN_WIDGETS : 0); }

static void tell(NSString *json) {
    NSData *d = [json dataUsingEncoding:NSUTF8StringEncoding];
    zh_push_system(d.bytes, d.length);
}

void zh_ios_live_start(void) {
    ZhLive.event = ^(NSString *json) { tell(json); };
    [ZhLive start];
}

// A tap opens the app with a link that no other app can send: its scheme is not registered.
bool zh_ios_live_tap(NSURL *url) {
    if (![url.scheme isEqualToString:@"zrowui-tap"]) return false;
    for (NSURLQueryItem *q in [NSURLComponents componentsWithURL:url resolvingAgainstBaseURL:NO].queryItems) if ([q.name isEqualToString:@"e"] && q.value) tell(q.value);
    return true;
}

bool zh_ios_live(NSString *op, NSDictionary *a, zh_answer done) {
    if ([op isEqualToString:@"LiveShow"]) { [ZhLive show:a[@"live"] done:done]; return true; }
    if ([op isEqualToString:@"LiveEnd"]) { [ZhLive end:a[@"id"] keep:[a[@"keep_s"] doubleValue] done:done]; return true; }
    if ([op isEqualToString:@"WidgetSet"]) { [ZhLive widget:a[@"card"] done:done]; return true; }
    return false;
}
#endif
