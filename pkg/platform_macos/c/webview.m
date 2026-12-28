// WebView v1 (docs/decisions/webview.md, W2-5): macOS WKWebView implementation.
// WebKit is NOT linked (`otool -L` on the native shared library never lists WebKit): WebKit is dlopen'd on first create and
// every class comes from `NSClassFromString` (`now_playing.m` pattern). `webkit_types.h` supplies
// protocol and selector types at compile time only. Main thread owns AppKit views; ARC enabled.
#import <Cocoa/Cocoa.h>
#import "webkit_types.h"
#include <CommonCrypto/CommonDigest.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <os/lock.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include "webview.h"
#include "window_internal.h"

static struct {
    int ok;
    Class webView;
    Class config;
    Class dataStore;
    Class contentCtrl;
    Class userScript;
    Class contentWorld;
    Class snapConfig;
} zrw_wk;

static void zrw_wk_bind_once(void *unused) {
    (void)unused;
    void *lib = dlopen("/System/Library/Frameworks/WebKit.framework/WebKit", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) return;
    zrw_wk.webView = NSClassFromString(@"WKWebView");
    zrw_wk.config = NSClassFromString(@"WKWebViewConfiguration");
    zrw_wk.dataStore = NSClassFromString(@"WKWebsiteDataStore");
    zrw_wk.contentCtrl = NSClassFromString(@"WKUserContentController");
    zrw_wk.userScript = NSClassFromString(@"WKUserScript");
    zrw_wk.contentWorld = NSClassFromString(@"WKContentWorld");
    zrw_wk.snapConfig = NSClassFromString(@"WKSnapshotConfiguration");
    __atomic_store_n(&zrw_wk.ok, (zrw_wk.webView && zrw_wk.config && zrw_wk.dataStore && zrw_wk.contentCtrl && zrw_wk.userScript && zrw_wk.contentWorld && zrw_wk.snapConfig) ? 1 : 0, __ATOMIC_RELEASE);
}

static int zrw_wk_bind(void) {
    static dispatch_once_t once;
    dispatch_once_f(&once, NULL, zrw_wk_bind_once);
    return __atomic_load_n(&zrw_wk.ok, __ATOMIC_ACQUIRE);
}

static NSString *str_of(const uint8_t *p, uint32_t len) {
    if (!p || len == 0) return @"";
    return [[NSString alloc] initWithBytes:p length:len encoding:NSUTF8StringEncoding] ?: @"";
}

static NSData *data_of(const uint8_t *p, uint32_t len) {
    if (!p || len == 0) return [NSData data];
    return [NSData dataWithBytes:p length:len];
}

static NSString *origin_of_security_origin(WKSecurityOrigin *so) {
    if (!so || so.protocol.length == 0 || [so.protocol isEqualToString:@"null"]) return @"null";
    NSString *scheme = so.protocol.lowercaseString;
    if ([scheme isEqualToString:@"about"] || [scheme isEqualToString:@"data"] || [scheme isEqualToString:@"file"]) return @"null";
    NSString *host = so.host.lowercaseString ?: @"";
    if (host.length == 0) return @"null";
    if (so.port > 0) {
        BOOL def = ([scheme isEqualToString:@"https"] && so.port == 443) || ([scheme isEqualToString:@"http"] && so.port == 80);
        if (!def) return [NSString stringWithFormat:@"%@://%@:%ld", scheme, host, (long)so.port];
    }
    return [NSString stringWithFormat:@"%@://%@", scheme, host];
}

static NSString *origin_of_url(NSURL *url) {
    if (!url || !url.scheme) return @"null";
    NSString *scheme = url.scheme.lowercaseString;
    if ([scheme isEqualToString:@"about"] || [scheme isEqualToString:@"data"] || [scheme isEqualToString:@"file"]) return @"null";
    NSString *host = url.host.lowercaseString ?: @"";
    if (host.length == 0) return @"null";
    NSNumber *port = url.port;
    if (port && port.integerValue > 0) {
        BOOL def = ([scheme isEqualToString:@"https"] && port.integerValue == 443) || ([scheme isEqualToString:@"http"] && port.integerValue == 80);
        if (!def) return [NSString stringWithFormat:@"%@://%@:%@", scheme, host, port];
    }
    return [NSString stringWithFormat:@"%@://%@", scheme, host];
}

static uint32_t nav_flags_of(WKWebView *wk, BOOL loading) {
    return (wk.canGoBack ? 1u : 0u) | (wk.canGoForward ? 2u : 0u) | (loading ? 4u : 0u);
}

static void run_main_sync(dispatch_block_t block) {
    if ([NSThread isMainThread]) block();
    else dispatch_sync(dispatch_get_main_queue(), block);
}

static void run_main_async(dispatch_block_t block) {
    if ([NSThread isMainThread]) block();
    else dispatch_async(dispatch_get_main_queue(), block);
}

// Clipped container view under ZrView in NSThemeFrame so scrolling off-screen clips without triggering WebKit relayout.
@interface ZrWebViewClipView : NSView
@end
@implementation ZrWebViewClipView
- (BOOL)isFlipped { return YES; }
@end

