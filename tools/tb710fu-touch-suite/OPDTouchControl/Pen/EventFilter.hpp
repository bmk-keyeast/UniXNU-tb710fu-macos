// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Signed-in OPD session filter. Follows the built-in pen switch.
// No synthetic clicks, cursor changes, or key events. Always return the
// original event and leave every non-stylus source alone.
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <IOKit/hid/IOHIDManager.h>
#import <IOKit/hid/IOHIDKeys.h>
#import <IOKit/IOKitLib.h>
#import <mach/mach_time.h>
#include <cassert>
#include <cmath>
#include <dlfcn.h>
#include "Force.hpp"
#include "Tap.hpp"
#include <sys/sysctl.h>

static bool missingForce(double v) {
    // Only two values were observed for this 13-bit device in broken
    // windows. One 16-bit unit is below the first valid 13-bit level.
    return v==0 || fabs(v-1./65535.)<1.e-10;
}
static bool isPoint(CGEventRef e) {
    return CGEventGetIntegerValueField(e,kCGMouseEventSubtype)==kCGEventMouseSubtypeTabletPoint;
}
using HID = const void *;
extern "C" unsigned IOHIDEventGetType(HID);
extern "C" uint64_t IOHIDEventGetSenderID(HID);
extern "C" CFArrayRef IOHIDEventGetChildren(HID);
static HID (*copyAttached)(CGEventRef);
@protocol StylusData
- (double)digitizerPressure;
@end
static uint64_t uptimeNs(uint64_t mach) {
    static mach_timebase_info_data_t scale={};
    if (!scale.denom) mach_timebase_info(&scale);
    if (!scale.denom) return 0;
    return (uint64_t)((__uint128_t)mach*scale.numer/scale.denom);
}
static double namedPressure(HID event) {
    if (!event || IOHIDEventGetType(event)!=11) return 0;
    id<StylusData> object=(__bridge id<StylusData>)event;
    if (![(id)object respondsToSelector:@selector(digitizerPressure)]) return 0;
    double v=object.digitizerPressure;
    return v>0 && v<=1?v:0;
}
struct TapRepair {
    StylusPair pair;
    double mmX=0, mmY=0;
    uint64_t interval=0;
    int64_t window=0, app=0, sequence=0;
    bool enabled=false,strict=false,separating=false;
    unsigned split=0,splitUp=0,splitFailed=0,farCandidate=0;
    unsigned written=0, completed=0, noWindow=0, switchWindow=0, blocked=0, checked=0;
    unsigned upZero=0, upOne=0,upNative=0, upOther=0, upCanceled=0,upFailed=0;
    unsigned originalNear=0,originalFar=0,originalIneligible=0;
    void clear() {
        pair.clear();
        window=app=sequence=0;separating=false;
    }
    static int64_t targetWindow(CGEventRef e) {
        int64_t w=CGEventGetIntegerValueField(e,kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent);
        if(w<=0) w=CGEventGetIntegerValueField(e,kCGMouseEventWindowUnderMousePointer);
        return w;
    }
    void apply(CGEventType type,CGEventRef e,bool genuine) {
        if(!enabled || !e) return;
        const bool down=type==kCGEventLeftMouseDown, up=type==kCGEventLeftMouseUp;
        if(!down && !up && type!=kCGEventLeftMouseDragged) return;
        if((down && !genuine) || (!down && !pair.pressed)) { clear();return; }
        auto flags=CGEventGetFlags(e);
        if(!isPoint(e) || (flags & (kCGEventFlagMaskCommand|kCGEventFlagMaskControl|
                                   kCGEventFlagMaskShift|kCGEventFlagMaskAlternate)) ||
           (CGEventGetIntegerValueField(e,kCGTabletEventPointButtons) & ~1LL)) {
            ++blocked;clear();return;
        }
        const int64_t pid=CGEventGetIntegerValueField(e,kCGEventTargetUnixProcessID);
        const int64_t w=targetWindow(e);
        const int64_t number=CGEventGetIntegerValueField(e,kCGMouseEventNumber);
        const int64_t dev=CGEventGetIntegerValueField(e,kCGTabletEventDeviceID);
        const auto time=CGEventGetTimestamp(e);
        const CGPoint pos=CGEventGetLocation(e);
        const double x=pos.x*mmX,y=pos.y*mmY;
        int count=(int)CGEventGetIntegerValueField(e,kCGMouseEventClickState);
        if(down) {
            ++checked;
            if(w<=0 || pid<=0) { ++noWindow;clear();return; }
            if(window && (w!=window || app!=pid)) { ++switchWindow;clear(); }
            window=w;app=pid;sequence=number;
            separating=false;
            const bool far=pair.farNative(time,dev,x,y,count,interval);
            farCandidate+=far;
            if(count==2) {
                if(!pair.qualified || !pair.lift || time<pair.lift || time-pair.start>interval)
                    ++originalIneligible;
                else if(pair.within(x,y,StylusPair::landingMM)) ++originalNear;
                else ++originalFar;
            }
            if(pair.down(time,dev,x,y,count,true,interval)==StylusPair::Promote) {
                CGEventSetIntegerValueField(e,kCGMouseEventClickState,2);
                if(CGEventGetIntegerValueField(e,kCGMouseEventClickState)==2) ++written;
                else clear();
            } else if(strict && far && pair.pressed) {
                CGEventSetIntegerValueField(e,kCGMouseEventClickState,1);
                separating=CGEventGetIntegerValueField(e,kCGMouseEventClickState)==1;
                if(separating) ++split; else ++splitFailed;
            }
        } else {
            if((w>0 && w!=window) || (pid>0 && pid!=app) ||
               (up && sequence && number && sequence!=number)) {
                ++switchWindow;clear();return;
            }
            // macOS may clear the release count after tiny drag packets.
            // Only finish a repaired short second tap. A real drag, timeout,
            // app/window change or missing matching down must never qualify.
            if(pair.repaired && (time<pair.start || time-pair.start>180000000 ||
                                 !pair.within(x,y,StylusPair::driftMM))) {
                ++upCanceled;pair.repaired=false;
            }
            auto action=pair.point(time,dev,x,y,up);
            if(separating && !pair.pressed) {
                separating=false;
                // A zero is meaningful on a drag release. In this branch
                // only mirror a native two on a validated matching lift.
                if(up && pair.lift==time && time && count==2) {
                    CGEventSetIntegerValueField(e,kCGMouseEventClickState,1);
                    if(CGEventGetIntegerValueField(e,kCGMouseEventClickState)==1) ++splitUp;
                    else ++splitFailed;
                }
                return;
            }
            if(action==StylusPair::Promote && up) {
                if(count==2) { ++upNative;return; }
                if(count==0) ++upZero;
                else if(count==1) ++upOne;
                else { ++upOther;return; }
                CGEventSetIntegerValueField(e,kCGMouseEventClickState,2);
                if(CGEventGetIntegerValueField(e,kCGMouseEventClickState)==2) ++completed;
                else ++upFailed;
            }
        }
    }
    NSDictionary *stats() const {
        return @{@"enabled":@(enabled),@"strict":@(strict),@"farCandidate":@(farCandidate),
                 @"split":@(split),@"splitUp":@(splitUp),@"splitFailed":@(splitFailed),
                 @"checked":@(checked), @"native":@(pair.native),
                 @"added":@(written), @"completed":@(completed), @"noWindow":@(noWindow),
                 @"differentWindow":@(switchWindow), @"blocked":@(blocked), @"far":@(pair.far),
                 @"moved":@(pair.movement), @"delayed":@(pair.delayed), @"long":@(pair.longPress),
                 @"early":@(pair.early),@"upZero":@(upZero),@"upOne":@(upOne),
                 @"upNative":@(upNative),@"upOther":@(upOther),@"upCanceled":@(upCanceled),
                 @"upFailed":@(upFailed),@"nativeNear":@(originalNear),@"nativeFar":@(originalFar),
                 @"nativeIneligible":@(originalIneligible)};
    }
};

