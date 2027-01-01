// SPDX-License-Identifier: BSD-2-Clause-Patent
// Local AppKit target. Keep only the most recent start until the next down or
// the end of this bounded trial. Export counters, never locations, samples or keys.
#import <AppKit/AppKit.h>
#import "TBPenWindow.h"
#import "TBPenPrompt.h"
#include <stdlib.h>
#include <math.h>
#include <string.h>

@interface SampleView : NSView
@property BOOL interactive, pressed, moved, sawDragEvent;
@property NSPoint anchor;
@property double excursion, downTime;
@property unsigned fastPairs, closePairs, upDouble, shortContact, upClickLost;
@property NSPoint previousStart;
@property unsigned dragEvents, stationaryDrags, shortDrags, smallDrags, mediumDrags, nativeDouble;
@property unsigned firstZero, firstLight, firstLow, firstMid, firstHigh, firstMax;
@property unsigned downs, ups, taps, doubles, drags, tablet, ticks, paints;
@end

static void label(NSString *text, CGFloat size, CGFloat y, NSRect bounds, NSColor *color) {
    NSDictionary *attrs = @{NSFontAttributeName: [NSFont systemFontOfSize:size weight:NSFontWeightMedium],
                            NSForegroundColorAttributeName: color};
    NSSize s = [text sizeWithAttributes:attrs];
    [text drawAtPoint:NSMakePoint(floor(NSMidX(bounds) - s.width / 2), y) withAttributes:attrs];
}

@implementation SampleView
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (void)mouseDown:(NSEvent *)e {
    if (!_interactive) return;
    _pressed = YES;
    _moved = _sawDragEvent = NO;
    const double interval = e.timestamp - _downTime;
    // Drawing can occur after the double-click deadline with an earlier
    // event still queued. Compare two event timestamps, never the draw clock.
    if (_downs && interval >= 0 && interval <= [NSEvent doubleClickInterval]) {
        ++_fastPairs;
        if (hypot(_previousStart.x - e.locationInWindow.x,
                  _previousStart.y - e.locationInWindow.y) <= 4) ++_closePairs;
    }
    _previousStart = _anchor = e.locationInWindow;
    _downTime = e.timestamp;
    _excursion = 0;
    ++_downs;
    if (e.clickCount == 2) ++_nativeDouble;
    if (e.subtype == NSEventSubtypeTabletPoint) {
        ++_tablet;
        // Only compare the normalized AppKit reading. It is not necessarily
        // the raw value from the first HID packet.
        float p = e.pressure;
        if (!(p > 0)) ++_firstZero;
        else if (p <= 64.f / 8191.f) ++_firstLight;
        else if (p <= .125f) ++_firstLow;
        else if (p <= .5f) ++_firstMid;
        else if (p < .999f) ++_firstHigh;
        else ++_firstMax;
    }
    self.needsDisplay = YES;
}
- (void)measure:(NSEvent *)e {
    NSPoint now = e.locationInWindow;
    _excursion = fmax(_excursion, hypot(now.x - _anchor.x, now.y - _anchor.y));
    if (_excursion > 3 && !_moved) {
        _moved = YES;
        ++_drags;
    }
}
- (void)mouseDragged:(NSEvent *)e {
    if (!_interactive || !_pressed) return;
    // A tablet can send a drag event on a pressure-only change. Do not
    // conflate that with real travel or filter AppKit's own click count.
    if (!_sawDragEvent) ++_dragEvents;
    _sawDragEvent = YES;
    [self measure:e];
    self.needsDisplay = YES;
}
- (void)mouseUp:(NSEvent *)e {
    if (!_interactive) return;
    ++_ups;
    if (e.clickCount == 2) ++_upDouble;
    if (!e.clickCount) ++_upClickLost;
    if (_pressed && e.timestamp >= _downTime && e.timestamp - _downTime <= .18) ++_shortContact;
    if (_pressed) {
        [self measure:e];
        if (_sawDragEvent) {
            if (_excursion == 0) ++_stationaryDrags;
            else if (_excursion <= 1) ++_shortDrags;
            else if (_excursion <= 3) ++_smallDrags;
            else if (_excursion <= 8) ++_mediumDrags;
        }
        if (!_moved) {
            ++_taps;
            if (e.clickCount == 2) ++_doubles;
        }
    }
    // Count consecutive downs independently of the target's drag classification.
    _anchor = NSZeroPoint;
    _pressed = NO;
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    ++_paints;
    NSRect b = self.bounds;
    [[NSColor windowBackgroundColor] setFill];
    NSRectFill(b);
    NSColor *accent = _pressed ? NSColor.systemGreenColor : NSColor.systemBlueColor;
    [[accent colorWithAlphaComponent:0.14] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, 20, 51) xRadius:18 yRadius:18] fill];
    label(_interactive ? @"在窗口里用笔轻点、双击，再拖一笔" : @"内屏刷新测试", 18, 201, b, NSColor.labelColor);
    NSString *main = _interactive ? (_pressed ? (_moved ? @"拖动中" : @"已按下") : @"轻点这里") : @"画面更新中";
    label(main, 30, 125, b, accent);
    NSString *sub = _interactive ? [NSString stringWithFormat:@"按下 %u    轻点 %u    系统双击 %u    移动 %u",
        _downs, _taps, _nativeDouble, _drags] : @"测试结束后会自动关闭";
    label(sub, 16, 83, b, NSColor.labelColor);
    CGFloat x = NSMidX(b) - 7 + (NSWidth(b) / 2 - 32) * sin(_ticks / 12.0);
    [accent setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x, 18, 14, 14)] fill];
}
@end