@interface ZrWebViewBridge : NSObject <WKNavigationDelegate, WKUIDelegate, WKURLSchemeHandler, WKScriptMessageHandlerWithReply> {
@public
    void *_table;
    zrw_webview_callbacks _cbs;
    uint32_t _index;
    uint32_t _gen;
    uint64_t _windowId;
    os_unfair_lock _lock;
    BOOL _alive;
    BOOL _kvoAttached;
    BOOL _terminated;
    uint32_t _lastSourceKind;
    NSString *_lastSource;
    NSString *_lastBaseUrl;
    NSMutableArray<NSDictionary *> *_lastHeaders;
    uint64_t _nextTaskId;
    NSMutableDictionary<NSNumber *, id<WKURLSchemeTask>> *_schemeTasks;
    ZrWebViewClipView *_clipView;
    WKWebView *_webView;
}
- (void)teardown;
- (void)loadKind:(uint32_t)kind source:(NSString *)source baseUrl:(NSString *)base headers:(NSArray<NSDictionary *> *)headers;
@end

static void *kKvoCtx = &kKvoCtx;

@implementation ZrWebViewBridge

- (instancetype)initWithTable:(void *)table callbacks:(zrw_webview_callbacks)cbs index:(uint32_t)idx gen:(uint32_t)gen windowId:(uint64_t)wid {
    self = [super init];
    if (self) {
        _table = table;
        _cbs = cbs;
        _index = idx;
        _gen = gen;
        _windowId = wid;
        _lock = OS_UNFAIR_LOCK_INIT;
        _alive = YES;
        _schemeTasks = [NSMutableDictionary dictionary];
        _lastHeaders = [NSMutableArray array];
    }
    return self;
}

- (BOOL)isAlive {
    os_unfair_lock_lock(&_lock);
    BOOL a = _alive;
    os_unfair_lock_unlock(&_lock);
    return a;
}

- (void)attachObservers {
    if (_kvoAttached || !_webView) return;
    [_webView addObserver:self forKeyPath:@"estimatedProgress" options:NSKeyValueObservingOptionNew context:kKvoCtx];
    [_webView addObserver:self forKeyPath:@"title" options:NSKeyValueObservingOptionNew context:kKvoCtx];
    [_webView addObserver:self forKeyPath:@"canGoBack" options:NSKeyValueObservingOptionNew context:kKvoCtx];
    [_webView addObserver:self forKeyPath:@"canGoForward" options:NSKeyValueObservingOptionNew context:kKvoCtx];
    _kvoAttached = YES;
}

- (void)detachObservers {
    if (!_kvoAttached || !_webView) return;
    _kvoAttached = NO;
    [_webView removeObserver:self forKeyPath:@"estimatedProgress" context:kKvoCtx];
    [_webView removeObserver:self forKeyPath:@"title" context:kKvoCtx];
    [_webView removeObserver:self forKeyPath:@"canGoBack" context:kKvoCtx];
    [_webView removeObserver:self forKeyPath:@"canGoForward" context:kKvoCtx];
}

- (void)teardown {
    os_unfair_lock_lock(&_lock);
    if (!_alive) {
        os_unfair_lock_unlock(&_lock);
        return;
    }
    _alive = NO;
    void *tbl = _table;
    _table = NULL;
    os_unfair_lock_unlock(&_lock);
    (void)tbl;

    [self detachObservers];
    for (id<WKURLSchemeTask> t in [_schemeTasks allValues]) {
        @try {
            [t didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorCancelled userInfo:nil]];
        } @catch (NSException *ex) { (void)ex; }
    }
    [_schemeTasks removeAllObjects];
    _webView.navigationDelegate = nil;
    _webView.UIDelegate = nil;
    [_webView.configuration.userContentController removeAllScriptMessageHandlers];
    [_webView stopLoading];
    [_webView removeFromSuperview];
    [_clipView removeFromSuperview];
    _webView = nil;
    _clipView = nil;
}

- (void)dealloc {
    [self detachObservers];
}

