// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "OPDPenSession.h"
#import "OPDPenPaper.h"
#include "EventFilter.hpp"
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>

static int readInt(const char *name) {
    int mode=-1; size_t len=sizeof(mode);
    if(sysctlbyname(name,&mode,&len,nullptr,0) || len!=sizeof(mode)) return -1;
    return mode;
}
static int readInk() { return readInt("kern.tb710fu_pen_ink"); }
static bool setInk(int mode) {
    return !sysctlbyname("kern.tb710fu_pen_ink",nullptr,nullptr,&mode,sizeof(mode)) && readInk()==mode;
}

static uint64_t penServiceID(IOHIDDeviceRef pen) {
    io_service_t device=IOHIDDeviceGetService(pen);
    if (!device || !IOObjectConformsTo(device,"Tb710fuHidDevice")) return 0;
    io_iterator_t children=0;
    if (IORegistryEntryGetChildIterator(device,kIOServicePlane,&children)) return 0;
    io_object_t interface=0; int count=0; uint64_t id=0;
    while ((interface=IOIteratorNext(children))) {
        io_iterator_t services=0;
        if (IOObjectConformsTo(interface,"IOHIDInterface") &&
            !IORegistryEntryGetChildIterator(interface,kIOServicePlane,&services)) {
            io_object_t item=0;
            while ((item=IOIteratorNext(services))) {
                if (IOObjectConformsTo(item,"AppleUserHIDEventService")) {
                    ++count;
                    if (IORegistryEntryGetRegistryEntryID(item,&id)) id=0;
                }
                IOObjectRelease(item);
            }
            IOObjectRelease(services);
        }
        IOObjectRelease(interface);
    }
    IOObjectRelease(children);
    return count==1?id:0;
}
static bool desktopAvailable() {
    NSDictionary *s=CFBridgingRelease(CGSessionCopyCurrentDictionary());
    return s && ![s[@"CGSSessionScreenIsLocked"] boolValue] &&
        [s[(__bridge NSString *)kCGSessionOnConsoleKey] boolValue];
}
static NSString *const Companion=@"org.unixnu.tb710fu.TBPenPressure";

@interface OPDPenSession ()
@property(nonatomic,strong) NSTimer *timer;
@property(nonatomic,strong) OPDPenPaper *paper;
@property(nonatomic,copy,readwrite) NSString *statusText;
@property(nonatomic,strong) dispatch_source_t termination;
- (void)accept:(IOHIDValueRef)value;
- (void)event:(CGEventRef)event type:(CGEventType)type;
@end
static CGEventRef update(CGEventTapProxy,CGEventType type,CGEventRef event,void *context) {
    @autoreleasepool { [(__bridge OPDPenSession *)context event:event type:type]; }
    return event;
}
static void receive(void *ctx, IOReturn result, void *, IOHIDValueRef value) {
    if (result==kIOReturnSuccess && value) [(__bridge OPDPenSession *)ctx accept:value];
}
static void lost(void *ctx,IOReturn,void *,IOHIDDeviceRef) {
    [(__bridge OPDPenSession *)ctx event:nullptr type:kCGEventTapDisabledByUserInput];
}

