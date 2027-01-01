// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "TBPenWindow.h"
#import <IOKit/hid/IOHIDManager.h>
#import <IOKit/hid/IOHIDKeys.h>
#import <IOKit/IOKitLib.h>
#include <stdio.h>

@interface TBPenTrialWindow ()
- (void)record:(const uint8_t *)p length:(CFIndex)n report:(uint32_t)number;
- (void)deviceChanged:(IOHIDDeviceRef)device removed:(BOOL)removed;
@end

static void rawReport(void *ctx, IOReturn status, void *sender, IOHIDReportType kind,
                      uint32_t number, uint8_t *data, CFIndex n) {
    (void)sender;
    if (kind != kIOHIDReportTypeInput) return;
    TBPenTrialWindow *w = (__bridge TBPenTrialWindow *)ctx;
    // A failed report cannot join the two sides of a pressure excursion.
    [w record:(status == kIOReturnSuccess ? data : NULL) length:n report:number];
}

static void deviceMatched(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)result; (void)sender;
    [(__bridge TBPenTrialWindow *)ctx deviceChanged:device removed:NO];
}

static void deviceRemoved(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)result; (void)sender;
    [(__bridge TBPenTrialWindow *)ctx deviceChanged:device removed:YES];
}

static uint64_t penDeviceID(IOHIDDeviceRef device) {
    uint64_t registryID=0;
    if (device) IORegistryEntryGetRegistryEntryID(IOHIDDeviceGetService(device),&registryID);
    return registryID;
}