- (void)emitUrlEventKind:(uint32_t)kind url:(NSString *)urlStr loading:(BOOL)loading {
    if (![self isAlive] || !_cbs.on_event) return;
    NSData *d = [(urlStr ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    _cbs.on_event(_table, _index, _gen, kind, nav_flags_of(_webView, loading), 0, 0, loading ? 0.0 : 1.0, d.bytes, (uint32_t)d.length);
}

- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object change:(NSDictionary<NSKeyValueChangeKey, id> *)change context:(void *)ctx {
    if (ctx != kKvoCtx || object != _webView || ![self isAlive]) {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:ctx];
        return;
    }
    if ([keyPath isEqualToString:@"estimatedProgress"]) {
        double p = _webView.estimatedProgress;
        if (_cbs.on_event) _cbs.on_event(_table, _index, _gen, 4 /* progress */, nav_flags_of(_webView, _webView.isLoading), 0, 0, p, NULL, 0);
    } else if ([keyPath isEqualToString:@"title"]) {
        NSString *t = _webView.title ?: @"";
        NSData *d = [t dataUsingEncoding:NSUTF8StringEncoding];
        if (_cbs.on_event) _cbs.on_event(_table, _index, _gen, 7 /* title */, 0, 0, 0, 0, d.bytes, (uint32_t)d.length);
    } else if ([keyPath isEqualToString:@"canGoBack"] || [keyPath isEqualToString:@"canGoForward"]) {
        [self emitUrlEventKind:5 /* navigation */ url:_webView.URL.absoluteString loading:_webView.isLoading];
    }
}

- (void)loadKind:(uint32_t)kind source:(NSString *)source baseUrl:(NSString *)base headers:(NSArray<NSDictionary *> *)headers {
    if (![self isAlive] || !_webView) return;
    _terminated = NO;
    _lastSourceKind = kind;
    _lastSource = [source copy] ?: @"";
    _lastBaseUrl = [base copy] ?: @"";
    [_lastHeaders setArray:headers ?: @[]];

    if (kind == 1 /* uri */ || kind == 3 /* asset */) {
        NSString *urlStr = kind == 3 ? [NSString stringWithFormat:@"app://app/%@", [source stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"/"]]] : source;
        NSURL *u = [NSURL URLWithString:urlStr];
        if (!u) return;
        NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:u];
        for (NSDictionary *pair in _lastHeaders) {
            NSString *k = pair[@"name"];
            NSString *v = pair[@"value"];
            if (k && v) [req setValue:v forHTTPHeaderField:k];
        }
        [_webView loadRequest:req];
    } else if (kind == 2 /* html */) {
        NSURL *baseUrl = (base.length > 0) ? [NSURL URLWithString:base] : [NSURL URLWithString:@"about:blank"];
        [_webView loadHTMLString:(source ?: @"") baseURL:baseUrl];
    }
}

// ---- WKNavigationDelegate ----

- (void)webView:(WKWebView *)webView decidePolicyForNavigationAction:(WKNavigationAction *)action decisionHandler:(void (^)(WKNavigationActionPolicy))handler {
    (void)webView;
    if (![self isAlive]) {
        handler(WKNavigationActionPolicyCancel);
        return;
    }
    NSString *urlStr = action.request.URL.absoluteString ?: @"";
    NSData *d = [urlStr dataUsingEncoding:NSUTF8StringEncoding];
    BOOL isMain = action.targetFrame ? action.targetFrame.isMainFrame : YES;
    int ok = _cbs.check_nav ? _cbs.check_nav(_table, _index, _gen, d.bytes, (uint32_t)d.length, isMain ? 1u : 0u, 0u) : 0;
    handler(ok ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}

- (void)webView:(WKWebView *)webView didStartProvisionalNavigation:(WKNavigation *)navigation {
    (void)navigation;
    [self emitUrlEventKind:1 /* load_start */ url:webView.URL.absoluteString loading:YES];
}

- (void)webView:(WKWebView *)webView didCommitNavigation:(WKNavigation *)navigation {
    (void)navigation;
    [self emitUrlEventKind:5 /* navigation */ url:webView.URL.absoluteString loading:YES];
}

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation {
    (void)navigation;
    [self emitUrlEventKind:5 /* navigation */ url:webView.URL.absoluteString loading:NO];
    [self emitUrlEventKind:2 /* load */ url:webView.URL.absoluteString loading:NO];
}

- (void)emitErrorEvent:(NSError *)error url:(NSString *)urlStr {
    if (![self isAlive]) return;
    if ([error.domain isEqualToString:NSURLErrorDomain] && error.code == NSURLErrorCancelled) return;
    uint32_t code = (uint32_t)error.code;
    NSString *msg = error.localizedDescription ?: @"load error";
    NSData *ud = [(urlStr ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    NSData *md = [msg dataUsingEncoding:NSUTF8StringEncoding];
    NSMutableData *pkt = [NSMutableData dataWithCapacity:12 + ud.length + md.length];
    uint32_t ulen = (uint32_t)ud.length;
    uint32_t mlen = (uint32_t)md.length;
    [pkt appendBytes:&code length:4];
    [pkt appendBytes:&ulen length:4];
    [pkt appendBytes:&mlen length:4];
    if (ud.length) [pkt appendData:ud];
    if (md.length) [pkt appendData:md];
    if (_cbs.on_event) _cbs.on_event(_table, _index, _gen, 3 /* load_error */, nav_flags_of(_webView, NO), code, 0, 0, pkt.bytes, (uint32_t)pkt.length);
}

- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)navigation;
    NSURL *failedUrl = error.userInfo[NSURLErrorFailingURLErrorKey];
    NSString *badUrl = failedUrl.absoluteString ?: webView.URL.absoluteString;
    [self emitErrorEvent:error url:badUrl];
}

- (void)webView:(WKWebView *)webView didFailNavigation:(WKNavigation *)navigation withError:(NSError *)error {
    (void)navigation;
    NSURL *failedUrl = error.userInfo[NSURLErrorFailingURLErrorKey];
    NSString *badUrl = failedUrl.absoluteString ?: webView.URL.absoluteString;
    [self emitErrorEvent:error url:badUrl];
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView *)webView {
    (void)webView;
    if (![self isAlive]) return;
    _terminated = YES;
    if (_cbs.on_terminated) _cbs.on_terminated(_table, _index, _gen, 1);
}

// ---- WKUIDelegate ----

- (WKWebView *)webView:(WKWebView *)webView createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration forNavigationAction:(WKNavigationAction *)action windowFeatures:(WKWindowFeatures *)windowFeatures {
    (void)webView; (void)configuration; (void)windowFeatures;
    if (![self isAlive]) return nil;
    NSString *urlStr = action.request.URL.absoluteString ?: @"";
    NSData *d = [urlStr dataUsingEncoding:NSUTF8StringEncoding];
    if (_cbs.check_nav) (void)_cbs.check_nav(_table, _index, _gen, d.bytes, (uint32_t)d.length, 1u, 1u /* is_popup */);
    return nil; // Popups never create unmanaged extra WKWebViews inside zrowui; policy handles block vs external.
}

// ---- WKURLSchemeHandler (`app://`) ----

- (void)webView:(WKWebView *)webView startURLSchemeTask:(id<WKURLSchemeTask>)task {
    (void)webView;
    if (![self isAlive]) {
        [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorCancelled userInfo:nil]];
        return;
    }
    NSURL *url = task.request.URL;
    NSString *scheme = url.scheme.lowercaseString ?: @"";
    if (![scheme isEqualToString:@"app"]) {
        [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorUnsupportedURL userInfo:nil]];
        return;
    }
    uint64_t reqId = ++_nextTaskId;
    _schemeTasks[@(reqId)] = task;
    NSString *urlStr = url.absoluteString ?: @"";
    NSData *d = [urlStr dataUsingEncoding:NSUTF8StringEncoding];
    if (_cbs.on_event) _cbs.on_event(_table, _index, _gen, 11 /* asset_request */, 0, 0, reqId, 0, d.bytes, (uint32_t)d.length);
}