// AppKit can deliver a standalone tablet point in addition to the mouse
// subtype. Qt consumes the former on this machine. It has its own device
// field and must never be used to create a mouse contact or a click.
struct TabletStream {
    unsigned seen=0,tips=0,hover=0,penSource=0,other=0,missing=0,linked=0;
    unsigned loose=0,wrongDevice=0,wrongOrigin=0,wrongTime=0,native=0,stale=0;
    unsigned fixed=0,partial=0,held=0,zeroDevice=0,changedID=0,unavailable=0;
    uint64_t start=0,last=0;
    int64_t boundDevice=0;
    bool bound=false;
    double peak=0;
    void clear() { start=last=0;boundDevice=0;bound=false; }
    bool paired(const PenContact &c,uint64_t ns,int64_t dev,
                int64_t src,int64_t origin,uint64_t now,uint64_t arrival) {
        if(!c.start || !ns || !c.last || !arrival) { ++loose;return false; }
        if(src!=origin) { ++wrongOrigin;return false; }
        if(ns<c.start || (ns>c.last && ns-c.last>42000000) ||
           (ns<c.last && c.last-ns>42000000) ||
           now<arrival || now-arrival>80000000) { ++wrongTime;return false; }
        if(c.start!=start) { clear();start=c.start; }
        if((bound && dev!=boundDevice) || (c.device && c.device!=dev)) {
            ++wrongDevice;return false;
        }
        // Some systems do not set a device ID on the mouse half. Bind a
        // different tablet ID only on a time-coincident verified report.
        if(!bound && !c.device && dev &&
            (ns>c.last ? ns-c.last : c.last-ns)>5000000) { ++wrongTime;return false; }
        if(last && ns<last && last-ns>5000000) { ++wrongTime;return false; }
        boundDevice=dev;bound=true;
        if(ns>last) last=ns;
        return true;
    }
    NSDictionary *stats() const {
        return @{@"seen":@(seen),@"tip":@(tips),@"hover":@(hover),@"verified":@(penSource),
          @"foreign":@(other),@"missingHID":@(missing),@"linked":@(linked),@"noDown":@(loose),
          @"wrongDevice":@(wrongDevice),@"wrongOrigin":@(wrongOrigin),@"wrongTime":@(wrongTime),
          @"native":@(native),@"stale":@(stale),@"corrected":@(fixed),@"fractional":@(partial),
          @"held":@(held),@"zeroID":@(zeroDevice),@"differentID":@(changedID),@"unavailable":@(unavailable),
          @"peak":@(peak)};
    }
};

