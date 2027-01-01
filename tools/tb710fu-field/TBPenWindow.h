// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <AppKit/AppKit.h>
#import "TBPenTrace.h"
@interface TBPenTrialWindow : NSWindow
@property(nonatomic) BOOL measurePen;
@property(nonatomic) BOOL finePressure;
// Count this window's events even without opening a HID manager.
@property(nonatomic) BOOL localOnly;
- (TBPenObservation)penObservation;
- (void)beginPenStage;
- (void)finishPenStage;
- (void)endPenTrial;
@end
int tbPenTraceSelfTest(void);