@interface Trial : NSObject<NSApplicationDelegate>
@property(strong) TBPenTrialWindow *window;
@property(strong) SampleView *view;
@property NSInteger seconds;
@property BOOL interactive, measurePen;
@end

@implementation Trial
- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    NSRect frame = NSMakeRect(0, 0, 470, 248);
    _window = [[TBPenTrialWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled |
               NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
    _window.releasedWhenClosed = NO;
    _window.title = _interactive ? @"TB710FU · 笔尖检查" : @"TB710FU · 画面检查";
    _view = [[SampleView alloc] initWithFrame:frame];
    _view.interactive = _interactive;
    _window.contentView = _view;
    _window.ignoresMouseEvents = !_interactive;
    _window.measurePen = _measurePen;
    if (_measurePen) [_window beginPenStage];
    [_window center];
    [_window orderFrontRegardless];
    if (_interactive) { [NSApp activate]; [_window makeKeyAndOrderFront:nil]; }
    const NSTimeInterval start = NSProcessInfo.processInfo.systemUptime;
    [NSTimer scheduledTimerWithTimeInterval:1.0/24.0 repeats:YES block:^(NSTimer *timer) {
        if (NSProcessInfo.processInfo.systemUptime - start >= self.seconds) {
            [timer invalidate];
            [NSApp terminate:nil];
            return;
        }
        NSScreen *s = self.window.screen;
        if (self.view.ticks % 24 == 0 && s) {
            NSEdgeInsets i = s.safeAreaInsets;
            printf("frame=%.0fx%.0f insets=%.0f/%.0f/%.0f/%.0f paints=%u\n",
                   s.frame.size.width, s.frame.size.height, i.top, i.right, i.bottom, i.left,
                   self.view.paints);
            fflush(stdout);
        }
        ++self.view.ticks;
        self.view.needsDisplay = YES;
    }];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender { (void)sender; return YES; }
- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    [_window finishPenStage];
    [_window endPenTrial];
    _view.anchor = NSZeroPoint;
    _view.previousStart = NSZeroPoint;
    printf("summary down=%u up=%u tap=%u double=%u drag=%u tabletDown=%u paints=%u"
           " nativeDouble=%u dragEvents=%u still=%u to1pt=%u to3pt=%u to8pt=%u"
           " p0=%u pLight=%u pLow=%u pMid=%u pHigh=%u pMax=%u"
           " upDouble=%u upZero=%u shortContact=%u fastPairs=%u closePairs=%u doubleMs=%u\n",
           _view.downs, _view.ups, _view.taps, _view.doubles, _view.drags, _view.tablet, _view.paints,
           _view.nativeDouble, _view.dragEvents, _view.stationaryDrags, _view.shortDrags,
           _view.smallDrags, _view.mediumDrags, _view.firstZero, _view.firstLight, _view.firstLow,
           _view.firstMid, _view.firstHigh, _view.firstMax, _view.upDouble, _view.upClickLost,
           _view.shortContact, _view.fastPairs, _view.closePairs,
           (unsigned)lround([NSEvent doubleClickInterval] * 1000));
    fflush(stdout);
}
@end

enum { Ready, Hover, Feather, Normal, DoubleTap, Stroke, End };
static const int times[End]={120,6,14,13,15,9};
static const char *step[End]={"ready","hover","light","normal","double","drag"};
static NSString *title(int stage) {
    return @[@"用笔按一下圆心，抬笔开始",@"笔尖靠近圆心，悬停，不接触",
             @"很轻地点 5 次，不补点",@"普通力度点 5 次，不补点",
             @"同一位置双击 3 组，组间稍停",@"按住圆心，向右拖动一次再抬起"][stage];
}
@interface GuideView : SampleView
@property int stage;
@property double until;
@property Metrics start;
@property BOOL begin, pressureSeen;
@property unsigned pressureMoves, pressureGestures, near8, near12;
@property unsigned pointEvents, pointPressure, pointButtons, pointDown, pointUp, pointTilt;
@property unsigned movedTablet;
@property BOOL pointHeld;
@property unsigned dragTo4, dragTo6, dragTo12, dragFar, cancelledTiny, firstShift, firstJump;
@end
@implementation GuideView
// AppKit can deliver a tablet point on its own, or as the subtype of a mouse
// event. Keep these distinct. Retain counters only, never user coordinates.
- (void)tabletPoint:(NSEvent *)e {
    if (e.type != NSEventTypeTabletPoint) return;
    ++_pointEvents;
    _pointPressure += e.pressure > 0;
    const BOOL primary = (e.buttonMask & 1) != 0;
    _pointButtons += primary;
    _pointDown += primary && !_pointHeld;
    _pointUp += !primary && _pointHeld;
    _pointHeld = primary;
    NSPoint tilt = e.tilt;
    _pointTilt += tilt.x != 0 || tilt.y != 0;
}
- (void)mouseMoved:(NSEvent *)e {
    if (e.subtype != NSEventSubtypeTabletPoint) return;
    ++_movedTablet;
}
- (void)mouseDown:(NSEvent *)e {
    if (self.downs && e.timestamp>=self.downTime && e.timestamp-self.downTime <= NSEvent.doubleClickInterval) {
        double dx=self.previousStart.x-e.locationInWindow.x,dy=self.previousStart.y-e.locationInWindow.y;
        _near8+=hypot(dx,dy)<=8;
        _near12+=hypot(dx,dy)<=12;
    }
    _pressureSeen=NO;
    [super mouseDown:e];
}
- (void)mouseDragged:(NSEvent *)e {
    if (self.pressed && !self.sawDragEvent) {
        double d=hypot(self.anchor.x-e.locationInWindow.x,self.anchor.y-e.locationInWindow.y);
        _firstShift+=d>1; _firstJump+=d>3;
    }
    if (self.pressed && e.subtype==NSEventSubtypeTabletPoint && e.pressure>0) {
        if (!_pressureSeen) ++_pressureGestures;
        _pressureSeen=YES;
        ++_pressureMoves;
    }
    [super mouseDragged:e];
}
- (void)mouseUp:(NSEvent *)e {
    BOOL pressed=self.pressed;
    [super mouseUp:e];
    if (!pressed) return;
    if (_stage==Ready) _begin=YES;
    if (self.excursion<=4) ++_dragTo4;
    else if (self.excursion<=6) ++_dragTo6;
    else if (self.excursion<=12) ++_dragTo12;
    else ++_dragFar;
    if (!e.clickCount && self.excursion<=3) ++_cancelledTiny;
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    self.paints++;
    NSRect b=self.bounds;
    [NSColor.windowBackgroundColor setFill];NSRectFill(b);
    NSColor *accent=self.pressed ? NSColor.systemGreenColor : NSColor.systemBlueColor;
    double left=MAX(0,_until-NSProcessInfo.processInfo.systemUptime);
    NSString *stage = _stage==Ready ? @"准备" : [NSString stringWithFormat:@"第 %d / 5 项",_stage];
    label([NSString stringWithFormat:@"%@     %.0f 秒",stage,ceil(left)],16,327,b,accent);
    label(title(_stage),24,279,b,NSColor.labelColor);
    NSPoint mid=NSMakePoint(NSMidX(b),NSMidY(b)-7);
    for (int r=55;r>5;r-=22) {
        [[accent colorWithAlphaComponent:r==55?.10:(r==33?.28:1)] setFill];
        [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(mid.x-r,mid.y-r,2*r,2*r)] fill];
    }
    label(_stage==Ready?@"开始后按屏幕提示做，最后自动关闭":@"完成当前动作后请停笔，等下一项",16,47,b,NSColor.secondaryLabelColor);
    [accent setFill];
    NSRectFill(NSMakeRect(0,0,b.size.width*MIN(1,left/times[_stage]),5));
}
- (void)finish {
    Metrics m=counts();
    printf("stage=%s valid=%d",step[_stage],metricsComparable(_start,m));
    reportChanges(_start,m);
    printf(" point=%u pointPressure=%u pointButton=%u pointDown=%u pointUp=%u pointTilt=%u movedTablet=%u",
           _pointEvents, _pointPressure, _pointButtons, _pointDown, _pointUp, _pointTilt,
           _movedTablet);
    printf(" down=%u up=%u tablet=%u p0=%u nonzeroMoves=%u nonzeroContacts=%u tap=%u drag=%u upZero=%u tinyZero=%u nativeDouble=%u upDouble=%u pairs=%u near4=%u near8=%u near12=%u short=%u firstGT1=%u firstGT3=%u to1=%u to3=%u le4=%u to6=%u to12=%u far=%u held=%d\n",
       self.downs,self.ups,self.tablet,self.firstZero,_pressureMoves,_pressureGestures,self.taps,self.drags,self.upClickLost,_cancelledTiny,self.nativeDouble,self.upDouble,self.fastPairs,self.closePairs,_near8,_near12,self.shortContact,_firstShift,_firstJump,self.shortDrags,self.smallDrags,_dragTo4,_dragTo6,_dragTo12,_dragFar,self.pressed);
    self.anchor=NSZeroPoint; self.previousStart=NSZeroPoint;
    fflush(stdout);
}
@end
@interface Guide : NSObject<NSApplicationDelegate>
@property(strong) TBPenTrialWindow *window;
@property(strong) GuideView *sample;
@property BOOL hid, focused;
@end
@implementation Guide
- (void)startStage:(int)stage {
    if (stage>=End) { [NSApp terminate:nil]; return; }
    _sample=[[GuideView alloc] initWithFrame:NSMakeRect(0,0,650,370)];
    _sample.stage=stage;
    _sample.interactive=YES;
    _sample.start=counts();
    _sample.until=NSProcessInfo.processInfo.systemUptime+times[stage];
    _window.contentView=_sample;
    [_window beginPenStage];
}
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    _window=[[TBPenTrialWindow alloc] initWithContentRect:NSMakeRect(0,0,650,370)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
    _window.releasedWhenClosed=NO;
    _window.measurePen=_hid;
    _window.localOnly=!_hid;
    _window.acceptsMouseMovedEvents=YES;
    _window.title=_hid ? @"TB710FU · 笔测试 · 含设备报告" : @"TB710FU · 笔测试 · 窗口与计数";
    [self startStage:Ready];
    [_window center]; [NSApp activate]; [_window makeKeyAndOrderFront:nil];
    [NSTimer scheduledTimerWithTimeInterval:0.08 repeats:YES block:^(NSTimer *timer) {
        GuideView *v=self.sample;
        double now=NSProcessInfo.processInfo.systemUptime;
        // Never let a background run stand in for a missed contact.
        if (self.window.isKeyWindow && NSApp.active) self.focused=YES;
        if ((!self.window.measurePen && !self.window.localOnly) ||
            (self.focused && (!self.window.isKeyWindow || !NSApp.active))) {
            [timer invalidate];
            puts("guide-interrupted");
            [NSApp terminate:nil];
            return;
        }
        if (v.begin || (now>=v.until && (!v.pressed || now>v.until+3))) {
            [v finish];
            [self.window finishPenStage];
            if ((v.stage==Ready && !v.begin) || v.stage+1==End || v.pressed) {
                [timer invalidate]; [NSApp terminate:nil]; return;
            }
            [self startStage:v.stage+1];
        } else v.needsDisplay=YES;
    }];
    printf("guide-ready\n");fflush(stdout);
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { (void)app; return YES; }
- (void)applicationWillTerminate:(NSNotification *)note {
    (void)note;
    [_window endPenTrial];
}
@end

@interface PromptView : GuideView
@property unsigned number, group;
@property BOOL taking;
@end

@implementation PromptView
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    NSRect b=self.bounds;
    [NSColor.windowBackgroundColor setFill];
    NSRectFill(b);
    if (self.stage==Ready) {
        NSColor *startColor=self.pressed ? NSColor.systemGreenColor : NSColor.systemBlueColor;
        label([NSString stringWithFormat:@"准备  %.0f 秒",ceil(fmax(0,self.until-NSProcessInfo.processInfo.systemUptime))],
              17,318,b,startColor);
        label(@"用手指轻点圆心，抬手开始",24,270,b,NSColor.labelColor);
        [startColor setFill];
        [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(NSMidX(b)-28,NSMidY(b)-28,56,56)] fill];
        label(@"之后按提示用笔，每次只落笔一次，共 20 次",17,62,b,NSColor.secondaryLabelColor);
        return;
    }
    NSColor *accent=_taking ? NSColor.systemBlueColor : NSColor.tertiaryLabelColor;
    label([NSString stringWithFormat:@"笔尖试验  %u / 20",_number],17,318,b,accent);
    NSArray<NSString *> *instructions=@[@"轻点一下，立即抬笔",@"重一点，立即抬笔",
        @"轻按半秒，再抬笔",@"重按半秒，再抬笔"];
    label(_taking ? instructions[_group] : @"抬起笔尖，等待提示",24,270,b,NSColor.labelColor);
    [accent setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(NSMidX(b)-20,NSMidY(b)-20,40,40)] fill];
    label(@"在圆心操作一次，无响应也不要补点",17,62,b,NSColor.secondaryLabelColor);
}
@end