@implementation TBPenTrialWindow {
    IOHIDManagerRef _manager;
    TBPenReports _reports;
    TBPenWindow _local;
    BOOL _opened;
    IOReturn _openResult;
    NSUInteger _matched;
    unsigned _interruptions;
    BOOL _observing;
    BOOL _deviceChanged, _focusLost;
    uint64_t _deviceID;
    double _lastEdge, _latestHIDDown;
}
- (TBPenObservation)penObservation {
    return (TBPenObservation){_reports,_local,self.isKeyWindow && NSApp.active && !_focusLost,
        _opened && _matched==1 && _deviceID && !_deviceChanged,_lastEdge,_latestHIDDown};
}
- (void)deviceChanged:(IOHIDDeviceRef)device removed:(BOOL)removed {
    if (!_deviceID || (!removed && penDeviceID(device)==_deviceID)) return;
    _deviceChanged=YES;
    ++_interruptions;
    tbPenReportsInterrupt(&_reports);
}
- (void)record:(const uint8_t *)p length:(CFIndex)n report:(uint32_t)number {
    if (!_manager || !_opened || _matched!=1 || _deviceChanged || !_measurePen || !self.isKeyWindow || !NSApp.active) return;
    double now=NSProcessInfo.processInfo.systemUptime;
    unsigned downs=_reports.tip, ups=_reports.release, bad=_reports.invalid;
    bool awaitingLift=_reports.awaitLift;
    tbPenReport(&_reports, number, p, n>0 ? (size_t)n : 0, now);
    if (_reports.tip!=downs) _latestHIDDown=now;
    if (_reports.tip!=downs || _reports.release!=ups || _reports.invalid!=bad ||
        _reports.awaitLift!=awaitingLift) _lastEdge=now;
}
- (void)sendEvent:(NSEvent *)event {
    // Only this test window, before responder dispatch. No event tap or global
    // monitor. Never read pressure or buttonMask from a plain mouseMoved event.
    if ((_measurePen || _localOnly) && self.isKeyWindow && NSApp.active && event.window == self) {
        switch (event.type) {
            case NSEventTypeLeftMouseDown: {
                _lastEdge=NSProcessInfo.processInfo.systemUptime;
                NSPoint p=event.locationInWindow;
                _local.dupDown += tbPenEdgeRepeated(&_local.lastDown, event.eventNumber, event.timestamp);
                tbPenWindowDown(&_local,event.timestamp,(unsigned)event.clickCount,p.x,p.y,NSEvent.doubleClickInterval);
                break;
            }
            case NSEventTypeLeftMouseUp:
                _lastEdge=NSProcessInfo.processInfo.systemUptime;
                _local.dupUp += tbPenEdgeRepeated(&_local.lastUp, event.eventNumber, event.timestamp);
                tbPenWindowUp(&_local,(unsigned)event.clickCount);
                break;
            case NSEventTypeMouseMoved: {
                NSPoint p=event.locationInWindow;
                tbPenWindowMove(&_local,event.timestamp,p.x,p.y,NSEvent.doubleClickInterval);
                break;
            }
            default: break;
        }
    }
    [super sendEvent:event];
}
- (void)pausePen {
    if (_manager) {
        IOHIDManagerUnscheduleFromRunLoop(_manager,CFRunLoopGetMain(),kCFRunLoopCommonModes);
        IOHIDManagerRegisterInputReportCallback(_manager,NULL,NULL);
        IOHIDManagerRegisterDeviceMatchingCallback(_manager,NULL,NULL);
        IOHIDManagerRegisterDeviceRemovalCallback(_manager,NULL,NULL);
        if (_opened) IOHIDManagerClose(_manager,kIOHIDOptionsTypeNone);
        CFRelease(_manager);
        _manager=NULL;
        _opened=NO;
    }
    tbPenReportsInterrupt(&_reports);
    tbPenWindowClear(&_local);
}
- (void)sessionLost:(NSNotification *)note {
    (void)note;
    if (!_measurePen && !_localOnly) return;
    ++_interruptions;
    _focusLost=YES;
    [self endPenTrial];
}
- (void)openIfActive {
    // App activation and key-window promotion may arrive in either order.
    if (!_measurePen || _manager || !_observing || !self.isKeyWindow || !NSApp.active) return;
    _matched=0;
    _deviceID=0;
    _deviceChanged=NO;
    _openResult=kIOReturnNoMemory;
    _manager=IOHIDManagerCreate(kCFAllocatorDefault,kIOHIDOptionsTypeNone);
    if (!_manager) return;
    // Dedicated NT36532 Pen, not the touchscreen, keyboard, or the control endpoint.
    NSDictionary *match = @{@kIOHIDVendorIDKey:@0x17ef, @kIOHIDProductIDKey:@7,
                           @kIOHIDDeviceUsagePageKey:@13, @kIOHIDDeviceUsageKey:@2,
                           @kIOHIDTransportKey:@"SPI", @kIOHIDProductKey:@"TB710FU Stylus"};
    IOHIDManagerSetDeviceMatching(_manager,(__bridge CFDictionaryRef)match);
    IOHIDManagerRegisterInputReportCallback(_manager,rawReport,(__bridge void *)self);
    IOHIDManagerRegisterDeviceMatchingCallback(_manager,deviceMatched,(__bridge void *)self);
    IOHIDManagerRegisterDeviceRemovalCallback(_manager,deviceRemoved,(__bridge void *)self);
    IOHIDManagerScheduleWithRunLoop(_manager,CFRunLoopGetMain(),kCFRunLoopCommonModes);
    _openResult=IOHIDManagerOpen(_manager,kIOHIDOptionsTypeNone);
    _opened=(_openResult==kIOReturnSuccess);
    if (_opened) {
        NSSet *devices=CFBridgingRelease(IOHIDManagerCopyDevices(_manager));
        _matched=devices.count;
        if (_matched==1) _deviceID=penDeviceID((__bridge IOHIDDeviceRef)devices.anyObject);
    }
    if (!_opened || _matched!=1) [self pausePen];
}
- (void)becomeKeyWindow {
    [super becomeKeyWindow];
    [self openIfActive];
}
- (void)active:(NSNotification *)note {
    (void)note;
    [self openIfActive];
}
- (void)resignKeyWindow {
    if (_measurePen || _localOnly) { ++_interruptions; _focusLost=YES; [self pausePen]; }
    [super resignKeyWindow];
}
- (void)beginPenStage {
    _local=(TBPenWindow){0};
    tbPenReportsBeginStage(&_reports);
    _reports.finePressure=self.finePressure;
    _lastEdge=_latestHIDDown=0;
    _focusLost=NO;
    _interruptions=0;
    if ((!_measurePen && !_localOnly) || _observing) return;
    _observing=YES;
    _openResult=kIOReturnNotReady;
    self.acceptsMouseMovedEvents=YES;
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(active:)
        name:NSApplicationDidBecomeActiveNotification object:NSApp];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self selector:@selector(sessionLost:)
        name:NSWorkspaceScreensDidSleepNotification object:nil];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self selector:@selector(sessionLost:)
        name:NSWorkspaceSessionDidResignActiveNotification object:nil];
    [NSDistributedNotificationCenter.defaultCenter addObserver:self selector:@selector(sessionLost:)
        name:@"com.apple.screenIsLocked" object:nil suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
    [self openIfActive];
}
- (void)finishPenStage {
    if (!_measurePen && !_localOnly && !_interruptions) return;
    TBPenReports r=_reports;
    TBPenWindow a=_local;
    printf("penPath version=2 maxPressure=8191 opened=%d result=0x%x matched=%lu breaks=%u reports=%u malformed=%u"
           " hidDown=%u hidUp=%u held=%d exitHeld=%u mismatches=%u hovers=%u"
           " peak0=%u peak64=%u peak512=%u peak8191=%u under40ms=%u under180ms=%u long=%u"
           " rawGaps=%u localDown=%u localUp=%u orphanUp=%u localGaps=%u"
           " localDouble=%u bothUpNonzero=%u timedPairs=%u near4=%u far4=%u hoverBeyond4=%u"
           " firstUpZero=%u secondUpZero=%u secondDownDouble=%u doubleMs=%u"
           " carryIn=%d hidFirst0=%u hidFirst1_64=%u hidFirst65_512=%u"
           " hidFirst513_2047=%u hidFirst2048_4095=%u hidFirst4096_6143=%u hidFirst6144_8191=%u"
           " peak513_2047=%u peak2048_4095=%u peak4096_6143=%u peak6144_8191=%u"
           " rise6144None=%u rise6144Once=%u rise6144Multi=%u localDupDown=%u localDupUp=%u\n",
           _opened,_openResult,(unsigned long)_matched,_interruptions,r.packets,r.invalid,
           r.tip,r.release,r.down || r.awaitLift,r.exitHeld,r.mismatch,r.hover,
           r.peaks[TBPenZero],r.peaks[TBPen1_64],r.peaks[TBPen65_512],tbPenHighPeaks(&r),
           r.brief,r.shortHold,r.longer,
           r.interrupted,a.downs,a.ups,a.orphanUp,a.interrupted,
           a.nativeDouble,a.bothUp,a.pairs,a.close,a.far,a.hoverAway,
           a.firstLost,a.secondLost,a.secondDownDouble,(unsigned)lround(NSEvent.doubleClickInterval*1000),
           r.carryIn,r.first[TBPenZero],r.first[TBPen1_64],r.first[TBPen65_512],
           r.first[TBPen513_2047],r.first[TBPen2048_4095],r.first[TBPen4096_6143],r.first[TBPen6144_8191],
           r.peaks[TBPen513_2047],r.peaks[TBPen2048_4095],r.peaks[TBPen4096_6143],r.peaks[TBPen6144_8191],
           r.rise6144[0],r.rise6144[1],r.rise6144[2],a.dupDown,a.dupUp);
    fflush(stdout);
    tbPenReportsInterrupt(&_reports);
    tbPenWindowClear(&_local);
}
- (void)endPenTrial {
    _localOnly=NO;
    _measurePen=NO;
    if (_observing) {
        [NSNotificationCenter.defaultCenter removeObserver:self name:NSApplicationDidBecomeActiveNotification object:NSApp];
        [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:self
            name:NSWorkspaceScreensDidSleepNotification object:nil];
        [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:self
            name:NSWorkspaceSessionDidResignActiveNotification object:nil];
        [NSDistributedNotificationCenter.defaultCenter removeObserver:self name:@"com.apple.screenIsLocked" object:nil];
        _observing=NO;
    }
    [self pausePen];
}
- (void)dealloc {
    [self pausePen];
}
@end

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"pen trace failed at %d\n",__LINE__); return 1; } } while(0)
static unsigned completedRises(const TBPenReports *r) {
    return r->rise6144[0] + r->rise6144[1] + r->rise6144[2];
}