- (void)webView:(WKWebView *)webView stopURLSchemeTask:(id<WKURLSchemeTask>)task {
    (void)webView;
    NSArray<NSNumber *> *keys = [_schemeTasks allKeys];
    for (NSNumber *k in keys) {
        if (_schemeTasks[k] == task) [_schemeTasks removeObjectForKey:k];
    }
}

// ---- WKScriptMessageHandlerWithReply (`window.zrowui.postMessage`) ----

- (void)userContentController:(WKUserContentController *)ucc didReceiveScriptMessage:(WKScriptMessage *)message replyHandler:(void (^)(id _Nullable reply, NSString * _Nullable errorMessage))replyHandler {
    (void)ucc;
    if (![self isAlive]) {
        replyHandler(nil, @"webview destroyed");
        return;
    }
    if (![message.body isKindOfClass:[NSString class]]) {
        replyHandler(nil, @"bridge message must be a JSON string");
        return;
    }
    NSData *jsonData = [(NSString *)message.body dataUsingEncoding:NSUTF8StringEncoding];
    if (!jsonData) {
        replyHandler(nil, @"invalid UTF-8 JSON");
        return;
    }
    if (jsonData.length > 1048576u) {
        replyHandler(nil, @"bridge message exceeds 1 MiB limit");
        return;
    }
    NSString *origin = origin_of_security_origin(message.frameInfo.securityOrigin);
    NSData *origData = [origin dataUsingEncoding:NSUTF8StringEncoding];
    int ok = _cbs.on_message ? _cbs.on_message(_table, _index, _gen, origData.bytes, (uint32_t)origData.length, jsonData.bytes, (uint32_t)jsonData.length) : 0;
    if (ok) replyHandler(@YES, nil);
    else replyHandler(nil, @"bridge message rejected by allow.bridge origin or queue full");
}

@end

static NSString *bridge_bootstrap_js(void) {
    return @"(() => {"
        @"if (window.zrowui) return;"
        @"const ls = new Set();"
        @"const _stringify = JSON.stringify;"
        @"const _add = Set.prototype.add;"
        @"const _del = Set.prototype.delete;"
        @"const _forEach = Set.prototype.forEach;"
        @"const _call = Function.prototype.call;"
        @"const _handler = window.webkit.messageHandlers.zrowui;"
        @"const _post = _handler.postMessage;"
        @"const _create = Object.create;"
        @"const _freeze = Object.freeze;"
        @"const _def = Object.defineProperty;"
        @"const api = _freeze({"
        @"  postMessage(data) {"
        @"    const raw = _stringify(data === undefined ? null : data);"
        @"    if (typeof raw !== 'string') return Promise.reject(new TypeError('not JSON'));"
        @"    return _call.call(_post, _handler, raw);"
        @"  },"
        @"  onMessage(fn) {"
        @"    if (typeof fn !== 'function') throw new TypeError('listener must be a function');"
        @"    _call.call(_add, ls, fn);"
        @"    return () => _call.call(_del, ls, fn);"
        @"  },"
        @"  _dispatch(v) {"
        @"    const copy = _create(null);"
        @"    let n = 0;"
        @"    _call.call(_forEach, ls, (fn) => { copy[n++] = fn; });"
        @"    for (let i = 0; i < n; i++) { try { copy[i](v); } catch {} }"
        @"  }"
        @"});"
        @"_def(window, 'zrowui', { value: api, writable: false, configurable: false, enumerable: true });"
        @"})();";
}