@implementation OPDPenSession {
    Link link;
    IOHIDManagerRef manager;
    CFMachPortRef tap;
    CFRunLoopSourceRef source;
    double lastWrite;
    BOOL started,owned,restoreFailed,requestedClicks;
    NSData *lastReport;
    NSURL *output;
    dispatch_queue_t receipts;
    void (*oldTerm)(int);
}
- (instancetype)init {
    if((self=[super init])) {
        _statusText=@"未开启";
        _paper=[OPDPenPaper new];
    }
    return self;
}
- (BOOL)running { return started; }
- (BOOL)trusted { return AXIsProcessTrusted(); }
- (BOOL)desktopReady { return desktopAvailable(); }
- (BOOL)restorePending { return restoreFailed; }
- (BOOL)hasCompanion {
    return [NSRunningApplication runningApplicationsWithBundleIdentifier:Companion].count>0;
}
- (void)requestPermission {
    if(started) return;
    NSDictionary *options=@{(__bridge NSString *)kAXTrustedCheckOptionPrompt:@YES};
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
    if(!self.trusted) [NSWorkspace.sharedWorkspace openURL:
        [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"]];
    if(self.changed) self.changed();
}
- (NSString *)metricText {
    if(!link.matched && !link.changed && !link.points.fixed) return @"";
    NSString *text=[NSString stringWithFormat:@"落笔 %u 次 · 压力峰值 %.1f%%",
        link.matched,100*fmax(link.peak,link.points.peak)];
    return !link.taps.enabled ? text : [text stringByAppendingFormat:@" · 补双击 %u 次 · 分开 %u 次",
        link.taps.written,link.taps.split];
}
- (BOOL)showPaper {
    if(started && [self.paper show]) return YES;
    return NO;
}
- (void)accept:(IOHIDValueRef)v {
    if (started && !link.disabled) link.value(v);
    else link.clear();
}
- (void)event:(CGEventRef)e type:(CGEventType)t {
    if (t==kCGEventTapDisabledByTimeout || t==kCGEventTapDisabledByUserInput) {
        link.disabled=true; link.clear();return;
    }
    if (!started || link.disabled) { link.clear();return; }
    link.adjust(t,e);
}

// Like c6, keep a private aggregate receipt for testing. No event data,
// coordinates or application identifiers. IO stays off the event callback.
- (void)record:(NSString *)state {
    if(!output) {
        NSString *dir=[NSHomeDirectory() stringByAppendingPathComponent:@"Library/Caches/org.unixnu.OPDTouchControl.Pen"];
        struct stat st={};
        if((mkdir(dir.fileSystemRepresentation,0700) && errno!=EEXIST) || lstat(dir.fileSystemRepresentation,&st) ||
           !S_ISDIR(st.st_mode) || st.st_uid!=getuid() || (st.st_mode&077)) return;
        output=[NSURL fileURLWithPath:[dir stringByAppendingPathComponent:@"summary.json"]];
        receipts=dispatch_queue_create("org.unixnu.OPDTouchControl.Pen.stats",DISPATCH_QUEUE_SERIAL);
    }
    NSMutableDictionary *dict=[link.summary() mutableCopy];
    dict[@"status"]=state;
    dict[@"trusted"]=@(self.trusted);
    dict[@"running"]=@(started);dict[@"requestedClicks"]=@(requestedClicks);
    dict[@"inkOwner"]=@(owned);dict[@"restoreFailed"]=@(restoreFailed);
    NSData *d=[NSJSONSerialization dataWithJSONObject:dict options:NSJSONWritingSortedKeys error:nil];
    if(!d || [lastReport isEqual:d]) return;
    lastReport=d;
    NSURL *url=output;
    dispatch_async(receipts,^{ [d writeToURL:url atomically:YES]; });
}
- (void)finish:(NSString *)reason {
    started=NO;
    [self.timer invalidate]; self.timer=nil;
    if(source) { CFRunLoopRemoveSource(CFRunLoopGetMain(),source,kCFRunLoopCommonModes);CFRelease(source);source=nullptr; }
    if(tap) { CGEventTapEnable(tap,false);CFMachPortInvalidate(tap);CFRelease(tap);tap=nullptr; }
    if(manager) {
        IOHIDManagerUnscheduleFromRunLoop(manager,CFRunLoopGetMain(),kCFRunLoopCommonModes);
        IOHIDManagerRegisterInputValueCallback(manager,nullptr,nullptr);
        IOHIDManagerRegisterDeviceRemovalCallback(manager,nullptr,nullptr);
        IOHIDManagerClose(manager,kIOHIDOptionsTypeNone);CFRelease(manager);manager=nullptr;
    }
    if(link.pen) { CFRelease(link.pen);link.pen=nullptr; }
    link.clear();
    [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:self];
    [NSNotificationCenter.defaultCenter removeObserver:self];
    if(self.termination) {
        signal(SIGTERM,oldTerm);
        dispatch_source_cancel(self.termination);
        self.termination=nil;
    }
    if(owned) {
        const int ink=readInk();
        restoreFailed=ink!=0 && (ink!=1 || !setInk(0));
        if(!restoreFailed) owned=NO;
    }
    self.paper.armed=NO;
    self.statusText=restoreFailed?@"尚未恢复原来的落点模式":reason;
    [self record:restoreFailed?@"restore-failed":@"stopped"];
    if(self.changed) self.changed();
}
- (void)stop {
    if(started || owned) [self finish:@"已停止"];
}
- (void)pause {
    if(started || owned) [self finish:@"已暂停"];
}
- (void)changedFocus:(NSNotification *)note {
    if(!started) return;
    NSRunningApplication *left=note.userInfo[NSWorkspaceApplicationKey];
    link.deactivate(left?left.processIdentifier:0);
}
- (void)launch:(NSNotification *)note {
    NSRunningApplication *app=note.userInfo[NSWorkspaceApplicationKey];
    if(started && [app.bundleIdentifier isEqualToString:Companion])
        [self finish:@"检测到独立版，已停止 OPD 的笔压处理"];
}
- (void)paused:(NSNotification *)note { [self pause]; }
- (void)tick:(id)sender {
    if(!started) return;
    const double now=NSProcessInfo.processInfo.systemUptime;
    if(link.disabled || !tap || !CGEventTapIsEnabled(tap) || !self.trusted) {
        [self finish:@"系统笔压暂不可用，正在重试"];return;
    }
    if(readInk()!=1 || readInt("kern.tb710fu_pen")!=1 || !desktopAvailable()) {
        [self pause];return;
    }
    if(!lastWrite || now-lastWrite>=5) {
        if(self.hasCompanion) { [self finish:@"请先退出独立版 TBPenPressure"];return; }
        [self record:@"active"];lastWrite=now;
    }
    if(self.changed) self.changed();
}
- (void)configureClicks:(BOOL)clicks strict:(BOOL)strict {
    // Rotation and hot-plug may change the physical scale. Never guess a
    // millimetre scale for an external display. Pressure remains available.
    requestedClicks=clicks;
    const NSSize wh=NSScreen.screens.firstObject.frame.size;
    const bool calibrated=clicks && NSScreen.screens.count==1 && wh.width>0 && wh.height>0;
    link.taps.clear();
    link.taps.enabled=calibrated;
    link.taps.strict=calibrated && strict;
    if(calibrated) {
        link.taps.mmX=(wh.width>=wh.height?273.5:171.0)/wh.width;
        link.taps.mmY=(wh.width>=wh.height?171.0:273.5)/wh.height;
        link.taps.interval=(uint64_t)(fmin(0.5,NSEvent.doubleClickInterval)*1e9);
    }
    if(started) {
        self.statusText=calibrated?@"笔压与双击已生效":
            (clicks?@"系统笔压已生效，双击需内置单屏":@"系统笔压已生效");
        if(self.changed) self.changed();
    }
}
- (BOOL)device {
    manager=IOHIDManagerCreate(kCFAllocatorDefault,kIOHIDOptionsTypeNone);
    if (!manager) return NO;
    NSDictionary *match=@{@kIOHIDVendorIDKey:@0x17ef,@kIOHIDProductIDKey:@7,
        @kIOHIDDeviceUsagePageKey:@13,@kIOHIDDeviceUsageKey:@2,@kIOHIDTransportKey:@"SPI",
        @kIOHIDProductKey:@"TB710FU Stylus"};
    NSDictionary *element=@{@kIOHIDElementUsagePageKey:@13,@kIOHIDElementUsageKey:@0x30};
    IOHIDManagerSetDeviceMatching(manager,(__bridge CFDictionaryRef)match);
    IOHIDManagerSetInputValueMatching(manager,(__bridge CFDictionaryRef)element);
    IOHIDManagerRegisterInputValueCallback(manager,receive,(__bridge void *)self);
    IOHIDManagerRegisterDeviceRemovalCallback(manager,lost,(__bridge void *)self);
    IOHIDManagerScheduleWithRunLoop(manager,CFRunLoopGetMain(),kCFRunLoopCommonModes);
    if (IOHIDManagerOpen(manager,kIOHIDOptionsTypeNone)) return NO;
    NSSet *devices=CFBridgingRelease(IOHIDManagerCopyDevices(manager));
    if(devices.count!=1) return NO;
    link.pen=(IOHIDDeviceRef)CFRetain((__bridge CFTypeRef)devices.anyObject);
    link.service=penServiceID(link.pen);
    return link.service!=0;
}

- (NSString *)attach {
    copyAttached=(HID(*)(CGEventRef))dlsym(RTLD_DEFAULT,"CGEventCopyIOHIDEvent");
    if(!copyAttached) return @"当前系统无法核对内置笔来源";
    if(!desktopAvailable() || !self.trusted) return @"请在桌面允许 OPD 使用辅助功能";
    if(self.hasCompanion) return @"请先退出独立版 TBPenPressure";
    if(readInt("kern.tb710fu_pen")!=1 || ![self device]) return @"请打开手写笔，确认内置笔已就绪";
    CGEventMask mask=CGEventMaskBit(kCGEventLeftMouseDown)|CGEventMaskBit(kCGEventLeftMouseDragged)|
        CGEventMaskBit(kCGEventLeftMouseUp)|CGEventMaskBit(kCGEventTabletPointer);
    // Annotated events can carry a window ID. If missing, leave the
    // click count unchanged. Both modes are scoped to this GUI session.
    tap=CGEventTapCreate(kCGAnnotatedSessionEventTap,
                         kCGHeadInsertEventTap,kCGEventTapOptionDefault,mask,update,(__bridge void *)self);
    if(!tap) return @"请检查 OPD 的辅助功能权限";
    source=CFMachPortCreateRunLoopSource(kCFAllocatorDefault,tap,0);
    if(!source) return @"未能连接系统事件";
    if(restoreFailed) return @"无法启用原始落点，请检查手写笔状态";
    int mode=readInk();
    if(mode==0) {
        owned=YES;
        if(!setInk(1)) return @"无法启用原始落点，请检查手写笔状态";
    } else if(mode!=1) return @"无法启用原始落点，请检查手写笔状态";
    CFRunLoopAddSource(CFRunLoopGetMain(),source,kCFRunLoopCommonModes);
    lastWrite=0;
    started=YES;
    return nil;
}
- (BOOL)beginWithClicks:(BOOL)clicks strict:(BOOL)strict {
    if(started || owned || restoreFailed) return NO;
    link=Link{};
    NSString *error=[self attach];
    if(error) { [self finish:error];return NO; }
    [self configureClicks:clicks strict:strict];
    self.paper.armed=YES;
    NSNotificationCenter *center=NSWorkspace.sharedWorkspace.notificationCenter;
    [center addObserver:self selector:@selector(changedFocus:) name:NSWorkspaceDidDeactivateApplicationNotification object:nil];
    [center addObserver:self selector:@selector(launch:) name:NSWorkspaceDidLaunchApplicationNotification object:nil];
    for(NSString *key in @[NSWorkspaceSessionDidResignActiveNotification,NSWorkspaceWillSleepNotification,
                           NSWorkspaceScreensDidSleepNotification])
        [center addObserver:self selector:@selector(paused:) name:key object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(paused:)
        name:NSApplicationDidChangeScreenParametersNotification object:nil];
    // Keep the existing OPD termination path, including keyboard teardown.
    self.termination=dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL,SIGTERM,0,dispatch_get_main_queue());
    if(self.termination) {
        oldTerm=signal(SIGTERM,SIG_IGN);
        __weak OPDPenSession *weakSelf=self;
        dispatch_source_set_event_handler(self.termination,^{ [weakSelf stop]; [NSApp terminate:nil]; });
        dispatch_resume(self.termination);
    }
    self.timer=[NSTimer timerWithTimeInterval:1.5 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
    self.timer.tolerance=.25;
    [NSRunLoop.mainRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];
    [self tick:nil];
    return started;
}
@end