static void samplePressure(TBPenReports *r, unsigned pressure, double time) {
    uint8_t p[]={4,0x31, 0,0,0,0, (uint8_t)pressure,(uint8_t)(pressure>>8), 0,0};
    tbPenReport(r,4,p,sizeof(p),time);
}

static int testPressureRises(void) {
    TBPenReports r={0};
    const uint8_t lift[]={4,0x10, 0,0,0,0, 0,0, 0,0};
    samplePressure(&r,6143,1);
    tbPenReport(&r,4,lift,sizeof(lift),1.1);
    samplePressure(&r,6144,2);
    samplePressure(&r,8191,2.01);
    samplePressure(&r,4095,2.02);
    tbPenReport(&r,4,lift,sizeof(lift),2.1);
    samplePressure(&r,1,3);
    samplePressure(&r,6144,3.01);
    samplePressure(&r,6143,3.02);
    samplePressure(&r,6144,3.03);
    samplePressure(&r,0,3.04);
    samplePressure(&r,8191,3.05);
    CHECK(completedRises(&r)==2 && r.rises==2);
    tbPenReport(&r,4,lift,sizeof(lift),3.1);
    CHECK(r.rise6144[0]==1 && r.rise6144[1]==1 && r.rise6144[2]==1);
    CHECK(completedRises(&r)==r.release && r.peaks[TBPen6144_8191]==2);

    // Never bridge a missing or invalid packet, focus loss or a stage boundary.
    for (unsigned i=0;i<4;i++) {
        tbPenReportsBeginStage(&r);
        samplePressure(&r,6144,4);
        samplePressure(&r,512,4.01);
        if (i==0) tbPenReport(&r,4,NULL,0,4.02);
        if (i==1) samplePressure(&r,8192,4.02);
        if (i==2) tbPenReportsInterrupt(&r);
        if (i==3) tbPenReportsBeginStage(&r);
        CHECK(!r.down && !r.high && !r.rises && r.awaitLift && r.interrupted==1);
        samplePressure(&r,8191,4.03);
        tbPenReport(&r,4,lift,sizeof(lift),4.1);
        CHECK(!r.awaitLift && !r.release && !completedRises(&r));
        samplePressure(&r,6143,5);
        samplePressure(&r,6144,5.01);
        tbPenReport(&r,4,lift,sizeof(lift),5.1);
        CHECK(r.release==1 && completedRises(&r)==1 && r.rise6144[1]==1);
    }
    tbPenReportsBeginStage(&r);
    samplePressure(&r,6144,6);
    tbPenReport(&r,4,lift,sizeof(lift),5.9);
    CHECK(r.interrupted==1 && !completedRises(&r));
    return 0;
}

