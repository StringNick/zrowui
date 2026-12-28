// Private handshake between an AppKit backing layer's delegate and the presenter.
// Owner thread only. A nil block cancels the pending estimate on detach.
#pragma once
#import <Foundation/Foundation.h>

typedef void (^ZrDisplayReport)(uint64_t tick_ns);
typedef void (^ZrDisplaySeqReport)(uint32_t seq, uint64_t tick_ns);
@protocol ZrCompositionHost <NSObject>
- (BOOL)zrCanCompose;
// Seconds from one frame of the display to the next, 0 when it is not known.
- (double)zrFramePeriod;
- (void)zrReportOnRefresh:(ZrDisplayReport)report;
@optional
- (void)zrSetSeqReport:(ZrDisplaySeqReport)report;
- (void)zrReportSeqOnRefresh:(uint32_t)seq;
- (BOOL)zrWindowHidden;
@end