struct Link {
    uint64_t service=0;
    IOHIDDeviceRef pen=nullptr;
    PenContact contact;
    TapRepair taps;
    TabletStream points;
    unsigned reorders=0, attrBreak=0;
    int64_t origin=0, recipient=0;
    unsigned retained=0, departed=0, targetChanges=0, skippedPoint=0;
    // A click in an inactive window can arrive before Workspace notifies
    // us that the *old* app resigned. Protect the new recipient's stroke.
    void deactivate(int64_t leaving) {
        if(recipient>0 && leaving>0 && recipient!=leaving) {
            if(contact.start) ++retained;
            return;
        }
        if(contact.start) ++departed;
        clear();
    }
    uint64_t arrival=0;
    PenForceHistory history;
    unsigned sourceCount=0, matched=0, unattached=0, unverified=0, stale=0;
    unsigned native=0, first=0, continued=0, changed=0, sampleCount=0;
    unsigned drops=0, held=0, fullHold=0, initial=0, release=0, absent=0;
    bool disabled=false;
    unsigned primaryMouse=0, dragIn=0, buttonsUp=0, foreignType=0, badDevice=0, badTime=0;
    unsigned downFixed=0, dragFixed=0, fractional=0, full=0;
    double peak=0, rawPeak=0, tabletNativePeak=0, mousePeak=0;
    void clear() {
        contact.end();
        history.reset();taps.clear();points.clear();origin=recipient=0;arrival=0;
    }
    void value(IOHIDValueRef v) {
        IOHIDElementRef e=IOHIDValueGetElement(v);
        if (!e || !pen || IOHIDElementGetDevice(e)!=pen || IOHIDElementGetUsagePage(e)!=13 ||
            IOHIDElementGetUsage(e)!=0x30 || IOHIDElementGetReportID(e)!=4 ||
            IOHIDElementGetLogicalMin(e)!=0 || IOHIDElementGetLogicalMax(e)!=8191) return;
        const auto raw=IOHIDValueGetIntegerValue(v);
        if(history.add(uptimeNs(IOHIDValueGetTimeStamp(v)),raw)) {
            ++sampleCount;rawPeak=fmax(rawPeak,raw/8191.0);
        }
    }
    // Only a real down with an attached digitizer from the exact event
    // service may start a sequence. The associated device ID must then
    // remain the same. A lift can never be changed into a press.
    void adjust(CGEventType type,CGEventRef e) {
        if(!e || disabled) return;
        const int64_t target=CGEventGetIntegerValueField(e,kCGEventTargetUnixProcessID);
        if(recipient>0 && target>0 && target!=recipient) {
            if(type==kCGEventTabletPointer) { ++skippedPoint;return; }
            if(type!=kCGEventLeftMouseDown) { ++targetChanges;clear();return; }
            // Do not carry a prior click pairing across applications.
            // Leave the pressure queue intact: the new pen report can
            // already be in it. Its timestamps must pass the down gate.
            taps.clear();contact.end();points.clear();recipient=0;
        }
        if(type==kCGEventTabletPointer) { tabletPoint(e);return; }
        if(type==kCGEventLeftMouseDown || type==kCGEventLeftMouseUp) points.clear();
        const auto before=matched;
        pressure(type,e);
        if(type==kCGEventLeftMouseDown) recipient=matched>before?target:0;
        taps.apply(type,e,matched>before);
    }
    void tabletPoint(CGEventRef e) {
        if(CGEventGetType(e)!=kCGEventTabletPointer) return;
        ++points.seen;
        if(!(CGEventGetIntegerValueField(e,kCGTabletEventPointButtons)&1)) {
            ++points.hover;return;
        }
        ++points.tips;
        if(!missingForce(CGEventGetDoubleValueField(e,kCGTabletEventPointPressure))) {
            ++points.native;return;
        }
        const int64_t dev=CGEventGetIntegerValueField(e,kCGTabletEventDeviceID);
        const int64_t src=CGEventGetIntegerValueField(e,kCGEventSourceUnixProcessID);
        const auto ns=CGEventGetTimestamp(e);
        if(!dev) ++points.zeroDevice;
        if(contact.start && dev!=contact.device) ++points.changedID;
        double p=0;
        HID h=copyAttached?copyAttached(e):nullptr;
        if(h) {
            const bool exact=service && IOHIDEventGetType(h)==11 && IOHIDEventGetSenderID(h)==service;
            if(exact) {
                ++points.penSource;
                CFArrayRef children=IOHIDEventGetChildren(h);
                if(children && CFArrayGetCount(children)==1)
                    p=namedPressure(CFArrayGetValueAtIndex(children,0));
                if(!p) p=namedPressure(h);
            }
            CFRelease(h);
            if(!exact) { ++points.other;return; }
        } else ++points.missing;
        if(!p) {
            // Never use raw pressure from another stroke. The two streams
            // can interleave and have independent timestamps.
            if(!points.paired(contact,ns,dev,src,origin,uptimeNs(mach_absolute_time()),arrival)) return;
            ++points.linked;
            auto state=history.read(ns,contact.start,contact.initial,p);
            if(state==PenForceHistory::Held) ++points.held;
            if(state==PenForceHistory::Released) points.clear();
        }
        if(!(p>0 && p<=1)) { ++points.stale;return; }
        CGEventSetDoubleValueField(e,kCGTabletEventPointPressure,p);
        const double result=CGEventGetDoubleValueField(e,kCGTabletEventPointPressure);
        if(fabs(result-p)>=.000025) { ++points.unavailable;return; }
        ++points.fixed;points.partial+=p<1;points.peak=fmax(points.peak,result);
    }
    void pressure(CGEventType type,CGEventRef e) {
        if (!e || disabled) return;
        if (type==kCGEventLeftMouseUp) {
            if(contact.start) ++buttonsUp;
            contact.end(); return;
        }
        const bool down=type==kCGEventLeftMouseDown;
        if (!down && type!=kCGEventLeftMouseDragged) return;
        if (!isPoint(e)) {
            if (contact.start) ++foreignType;
            contact.end();
            return;
        }
        if(!down) ++dragIn;
        // The mouse button's pressure is independent of tablet point force.
        // Keep both fields intact if the latter already has a value.
        const auto sourcePid=CGEventGetIntegerValueField(e,kCGEventSourceUnixProcessID);
        const uint64_t now=uptimeNs(mach_absolute_time());
        const double mouse=CGEventGetDoubleValueField(e,kCGMouseEventPressure);
        if(mouse!=0) { ++primaryMouse; mousePeak=fmax(mousePeak,mouse); }
        const double tablet=CGEventGetDoubleValueField(e,kCGTabletEventPointPressure);
        uint64_t ns=CGEventGetTimestamp(e);
        int64_t device=CGEventGetIntegerValueField(e,kCGTabletEventDeviceID);
        double p=0;
        if (down) {
            ++first;
            contact.end();
            HID h=copyAttached?copyAttached(e):nullptr;
            if (!h) { ++unattached; return; }
            bool source=service && IOHIDEventGetType(h)==11 && IOHIDEventGetSenderID(h)==service;
            if (source) {
                ++sourceCount;
                CFArrayRef kids=IOHIDEventGetChildren(h);
                if (kids && CFArrayGetCount(kids)==1) p=namedPressure(CFArrayGetValueAtIndex(kids,0));
                if (!p) p=namedPressure(h);
            }
            CFRelease(h);
            if (!contact.begin(ns,device,source,p)) { ++unverified;return; }
            origin=sourcePid;
            ++matched;
        } else {
            if(contact.start && device!=contact.device) ++badDevice;
            if(contact.start && (origin!=sourcePid || (arrival && (now<arrival || now-arrival>600000000)))) {
                ++attrBreak;contact.end();taps.clear();return;
            }
            if(contact.start && copyAttached) {
                HID h=copyAttached(e);
                if(h) {
                    bool verified=service && IOHIDEventGetType(h)==11 && IOHIDEventGetSenderID(h)==service;
                    CFRelease(h);
                    if(!verified) { ++attrBreak; contact.end();taps.clear();return; }
                }
            }
            if(contact.start && ns<contact.last) ++reorders;
            if(contact.start && ns>contact.last && ns-contact.last>350000000) ++badTime;
            if (!contact.continues(ns,device)) { ++drops; taps.clear();return; }
            ++continued;
        }
        arrival=now;
        if(!missingForce(tablet)) {
            ++native;tabletNativePeak=fmax(tabletNativePeak,tablet);return;
        }
        if (!p) {
            switch(history.read(ns,contact.start,contact.initial,p)) {
                case PenForceHistory::Held: ++held; fullHold+=(p==1.0); break;
                case PenForceHistory::Initial: ++initial; break;
                case PenForceHistory::Released: ++release;contact.end();break;
                case PenForceHistory::Missing: ++absent;break;
                case PenForceHistory::Fresh: break;
            }
        }
        if (!(p>0 && p<=1)) { ++stale; return; }
        // Setting mouse pressure here would make AppKit prefer a coarser
        // eight-bit field over the independent high-resolution point.
        CGEventSetDoubleValueField(e,kCGTabletEventPointPressure,p);
        if (CGEventGetDoubleValueField(e,kCGTabletEventPointPressure)>0) {
            ++changed; peak=fmax(peak,p);
            if(down) ++downFixed; else ++dragFixed;
            if(p==1.0) ++full; else ++fractional;
        }
    }
    NSDictionary *summary() const {
        return @{@"matched":@(matched),@"noAttachment":@(unattached),@"otherSource":@(unverified),
            @"stale":@(stale),@"native":@(native),@"down":@(first),@"continued":@(continued),
            @"corrected":@(changed),@"values":@(sampleCount),@"peak":@(peak),
            @"unbound":@(drops),@"disabled":@(disabled),@"held":@(held),@"heldMax":@(fullHold),
            @"initial":@(initial),@"release":@(release),@"absent":@(absent),
            @"mousePositive":@(primaryMouse),@"mousePeak":@(mousePeak),@"tabletNativePeak":@(tabletNativePeak),
            @"drags":@(dragIn),@"up":@(buttonsUp),@"typeBreak":@(foreignType),
            @"differentDevice":@(badDevice),@"timeBreak":@(badTime),
            @"downFixed":@(downFixed),@"dragFixed":@(dragFixed),@"fractional":@(fractional),
            @"full":@(full),@"rawPeak":@(rawPeak),
            @"outOfOrder":@(reorders),@"sourceBreaks":@(attrBreak),@"tap":taps.stats(),@"points":points.stats(),
            @"focusKept":@(retained),@"focusEnded":@(departed),
            @"targetChanges":@(targetChanges),@"pointTargetSkipped":@(skippedPoint)};
    }
};