static NSUUID *uuid_for_profile_name(NSString *name) {
    NSData *d = [name dataUsingEncoding:NSUTF8StringEncoding];
    uint8_t digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(d.bytes, (CC_LONG)d.length, digest);
    digest[6] = (uint8_t)((digest[6] & 0x0f) | 0x50);
    digest[8] = (uint8_t)((digest[8] & 0x3f) | 0x80);
    return [[NSUUID alloc] initWithUUIDBytes:digest];
}

ZRW_WV_HIDDEN int zrw_webview_create(const zrw_webview_create_params *params, zrw_webview_handle **out) {
    if (!params || !out) return 3;
    *out = NULL;
    if (!zrw_wk_bind()) return 1; // unavailable

    __block ZrWebViewBridge *bridge = nil;
    __block int rc = 0;
    run_main_sync(^{
        @autoreleasepool {
            ZrWebViewBridge *b = [[ZrWebViewBridge alloc] initWithTable:params->table callbacks:params->callbacks index:params->slot_index gen:params->slot_generation windowId:params->window_id];
            WKWebViewConfiguration *cfg = [[zrw_wk.config alloc] init];
            if (params->profile_kind == 1) {
                cfg.websiteDataStore = [zrw_wk.dataStore performSelector:@selector(nonPersistentDataStore)];
            } else if (params->profile_kind == 2 && params->profile_name_len > 0) {
                if (@available(macOS 14.0, *)) {
                    NSUUID *uid = uuid_for_profile_name(str_of(params->profile_name, params->profile_name_len));
                    SEL sel = @selector(dataStoreForIdentifier:);
                    if ([zrw_wk.dataStore respondsToSelector:sel]) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
                        cfg.websiteDataStore = [zrw_wk.dataStore performSelector:sel withObject:uid];
#pragma clang diagnostic pop
                    }
                }
            }
            if (!cfg.websiteDataStore) {
                cfg.websiteDataStore = [zrw_wk.dataStore performSelector:@selector(defaultDataStore)];
            }

            cfg.defaultWebpagePreferences.allowsContentJavaScript = (params->flags & 1u) != 0;

            WKUserContentController *ucc = [[zrw_wk.contentCtrl alloc] init];
            WKContentWorld *world = [zrw_wk.contentWorld performSelector:@selector(pageWorld)];
            [ucc addScriptMessageHandlerWithReply:b contentWorld:world name:@"zrowui"];
            WKUserScript *boot = [[zrw_wk.userScript alloc] initWithSource:bridge_bootstrap_js() injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES];
            [ucc addUserScript:boot];
            if (params->script_before && params->script_before_len > 0) {
                WKUserScript *s0 = [[zrw_wk.userScript alloc] initWithSource:str_of(params->script_before, params->script_before_len) injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES];
                [ucc addUserScript:s0];
            }
            if (params->script_after && params->script_after_len > 0) {
                WKUserScript *s1 = [[zrw_wk.userScript alloc] initWithSource:str_of(params->script_after, params->script_after_len) injectionTime:WKUserScriptInjectionTimeAtDocumentEnd forMainFrameOnly:YES];
                [ucc addUserScript:s1];
            }
            cfg.userContentController = ucc;
            [cfg setURLSchemeHandler:b forURLScheme:@"app"];

            ZrWebViewClipView *clip = [[ZrWebViewClipView alloc] initWithFrame:NSZeroRect];
            clip.wantsLayer = YES;
            clip.layer.masksToBounds = YES;
            clip.hidden = YES;

            WKWebView *wk = [[zrw_wk.webView alloc] initWithFrame:NSMakeRect(0, 0, 1, 1) configuration:cfg];
            wk.navigationDelegate = b;
            wk.UIDelegate = b;
            wk.allowsMagnification = (params->flags & 4u) != 0;
            wk.allowsBackForwardNavigationGestures = (params->flags & 8u) != 0;
            if (params->user_agent && params->user_agent_len > 0) wk.customUserAgent = str_of(params->user_agent, params->user_agent_len);
            if (params->zoom > 0) wk.pageZoom = params->zoom;
            if (@available(macOS 13.3, *)) {
                if ((params->flags & 2u) != 0 && [wk respondsToSelector:@selector(setInspectable:)]) wk.inspectable = YES;
            }
            [wk setValue:@NO forKey:@"drawsBackground"]; // transparent background under Metal hole unless page sets one

            [clip addSubview:wk];
            NSView *parent = nil;
            NSView *metalView = zw_webview_window_parent(params->window_id, &parent);
            if (parent && metalView) {
                [parent addSubview:clip positioned:NSWindowBelow relativeTo:metalView];
            }

            b->_clipView = clip;
            b->_webView = wk;
            [b attachObservers];

            NSMutableArray *hdrs = [NSMutableArray arrayWithCapacity:params->header_count];
            for (uint32_t i = 0; i < params->header_count; i++) {
                [hdrs addObject:@{
                    @"name": str_of(params->headers[i].name, params->headers[i].name_len),
                    @"value": str_of(params->headers[i].value, params->headers[i].value_len),
                }];
            }
            [b loadKind:params->source_kind source:str_of(params->source, params->source_len) baseUrl:str_of(params->base_url, params->base_url_len) headers:hdrs];
            bridge = b;
        }
    });
    if (rc != 0 || !bridge) return rc ? rc : 2;
    *out = (zrw_webview_handle *)CFBridgingRetain(bridge);
    return 0;
}