@interface PromptGuide : NSObject<NSApplicationDelegate>
@property BOOL finePressure;
@end

@implementation PromptGuide {
    TBPenTrialWindow *_window;
    PromptView *_sample;
    TBPenPromptSummary _summary;
    TBPenPromptFineSummary _fineSummary;
    Metrics _start;
    unsigned _attempt, _group;
    double _readySince, _cutoff, _quiet;
    BOOL _taking, _focused;
    const char *_stop;
}
- (void)prepareView {
    _sample=[[PromptView alloc] initWithFrame:NSMakeRect(0,0,650,370)];
    _sample.number=MIN(20u,_attempt+1);
    _sample.stage=Feather;
    _sample.interactive=YES;
    _window.contentView=_sample;
}
- (void)tick:(NSTimer *)timer {
    const double now=NSProcessInfo.processInfo.systemUptime;
    if (_sample.stage==Ready) {
        if (now>=_sample.until) {
            _stop="readyTimeout";
            [timer invalidate];
            [NSApp terminate:nil];
            return;
        }
        _sample.needsDisplay=YES;
        if (!_sample.begin || _sample.pressed || !_window.isKeyWindow || !NSApp.active) return;
        Metrics state=counts();
        if (!tbPenPromptNative(state)) {
            _stop="mode";
            [timer invalidate];
            [NSApp terminate:nil];
            return;
        }
        // Do not open the HID observer until the operator has released Start.
        _window.measurePen=YES;
        [_window beginPenStage];
        _readySince=now;
        [self prepareView];
        return;
    }
    TBPenObservation o=[_window penObservation];
    _focused|=o.focused;
    if (!_window.measurePen || (_focused && (!o.focused || !o.ready)) ||
        (!_taking && now-_readySince>10)) {
        _stop=o.focused ? (o.ready ? "waitTimeout" : "device") : "focus";
        if (_taking) {
            ++_summary.discarded[_group][o.focused ? TBPenPromptDevice : TBPenPromptFocus];
            ++_attempt;
            _taking=NO;
        }
        [timer invalidate];
        [NSApp terminate:nil];
        return;
    }
    if (!_taking) {
        if (!o.focused || !o.ready || o.hid.down || o.hid.awaitLift || o.window.live ||
            now-fmax(_readySince,o.lastEdge)<_quiet) return;
        _start=counts();
        if (!tbPenPromptNative(_start)) {
            _stop="mode";
            [timer invalidate];
            [NSApp terminate:nil];
            return;
        }
        // Five interleaved blocks. Every instruction appears once per block.
        static const unsigned order[]={0,3,1,2};
        _group=(order[_attempt%4]+_attempt/4)%TBPenPromptGroups;
        [_window beginPenStage];
        [self prepareView];
        _sample.group=_group;
        _sample.taking=_taking=YES;
        _sample.needsDisplay=YES;
        _cutoff=now+2.8;
        return;
    }
    if (now<_cutoff) return;
    if (_sample.taking) { _sample.taking=NO; _sample.needsDisplay=YES; }
    if (now-fmax(_cutoff,o.lastEdge)<_quiet || o.hid.down || o.hid.awaitLift || o.window.live) {
        if (now<_cutoff+_quiet+3) return;
        // Late or missing edges remain visible to the validity checks.
    }
    Metrics end=counts();
    enum TBPenPromptResult result=tbPenPromptAdd(&_summary,_group,o,_start,end,_cutoff,_sample.downs,_sample.ups,
                                                _sample.drags,_sample.firstJump,_sample.tablet);
    if (self.finePressure && result==TBPenPromptValid) tbPenPromptFineAdd(&_fineSummary,_group,o);
    ++_attempt;
    _taking=NO;
    if (!tbPenPromptNative(end)) _stop="mode";
    if (_attempt==20 || _stop) {
        [timer invalidate];
        [NSApp terminate:nil];
        return;
    }
    _readySince=now-_quiet;
    [self prepareView];
}
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    _quiet=fmax(.35,NSEvent.doubleClickInterval);
    _readySince=NSProcessInfo.processInfo.systemUptime;
    _window=[[TBPenTrialWindow alloc] initWithContentRect:NSMakeRect(0,0,650,370)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
    _window.releasedWhenClosed=NO;
    _window.finePressure=self.finePressure;
    _window.title=@"TB710FU · 逐笔检查";
    [self prepareView];
    _sample.stage=Ready;
    _sample.until=_readySince+times[Ready];
    [_window center]; [NSApp activate]; [_window makeKeyAndOrderFront:nil];
    [NSTimer scheduledTimerWithTimeInterval:.06 repeats:YES block:^(NSTimer *timer) { [self tick:timer]; }];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { (void)app; return YES; }
- (void)applicationWillTerminate:(NSNotification *)note {
    (void)note;
    [_window endPenTrial];
    if (_taking) { ++_summary.discarded[_group][TBPenPromptFocus]; ++_attempt; _stop="closed"; }
    static const char *const groups[]={"lightShort","firmShort","lightLong","firmLong"};
    static const char *const reasons[]={"valid","focus","device","mode","report","held","noContact",
                                       "multiple","driver","late","window"};
    const bool complete=_attempt==20 && !_stop;
    printf("penPrompts version=2 maxPressure=8191 complete=%d prompts=%u quietMs=%u stop=%s\n",complete,_attempt,
           (unsigned)lround(_quiet*1000),_stop ? _stop : complete ? "done" : "closed");
    for (unsigned g=0;g<TBPenPromptGroups;g++) {
        for (unsigned p=0;p<TBPenRawPeaks;p++) for (unsigned t=0;t<TBPenPromptBands;t++)
            for (unsigned r=0;r<TBPenPromptBands;r++) for (unsigned w=0;w<TBPenPromptBands;w++) {
                TBPenPromptCell c=_summary.cells[g][p][t][r][w];
                if (c.count) printf("penCell group=%s wirePeakBand=%u durationBand=%u wireRises=%u windowPairs=%u"
                    " count=%u firstWireHigh=%u movedGT3=%u firstGT3=%u dupDown=%u dupUp=%u tabletDown=%u\n",
                    groups[g],p,t,r,w,c.count,c.firstHigh,c.moved,c.firstJump,c.dupDown,c.dupUp,c.tabletDown);
            }
        for (unsigned i=1;i<TBPenPromptResults;i++) if (_summary.discarded[g][i])
            printf("penDiscard group=%s reason=%s count=%u\n",groups[g],reasons[i],_summary.discarded[g][i]);
    }
    if (self.finePressure) tbPenPromptFineWrite(stdout,&_fineSummary,groups);
    fflush(stdout);
}
@end

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc==2 && !strcmp(argv[1],"--self-test")) return tbPenMetricsTest() || tbPenTraceSelfTest();
        if (argc==2 && !strcmp(argv[1],"--pen-check")) {
            Metrics state=counts();
            printf("driver=%d routeFields=%d maxPressure=%d",state.ok,state.routes,state.ok ? 8191 : 0);
            if (state.ok && state.routes) printf(" request=%u active=%u",state.value[Requested],state.value[Active]);
            putchar('\n');
            return state.ok ? 0 : 1;
        }
        if (argc==2 && (!strcmp(argv[1],"--pen-guide") || !strcmp(argv[1],"--pen-guide-hid"))) {
            if (!counts().ok) { fprintf(stderr,"Missing or incompatible pen status\n"); return 2; }
            __attribute__((objc_precise_lifetime)) Guide *guide=[Guide new];
            guide.hid=!strcmp(argv[1],"--pen-guide-hid");
            NSApplication *app=[NSApplication sharedApplication];
            [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
            app.delegate=guide;
            [app run];
            return 0;
        }
        bool finePressure=argc==3 && !strcmp(argv[2],"--fine-pressure");
        if ((argc==2 || finePressure) && !strcmp(argv[1],"--pen-prompts")) {
            Metrics state=counts();
            if (!tbPenPromptNative(state)) {
                fprintf(stderr,"The pen prompt guide requires native 8191 pressure counters\n");
                return 2;
            }
            __attribute__((objc_precise_lifetime)) PromptGuide *guide=[PromptGuide new];
            guide.finePressure=finePressure;
            NSApplication *app=[NSApplication sharedApplication];
            [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
            app.delegate=guide;
            [app run];
            return 0;
        }
        char *end = NULL;
        long seconds = argc == 3 ? strtol(argv[2], &end, 10) : 0;
        if (seconds < 2 || seconds > 120 || !end || *end ||
            (strcmp(argv[1], "--pen") && strcmp(argv[1], "--pen-path") && strcmp(argv[1], "--motion"))) {
            fprintf(stderr, "Usage: tb710fu-target --pen|--pen-path|--motion SECONDS (2-120) or --pen-check|--pen-guide|--pen-guide-hid|--pen-prompts [--fine-pressure]|--self-test\n");
            return 2;
        }
        __attribute__((objc_precise_lifetime)) Trial *trial = [Trial new];
        trial.seconds = seconds;
        trial.measurePen = !strcmp(argv[1], "--pen-path");
        trial.interactive = trial.measurePen || !strcmp(argv[1], "--pen");
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        app.delegate = trial;
        [app run];
    }
    return 0;
}