static int testWindowRepeats(void) {
    TBPenWindow w={0};
    // Compare successive downs and successive ups independently. A replayed
    // pair still reaches the normal classifier, even after it closes a pair.
    for (unsigned i=0;i<3;i++) {
        w.dupDown+=tbPenEdgeRepeated(&w.lastDown,42,1.25);
        tbPenWindowDown(&w,1.25,1,0,0,.5);
        w.dupUp+=tbPenEdgeRepeated(&w.lastUp,42,1.25);
        tbPenWindowUp(&w,1);
        CHECK(w.dupDown==i && w.dupUp==i && w.downs==i+1 && w.ups==i+1);
    }
    CHECK(!tbPenEdgeRepeated(&w.lastDown,43,1.25));
    CHECK(!tbPenEdgeRepeated(&w.lastDown,42,1.25));
    CHECK(!tbPenEdgeRepeated(&w.lastUp,42,nextafter(1.25,2.0)));
    CHECK(!tbPenEdgeRepeated(&w.lastUp,42,1.25));
    CHECK(!tbPenEdgeRepeated(&w.lastUp,42,NAN));
    CHECK(!tbPenEdgeRepeated(&w.lastUp,42,1.25));
    tbPenWindowClear(&w);
    CHECK(!w.lastDown.valid && !w.lastUp.valid && !w.lastDown.number && !w.lastUp.timestamp);
    CHECK(!tbPenEdgeRepeated(&w.lastDown,42,1.25) && !tbPenEdgeRepeated(&w.lastUp,42,1.25));
    CHECK(w.dupDown==2 && w.dupUp==2);
    return 0;
}