ZRW_WV_HIDDEN void zrw_webview_destroy(zrw_webview_handle *h, uint64_t window_id) {
    if (!h) return;
    (void)window_id;
    ZrWebViewBridge *b = (__bridge_transfer ZrWebViewBridge *)h;
    run_main_async(^{
        @autoreleasepool {
            [b teardown];
        }
    });
}

ZRW_WV_HIDDEN int zrw_webview_load(zrw_webview_handle *h, uint32_t source_kind, const uint8_t *source, uint32_t source_len, const uint8_t *base_url, uint32_t base_url_len, const zrw_webview_header *headers, uint32_t header_count) {
    if (!h) return 2;
    ZrWebViewBridge *b = (__bridge ZrWebViewBridge *)h;
    NSString *src = str_of(source, source_len);
    NSString *base = str_of(base_url, base_url_len);
    NSMutableArray *hdrs = [NSMutableArray arrayWithCapacity:header_count];
    for (uint32_t i = 0; i < header_count; i++) {
        [hdrs addObject:@{
            @"name": str_of(headers[i].name, headers[i].name_len),
            @"value": str_of(headers[i].value, headers[i].value_len),
        }];
    }
    run_main_async(^{
        @autoreleasepool {
            [b loadKind:source_kind source:src baseUrl:base headers:hdrs];
        }
    });
    return 0;
}

