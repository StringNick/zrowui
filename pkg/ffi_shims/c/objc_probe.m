#import "objc_probe.h"

#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <string.h>

#if !__has_feature(objc_arc)
#error "objc_probe.m requires -fobjc-arc"
#endif

int32_t zrowui_shim_objc_metal_ok(void) {
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (dev == nil) {
            return 0;
        }
        NSString *name = [dev name];
        return (name != nil && [name length] > 0) ? 1 : 0;
    }
}

uint64_t zrowui_shim_objc_metal_device_name(uint8_t *out, uint64_t out_cap) {
    if (out == NULL || out_cap == 0) {
        return 0;
    }
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (dev == nil) {
            return 0;
        }
        NSString *name = [dev name];
        if (name == nil) {
            return 0;
        }
        const char *utf8 = [name UTF8String];
        if (utf8 == NULL) {
            return 0;
        }
        size_t n = strlen(utf8);
        if (n > (size_t)out_cap) {
            n = (size_t)out_cap;
        }
        memcpy(out, utf8, n);
        return (uint64_t)n;
    }
}

int32_t zrowui_shim_objc_os_version(int32_t *out_major, int32_t *out_minor, int32_t *out_patch) {
    if (out_major == NULL || out_minor == NULL || out_patch == NULL) {
        return -1;
    }
    @autoreleasepool {
        NSOperatingSystemVersion ver = [[NSProcessInfo processInfo] operatingSystemVersion];
        *out_major = (int32_t)ver.majorVersion;
        *out_minor = (int32_t)ver.minorVersion;
        *out_patch = (int32_t)ver.patchVersion;
        return 0;
    }
}

int32_t zrowui_shim_objc_frameworks_ok(void) {
    @autoreleasepool {
        int32_t mask = 0;
        if ([NSProcessInfo processInfo] != nil) {
            mask |= (1 << 0); // Foundation
        }
        if ([NSApplication class] != nil) {
            mask |= (1 << 1); // AppKit
        }
        if (MTLCreateSystemDefaultDevice() != nil) {
            mask |= (1 << 2); // Metal
        }
        if (CTFontGetTypeID() != 0) {
            mask |= (1 << 3); // CoreText
        }
        if (CACurrentMediaTime() > 0.0) {
            mask |= (1 << 4); // QuartzCore
        }
        return mask;
    }
}
