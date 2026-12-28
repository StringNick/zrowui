#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include <stdlib.h>
#include <string.h>
#include "clipboard_ios.h"

static const int ZR_IOS_PB_OK = 0;
static const int ZR_IOS_PB_ERR = -1;
static const int ZR_IOS_PB_CHANGED = -4;
static const int ZR_IOS_PB_EMPTY = -5;

@interface ZrIosPasteboard : NSObject {
@public
    UIPasteboard *pb;
    BOOL unique;
}
@end
@implementation ZrIosPasteboard
@end

int zr_ios_pb_open(uint32_t kind, void **out) {
    if (!out) return ZR_IOS_PB_ERR;
    @autoreleasepool {
        UIPasteboard *pb = nil;
        BOOL unique = NO;
        if (kind == 1) {
            pb = [UIPasteboard generalPasteboard];
        } else {
            NSString *name = [NSString stringWithFormat:@"com.zrowui.test.%@", [NSUUID UUID].UUIDString];
            pb = [UIPasteboard pasteboardWithName:name create:YES];
            unique = YES;
        }
        if (!pb) return ZR_IOS_PB_ERR;
        ZrIosPasteboard *wrap = [[ZrIosPasteboard alloc] init];
        wrap->pb = pb;
        wrap->unique = unique;
        *out = (__bridge_retained void *)wrap;
        return ZR_IOS_PB_OK;
    }
}

void zr_ios_pb_close(void *raw) {
    if (!raw) return;
    @autoreleasepool {
        ZrIosPasteboard *wrap = (__bridge_transfer ZrIosPasteboard *)raw;
        if (wrap->unique && wrap->pb) {
            [UIPasteboard removePasteboardWithName:wrap->pb.name];
        }
        wrap->pb = nil;
    }
}

int zr_ios_pb_change_count(void *raw, int64_t *out_change) {
    if (!raw || !out_change) return ZR_IOS_PB_ERR;
    @autoreleasepool {
        ZrIosPasteboard *wrap = (__bridge ZrIosPasteboard *)raw;
        *out_change = (int64_t)wrap->pb.changeCount;
        return ZR_IOS_PB_OK;
    }
}

int zr_ios_pb_read_text(void *raw, uint8_t **out_data, uint32_t *out_len) {
    if (!raw || !out_data || !out_len) return ZR_IOS_PB_ERR;
    *out_data = NULL;
    *out_len = 0;
    @autoreleasepool {
        ZrIosPasteboard *wrap = (__bridge ZrIosPasteboard *)raw;
        NSString *str = wrap->pb.string;
        if (!str || str.length == 0) return ZR_IOS_PB_EMPTY;
        const char *utf8 = str.UTF8String;
        if (!utf8) return ZR_IOS_PB_EMPTY;
        size_t len = strlen(utf8);
        if (len == 0) return ZR_IOS_PB_EMPTY;
        if (len > (16u << 20)) return ZR_IOS_PB_ERR;
        uint8_t *copy = (uint8_t *)malloc(len);
        if (!copy) return ZR_IOS_PB_ERR;
        memcpy(copy, utf8, len);
        *out_data = copy;
        *out_len = (uint32_t)len;
        return ZR_IOS_PB_OK;
    }
}

int zr_ios_pb_write_text(void *raw, const uint8_t *data, uint32_t len, int64_t expect_change, int64_t *out_change) {
    if (!raw || (!data && len > 0)) return ZR_IOS_PB_ERR;
    @autoreleasepool {
        ZrIosPasteboard *wrap = (__bridge ZrIosPasteboard *)raw;
        if (expect_change >= 0 && (int64_t)wrap->pb.changeCount != expect_change) {
            if (out_change) *out_change = (int64_t)wrap->pb.changeCount;
            return ZR_IOS_PB_CHANGED;
        }
        NSString *str = len == 0
            ? @""
            : [[NSString alloc] initWithBytes:data length:(NSUInteger)len encoding:NSUTF8StringEncoding];
        if (!str) return ZR_IOS_PB_ERR;
        wrap->pb.string = str;
        if (out_change) *out_change = (int64_t)wrap->pb.changeCount;
        return ZR_IOS_PB_OK;
    }
}

void zr_ios_pb_free(void *ptr) {
    free(ptr);
}
