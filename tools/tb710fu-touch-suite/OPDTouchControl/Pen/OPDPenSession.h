// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <Foundation/Foundation.h>
NS_ASSUME_NONNULL_BEGIN
// Only the signed-in, unlocked OPD session may follow the physical pen switch.
NS_SWIFT_UI_ACTOR
@interface OPDPenSession : NSObject
@property(nonatomic,copy,nullable) void (^changed)(void);
@property(nonatomic,readonly) BOOL running, trusted, restorePending, hasCompanion, desktopReady;
@property(nonatomic,readonly,copy) NSString *statusText, *metricText;
- (void)requestPermission;
- (BOOL)beginWithClicks:(BOOL)clicks strict:(BOOL)strict
    NS_SWIFT_NAME(begin(clicks:strict:));
- (void)configureClicks:(BOOL)clicks strict:(BOOL)strict
    NS_SWIFT_NAME(configure(clicks:strict:));
- (void)stop;
- (void)pause;
- (BOOL)showPaper;
@end
NS_ASSUME_NONNULL_END