static NSString *serialize_eval_result(id result, NSError *__autoreleasing *err) {
    if (!result || result == NSNull.null) return @"null";
    NSData *d = [NSJSONSerialization dataWithJSONObject:result options:NSJSONWritingFragmentsAllowed error:err];
    if (!d) return nil;
    return [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
}

ZRW_WV_HIDDEN int zrw_webview_command(zrw_webview_handle *h, uint32_t cmd, uint64_t request_id, double fval, const uint8_t *bytes, uint32_t len, const uint8_t *origin, uint32_t origin_len) {
    if (!h) return 2;
    ZrWebViewBridge *b = (__bridge ZrWebViewBridge *)h;
    NSData *payload = data_of(bytes, len);
    NSString *origStr = str_of(origin, origin_len);
    run_main_async(^{
        @autoreleasepool {
            if (![b isAlive] || !b->_webView) return;
            WKWebView *wk = b->_webView;
            switch (cmd) {
            case 2: // reload
                if (b->_terminated && b->_lastSourceKind == 2 /* html */) {
                    [b loadKind:b->_lastSourceKind source:b->_lastSource baseUrl:b->_lastBaseUrl headers:b->_lastHeaders];
                } else {
                    b->_terminated = NO;
                    [wk reload];
                }
                break;
            case 3: [wk stopLoading]; break;
            case 4: if (wk.canGoBack) [wk goBack]; break;
            case 5: if (wk.canGoForward) [wk goForward]; break;
            case 6: { // eval
                NSString *script = [[NSString alloc] initWithData:payload encoding:NSUTF8StringEncoding] ?: @"";
                WKContentWorld *world = [zrw_wk.contentWorld performSelector:@selector(pageWorld)];
                NSString *wrapper = @"const __r = await (0, eval)(code); return JSON.stringify(__r === undefined ? null : __r);";
                [wk callAsyncJavaScript:wrapper arguments:@{@"code": script} inFrame:nil inContentWorld:world completionHandler:^(id result, NSError *err) {
                    if (![b isAlive]) return;
                    if (!err) {
                        NSString *json = [result isKindOfClass:[NSString class]] ? result : @"null";
                        NSData *jd = [json dataUsingEncoding:NSUTF8StringEncoding];
                        if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 9 /* evaluate_reply */, 0, 1 /* ok */, request_id, 0, jd.bytes, (uint32_t)jd.length);
                        return;
                    }
                    // Fallback when strict CSP blocks eval: run non-async evaluateJavaScript directly.
                    [wk evaluateJavaScript:script completionHandler:^(id r2, NSError *e2) {
                        if (![b isAlive]) return;
                        if (e2) {
                            NSData *md = [(e2.localizedDescription ?: @"evaluation failed") dataUsingEncoding:NSUTF8StringEncoding];
                            if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 9, 0, 0, request_id, 0, md.bytes, (uint32_t)md.length);
                            return;
                        }
                        NSError *jerr = nil;
                        NSString *json = serialize_eval_result(r2, &jerr);
                        if (!json) {
                            NSData *md = [(jerr.localizedDescription ?: @"non-JSON evaluation result") dataUsingEncoding:NSUTF8StringEncoding];
                            if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 9, 0, 0, request_id, 0, md.bytes, (uint32_t)md.length);
                            return;
                        }
                        NSData *jd = [json dataUsingEncoding:NSUTF8StringEncoding];
                        if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 9, 0, 1, request_id, 0, jd.bytes, (uint32_t)jd.length);
                    }];
                }];
                break;
            }
            case 7: { // postMessage host -> page
                NSString *curOrig = origin_of_url(wk.URL);
                if (origStr.length > 0 && ![origStr isEqualToString:curOrig]) {
                    NSData *od = [(curOrig ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
                    if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 6 /* blocked */, 0, 6 /* bridge_origin */, 0, 0, od.bytes, (uint32_t)od.length);
                    return;
                }
                if (payload.length == 0) return;
                NSError *jerr = nil;
                id parsed = [NSJSONSerialization JSONObjectWithData:payload options:NSJSONReadingFragmentsAllowed error:&jerr];
                if (jerr || !parsed) return;
                NSString *json = [[NSString alloc] initWithData:payload encoding:NSUTF8StringEncoding];
                if (!json) return;
                WKContentWorld *world = [zrw_wk.contentWorld performSelector:@selector(pageWorld)];
                NSString *body = @"if (expected.length > 0 && window.location.origin !== expected) return window.location.origin;"
                                 @"if (window.zrowui) window.zrowui._dispatch(JSON.parse(raw));"
                                 @"return null;";
                [wk callAsyncJavaScript:body
                              arguments:@{@"raw": json, @"expected": origStr ?: @""}
                                inFrame:nil
                         inContentWorld:world
                      completionHandler:^(id result, NSError *err) {
                          (void)err;
                          if (![b isAlive]) return;
                          if ([result isKindOfClass:[NSString class]]) {
                              NSData *od = [(NSString *)result dataUsingEncoding:NSUTF8StringEncoding];
                              if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 6 /* blocked */, 0, 6 /* bridge_origin */, 0, 0, od.bytes, (uint32_t)od.length);
                          }
                      }];
                break;
            }
            case 8: { // capture -> PNG
                WKSnapshotConfiguration *sc = [[zrw_wk.snapConfig alloc] init];
                [wk takeSnapshotWithConfiguration:sc completionHandler:^(NSImage *img, NSError *err) {
                    if (![b isAlive]) return;
                    if (err || !img) {
                        NSData *md = [(err.localizedDescription ?: @"snapshot failed") dataUsingEncoding:NSUTF8StringEncoding];
                        if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 10 /* capture_reply */, 0, 0, request_id, 0, md.bytes, (uint32_t)md.length);
                        return;
                    }
                    CGImageRef cg = [img CGImageForProposedRect:NULL context:nil hints:nil];
                    if (!cg) {
                        NSData *md = [@"snapshot CGImage unavailable" dataUsingEncoding:NSUTF8StringEncoding];
                        if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 10, 0, 0, request_id, 0, md.bytes, (uint32_t)md.length);
                        return;
                    }
                    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
                    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
                    if (!png) {
                        NSData *md = [@"PNG encoding failed" dataUsingEncoding:NSUTF8StringEncoding];
                        if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 10, 0, 0, request_id, 0, md.bytes, (uint32_t)md.length);
                        return;
                    }
                    if (b->_cbs.on_event) b->_cbs.on_event(b->_table, b->_index, b->_gen, 10, 0, 1, request_id, 0, png.bytes, (uint32_t)png.length);
                }];
                break;
            }
            case 9: // focus
                if (wk.window && !b->_clipView.isHidden) [wk.window makeFirstResponder:wk];
                break;
            case 10: // setZoom
                wk.pageZoom = fval;
                break;
            case 12: { // assetReply
                id<WKURLSchemeTask> task = b->_schemeTasks[@(request_id)];
                if (!task) return;
                [b->_schemeTasks removeObjectForKey:@(request_id)];
                BOOL ok = fval >= 0.5;
                if (!ok) {
                    [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorResourceUnavailable userInfo:nil]];
                    return;
                }
                NSURL *reqUrl = task.request.URL ?: [NSURL URLWithString:@"app://app/"];
                NSString *ct = origStr.length > 0 ? origStr : @"application/octet-stream";
                NSHTTPURLResponse *resp = [[NSHTTPURLResponse alloc] initWithURL:reqUrl statusCode:200 HTTPVersion:@"HTTP/1.1" headerFields:@{
                    @"Content-Type": ct,
                    @"Content-Length": [NSString stringWithFormat:@"%lu", (unsigned long)payload.length],
                    @"Cache-Control": @"no-store",
                }];
                [task didReceiveResponse:resp];
                if (payload.length > 0) [task didReceiveData:payload];
                [task didFinish];
                break;
            }
            default: break;
            }
        }
    });
    return 0;
}