int tbPenTraceSelfTest(void) {
    if (testPressureRises() || testWindowRepeats()) return 1;
    TBPenReports r={0};
    uint8_t pkt[]={4,0x10, 0,0,0,0, 0,0, 0,0};
    tbPenReport(&r,4,pkt,sizeof(pkt),1.0);
    CHECK(r.hover==1 && !r.down && !r.tip);
    TBPenReports height={0};
    pkt[1]=0x50;
    tbPenReport(&height,4,pkt,10,1.0);
    CHECK(height.hover==1 && !height.invalid && !height.tip);
    pkt[1]=0x71;
    tbPenReport(&height,4,pkt,10,1.1);
    CHECK(height.invalid==1 && !height.tip);
    pkt[1]=0x40;
    tbPenReport(&height,4,pkt,10,1.2);
    CHECK(height.invalid==2 && !height.tip);
    pkt[1]=0x31; pkt[6]=2;
    tbPenReport(&r,4,pkt+1,9,1.1);
    pkt[6]=0;pkt[7]=12;
    tbPenReport(&r,4,pkt,10,1.11);
    pkt[1]=0x10;pkt[7]=0;
    tbPenReport(&r,4,pkt,10,1.13);
    CHECK(r.tip==1 && r.release==1 && !r.mismatch && tbPenHighPeaks(&r)==1 && r.brief==1);
    CHECK(r.first[TBPen1_64]==1 && r.peaks[TBPen2048_4095]==1);
    pkt[1]=0x11;pkt[6]=64;
    tbPenReport(&r,4,pkt,10,1.2);
    pkt[1]=0;pkt[6]=0;
    tbPenReport(&r,4,pkt,10,1.3);
    CHECK(r.mismatch==1 && r.peaks[TBPen1_64]==1 && r.shortHold==1 && r.exitHeld==1);
    tbPenReport(&r,3,pkt,10,1.4);
    tbPenReport(&r,4,pkt,8,1.5);
    pkt[1]=0x21;
    tbPenReport(&r,4,pkt,10,1.6);
    CHECK(r.invalid==3 && !r.down);
    pkt[1]=0x31;
    tbPenReport(&r,4,pkt,10,1.7);
    tbPenReportsInterrupt(&r);
    CHECK(r.interrupted==1 && !r.down && r.began==0 && r.awaitLift);
    CHECK(r.first[TBPenZero]==1 && r.peaks[TBPenZero]==0);
    // Carry a held tip across two boundaries. Its first valid lift only
    // re-arms the counter. A malformed report cannot clear that guard.
    tbPenReportsBeginStage(&r);
    CHECK(r.carryIn && r.interrupted==1 && !r.tip && !r.release && !r.packets);
    pkt[6]=255; pkt[7]=31;
    tbPenReport(&r,4,pkt,10,2.0);
    CHECK(!r.tip && !r.release && !r.first[TBPen6144_8191] && !tbPenHighPeaks(&r));
    tbPenReportsInterrupt(&r);
    tbPenReportsBeginStage(&r);
    pkt[1]=0x10;
    tbPenReport(&r,4,pkt,10,2.1);
    CHECK(r.invalid==1 && r.awaitLift);
    pkt[6]=pkt[7]=0;
    tbPenReport(&r,4,pkt,10,2.2);
    CHECK(!r.awaitLift && r.carryIn && !r.tip && !r.release && !tbPenHighPeaks(&r));
    pkt[1]=0x31; pkt[6]=65;
    tbPenReport(&r,4,pkt,10,2.3);
    pkt[1]=0x10; pkt[6]=0;
    tbPenReport(&r,4,pkt,10,2.4);
    CHECK(r.tip==1 && r.release==1 && r.first[TBPen65_512]==1 && r.peaks[TBPen65_512]==1);
    tbPenReportsBeginStage(&r);
    CHECK(!r.carryIn && !r.interrupted && !r.first[TBPen65_512] && !r.peaks[TBPen65_512]);

    static const unsigned bounds[][2] = {
        {0,0}, {1,64}, {65,512}, {513,2047}, {2048,4095}, {4096,6143}, {6144,8191}
    };
    CHECK(sizeof(bounds)/sizeof(bounds[0])==TBPenBandCount);
    for (unsigned i=0;i<TBPenBandCount;i++) {
        for (unsigned j=0;j<2;j++) {
            unsigned pressure=bounds[i][j];
            pkt[1]=0x31; pkt[6]=(uint8_t)pressure; pkt[7]=(uint8_t)(pressure>>8);
            tbPenReport(&r,4,pkt+1,9,3.0);
            tbPenReport(&r,4,pkt,10,3.1);
            pkt[1]=0x10; pkt[6]=pkt[7]=0;
            tbPenReport(&r,4,pkt,10,3.2);
            CHECK(r.tip==1 && r.release==1 && r.longer==1 && !r.invalid && !r.mismatch);
            for (unsigned k=0;k<TBPenBandCount;k++) {
                CHECK(r.first[k]==(unsigned)(k==i) && r.peaks[k]==(unsigned)(k==i));
            }
            CHECK(tbPenHighPeaks(&r)==(unsigned)(pressure>512));
            CHECK(completedRises(&r)==1 && r.rise6144[pressure>=6144]==1);
            tbPenReportsBeginStage(&r);
        }
    }
    pkt[1]=0x31; pkt[7]=32;
    tbPenReport(&r,4,pkt,10,4.0);
    CHECK(r.invalid==1 && !r.tip && !r.down && !tbPenHighPeaks(&r));
    TBPenWindow a={0};
    tbPenWindowDown(&a,10,1,11,11,.5);tbPenWindowUp(&a,0);
    tbPenWindowMove(&a,10.15,11,18,.5);
    tbPenWindowDown(&a,10.31,1,12,13,.5);tbPenWindowUp(&a,1);
    CHECK(a.pairs==1 && a.firstLost==1 && a.secondLost==0 && a.hoverAway==1 && a.close==1);
    tbPenWindowDown(&a,10.4,1,1,1,.5);tbPenWindowUp(&a,1);
    tbPenWindowDown(&a,10.7,2,1,1,.5);tbPenWindowUp(&a,0);
    CHECK(a.pairs==2 && a.secondLost==1 && a.nativeDouble==1 && a.secondDownDouble==1);
    tbPenWindowDown(&a,12,1,12,0,.5);tbPenWindowUp(&a,1);
    tbPenWindowDown(&a,12.7,1,14,0,.5);tbPenWindowUp(&a,1);
    tbPenWindowDown(&a,12.9,2,14,7,.5);tbPenWindowUp(&a,2);
    CHECK(a.pairs==3 && a.bothUp==1 && a.far==1 && a.close==2);
    tbPenWindowDown(&a,13,1,5,5,.5);tbPenWindowClear(&a);
    tbPenWindowUp(&a,1);
    CHECK(!a.x && !a.y && !a.start && a.interrupted==1 && a.orphanUp==1);
    puts("PASS pen path: report layouts, first and peak bands, stage boundaries, hover and disjoint pairs, pressure rises and window repeats");
    return 0;
}
