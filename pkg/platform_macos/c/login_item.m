// FR-9 login item shim (service 21 on macOS, core/login_item_wire.zig): the application itself as a login item through
// SMAppService.mainAppService (macOS 13+). A process that is not an application bundle (bun from a terminal, a test runner) has no main app
// service: it answers ZS_LI_UNAVAILABLE and never touches the user's login items. Main thread only.
#import <Foundation/Foundation.h>
#import <ServiceManagement/ServiceManagement.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>

static Class sm_app_service_class(void) {
    static Class cls;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        if (dlopen("/System/Library/Frameworks/ServiceManagement.framework/ServiceManagement", RTLD_LAZY | RTLD_LOCAL))
            cls = NSClassFromString(@"SMAppService");
    });
    return cls;
}

// login_item_wire.State values; the negative ones are statuses.
enum { ZS_LI_DISABLED = 0, ZS_LI_ENABLED = 1, ZS_LI_REQUIRES_APPROVAL = 3 };
enum { ZS_LI_FAILED = -1, ZS_LI_UNAVAILABLE = -2, ZS_LI_DENIED = -3 };

// The main bundle is an application bundle with an identifier: what SMAppService.mainAppService registers.
static BOOL bundled(void) {
    NSBundle *main = NSBundle.mainBundle;
    return main.bundleIdentifier.length > 0 && [main.bundlePath.pathExtension isEqualToString:@"app"];
}

static int state_of(SMAppServiceStatus status) {
    switch (status) {
    case SMAppServiceStatusEnabled: return ZS_LI_ENABLED;
    case SMAppServiceStatusRequiresApproval: return ZS_LI_REQUIRES_APPROVAL;
    case SMAppServiceStatusNotRegistered: return ZS_LI_DISABLED;
    case SMAppServiceStatusNotFound: return ZS_LI_UNAVAILABLE;  // no service for this bundle (an unsigned or moved copy)
    }
    return ZS_LI_FAILED;
}

// The current state (ZS_LI_DISABLED, ZS_LI_ENABLED, ZS_LI_REQUIRES_APPROVAL) or ZS_LI_UNAVAILABLE (not an application bundle, before macOS 13)
// or ZS_LI_FAILED (off the main thread).
int zs_login_item_status(void) {
    if (!pthread_main_np()) return ZS_LI_FAILED;
    if (!bundled()) return ZS_LI_UNAVAILABLE;
    if (@available(macOS 13.0, *)) {
        @autoreleasepool {
            Class cls = sm_app_service_class();
            if (!cls) return ZS_LI_UNAVAILABLE;
            SMAppService *service = [cls mainAppService];
            return state_of(service.status);
        }
    }
    return ZS_LI_UNAVAILABLE;
}

// Registers (on != 0) or unregisters the application as a login item and returns the state after it, as zs_login_item_status; ZS_LI_DENIED when
// the system refused the change (kSMErrorLaunchDeniedByUser, an operation the user's settings forbid), ZS_LI_FAILED for any other error. A
// state already reached is no error (registering an enabled item answers ENABLED).
int zs_login_item_set(int on) {
    if (!pthread_main_np()) return ZS_LI_FAILED;
    if (!bundled()) return ZS_LI_UNAVAILABLE;
    if (@available(macOS 13.0, *)) {
        @autoreleasepool {
            Class cls = sm_app_service_class();
            if (!cls) return ZS_LI_UNAVAILABLE;
            SMAppService *service = [cls mainAppService];
            const SMAppServiceStatus before = service.status;
            if (on && (before == SMAppServiceStatusEnabled || before == SMAppServiceStatusRequiresApproval)) return state_of(before);
            if (!on && before == SMAppServiceStatusNotRegistered) return ZS_LI_DISABLED;
            NSError *error = nil;
            const BOOL ok = on ? [service registerAndReturnError:&error] : [service unregisterAndReturnError:&error];
            if (!ok) {
                if (error.code == kSMErrorLaunchDeniedByUser) return ZS_LI_DENIED;
                // Registration needing the user's approval reports an error on some releases; the status then says so.
                if (on && service.status == SMAppServiceStatusRequiresApproval) return ZS_LI_REQUIRES_APPROVAL;
                return ZS_LI_FAILED;
            }
            return state_of(service.status);
        }
    }
    return ZS_LI_UNAVAILABLE;
}