ZRW_WV_HIDDEN void zrw_webview_request_snapshot(zrw_webview_handle *h, void *table, uint32_t slot_index, uint32_t slot_generation) {
    if (!h) return;
    ZrWebViewBridge *b = (__bridge ZrWebViewBridge *)h;
    run_main_async(^{
        @autoreleasepool {
            if (![b isAlive] || !b->_webView) return;
            WKSnapshotConfiguration *sc = [[zrw_wk.snapConfig alloc] init];
            [b->_webView takeSnapshotWithConfiguration:sc completionHandler:^(NSImage *img, NSError *err) {
                if (err || !img || ![b isAlive]) return;
                CGImageRef cg = [img CGImageForProposedRect:NULL context:nil hints:nil];
                if (!cg) return;
                uint32_t w = (uint32_t)CGImageGetWidth(cg);
                uint32_t hpx = (uint32_t)CGImageGetHeight(cg);
                if (w == 0 || hpx == 0 || w > 4096 || hpx > 4096) return;
                size_t len = (size_t)w * hpx * 4;
                NSMutableData *rgba = [NSMutableData dataWithLength:len];
                CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                CGContextRef ctx = CGBitmapContextCreate(rgba.mutableBytes, w, hpx, 8, (size_t)w * 4, cs, kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast);
                if (cs) CGColorSpaceRelease(cs);
                if (!ctx) return;
                CGContextDrawImage(ctx, CGRectMake(0, 0, w, hpx), cg);
                CGContextRelease(ctx);
                if (b->_cbs.on_snapshot) b->_cbs.on_snapshot(table, slot_index, slot_generation, w, hpx, rgba.bytes, (uint32_t)len);
            }];
        }
    });
}

ZRW_WV_HIDDEN void zrw_webview_sync_window(uint64_t window_id, const zrw_webview_sync_item *items, uint32_t count) {
    if (!items || count == 0) return;
    NSCAssert(pthread_main_np(), @"webview sync belongs to main thread");
    @autoreleasepool {
        NSView *parent = nil;
        NSView *metalView = zw_webview_window_parent(window_id, &parent);
        if (!parent || !metalView) return;
        CGFloat parentH = metalView.frame.size.height;
        CGFloat ox = metalView.frame.origin.x;
        CGFloat oy = metalView.frame.origin.y;
        BOOL flippedParent = parent.isFlipped;

        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        for (uint32_t i = 0; i < count; i++) {
            const zrw_webview_sync_item *it = &items[i];
            ZrWebViewBridge *b = (__bridge ZrWebViewBridge *)it->handle;
            if (!b || !b->_clipView || !b->_webView) continue;
            if (b->_clipView.superview != parent) {
                [parent addSubview:b->_clipView positioned:NSWindowBelow relativeTo:metalView];
            }
            if (!it->visible || it->clip_w <= 0 || it->clip_h <= 0 || it->w <= 0 || it->h <= 0) {
                b->_clipView.hidden = YES;
                if (b->_webView.window && b->_webView.window.firstResponder == b->_webView) {
                    [b->_webView.window makeFirstResponder:metalView];
                }
                continue;
            }
            b->_clipView.hidden = NO;
            CGFloat cx = ox + it->clip_x;
            CGFloat cy = flippedParent ? (oy + it->clip_y) : (oy + parentH - (it->clip_y + it->clip_h));
            NSRect clipFrame = NSMakeRect(cx, cy, it->clip_w, it->clip_h);
            if (!NSEqualRects(b->_clipView.frame, clipFrame)) b->_clipView.frame = clipFrame;
            // Position full unclipped content box relative to clipView so scrolling never reflows page layout.
            NSRect innerFrame = NSMakeRect(it->x - it->clip_x, it->y - it->clip_y, it->w, it->h);
            if (!NSEqualRects(b->_webView.frame, innerFrame)) b->_webView.frame = innerFrame;
        }
        [CATransaction commit];
    }
}

ZRW_WV_HIDDEN void zrw_webview_open_external_url(const uint8_t *url, uint32_t len) {
    NSString *s = str_of(url, len);
    NSURL *u = [NSURL URLWithString:s];
    if (!u) return;
    NSString *scheme = u.scheme.lowercaseString ?: @"";
    if (![scheme isEqualToString:@"https"] && ![scheme isEqualToString:@"http"]) return;
    run_main_async(^{
        [[NSWorkspace sharedWorkspace] openURL:u];
    });
}

ZRW_WV_HIDDEN uint32_t zrw_webview_loaded_images(void) {
    uint32_t bits = 0;
    const uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && strstr(name, "/WebKit.framework/")) {
            bits |= 1u;
            break;
        }
    }
    if (__atomic_load_n(&zrw_wk.ok, __ATOMIC_ACQUIRE)) bits |= 2u;
    return bits;
}

ZRW_WV_HIDDEN void *zrw_webview_ax_object(void *handle) {
    if (!handle) return NULL;
    ZrWebViewBridge *b = (__bridge ZrWebViewBridge *)handle;
    return (b && [b isAlive] && b->_webView && !b->_clipView.isHidden) ? (__bridge void *)b->_webView : NULL;
}

@interface WKWebView (ZrTestTerminate)
- (pid_t)_webProcessIdentifier;
@end

ZRW_WV_HIDDEN void zrw_webview_test_terminate(zrw_webview_handle *h) {
    if (!h) return;
    ZrWebViewBridge *b = (__bridge ZrWebViewBridge *)h;
    run_main_async(^{
        @autoreleasepool {
            if (![b isAlive] || !b->_webView) return;
            if ([b->_webView respondsToSelector:@selector(_webProcessIdentifier)]) {
                pid_t wcPid = [b->_webView _webProcessIdentifier];
                if (wcPid > 0 && wcPid != getpid() && wcPid != getppid()) {
                    if (kill(wcPid, SIGKILL) == 0) return;
                }
            }
            [b webViewWebContentProcessDidTerminate:b->_webView];
        }
    });
}
