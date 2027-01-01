// SPDX-License-Identifier: BSD-2-Clause-Patent
// Test ordinary in-memory events only. Never register a tap or post input.
#include "../OPDTouchControl/Pen/EventFilter.hpp"
#include "../OPDTouchControl/Pen/Ink.hpp"

static int checkTabletStream() {
    Link model;
    CGEventRef event=CGEventCreate(nullptr);
    assert(event);
    CGEventSetType(event,kCGEventTabletPointer);
    CGEventSetIntegerValueField(event,kCGTabletEventDeviceID,31);
    CGEventSetIntegerValueField(event,kCGTabletEventPointButtons,1);
    CGEventSetIntegerValueField(event,kCGTabletEventPointX,12345);
    CGEventSetIntegerValueField(event,kCGTabletEventPointY,2468);
    CGEventSetDoubleValueField(event,kCGTabletEventPointPressure,0);
    CGEventSetTimestamp(event,1000000);
    assert(CGEventGetIntegerValueField(event,kCGTabletEventPointButtons)==1);
    model.adjust(kCGEventTabletPointer,event);
    assert(!model.points.fixed && model.points.loose==1 && !model.contact.start);
    Link focus;
    focus.recipient=201;
    assert(focus.contact.begin(1000000,0,true) && focus.history.add(1000000,704));
    focus.deactivate(202);
    assert(focus.contact.start && focus.retained==1 && focus.history.at(1000000,1000000)>0);
    focus.deactivate(201);
    assert(!focus.contact.start && focus.departed==1 && !focus.history.at(1000000,1000000));
    assert(focus.contact.begin(1000000,0,true));
    focus.deactivate(0);
    assert(!focus.contact.start);
    focus.recipient=201;
    CGEventSetIntegerValueField(event,kCGEventTargetUnixProcessID,202);
    assert(CGEventGetIntegerValueField(event,kCGEventTargetUnixProcessID)==202);
    assert(focus.contact.begin(1000000,0,true));
    focus.adjust(kCGEventTabletPointer,event);
    assert(focus.contact.start && focus.skippedPoint==1 && !focus.points.seen);
    focus.adjust(kCGEventLeftMouseDragged,event);
    assert(!focus.contact.start && focus.targetChanges==1);
    CGEventSetIntegerValueField(event,kCGEventTargetUnixProcessID,0);
    puts("PASS late deactivation and cross-application barriers");
    model.origin=CGEventGetIntegerValueField(event,kCGEventSourceUnixProcessID);
    assert(model.contact.begin(1000000,0,true));
    unsigned n=0,cg=0;
    for(int i=1;i<=8191;++i) {
        @autoreleasepool {
            const uint64_t t=(i+1ull)*1000000ull;
            assert(model.history.add(t,i) && model.contact.continues(t,0));
            model.arrival=uptimeNs(mach_absolute_time());
            CGEventSetTimestamp(event,t);
            CGEventSetDoubleValueField(event,kCGTabletEventPointPressure,(i&1)?0.0:1.0/65535);
            model.adjust(kCGEventTabletPointer,event);
            CFDataRef data=CGEventCreateData(nullptr,event);
            assert(data);
            CGEventRef echo=CGEventCreateFromData(nullptr,data);
            assert(echo);
            const double a=[NSEvent eventWithCGEvent:echo].pressure;
            const double q=CGEventGetDoubleValueField(echo,kCGTabletEventPointPressure);
            n+=fabs(a-i/8191.)<.000025;
            cg+=fabs(q-i/8191.)<.000025;
            assert(CGEventGetType(echo)==kCGEventTabletPointer && CGEventGetTimestamp(echo)==t);
            assert(CGEventGetIntegerValueField(echo,kCGTabletEventPointButtons)==1);
            assert(CGEventGetIntegerValueField(echo,kCGTabletEventDeviceID)==31);
            assert(CGEventGetIntegerValueField(echo,kCGTabletEventPointX)==12345);
            assert(CGEventGetIntegerValueField(echo,kCGTabletEventPointY)==2468);
            CFRelease(echo);CFRelease(data);
        }
    }
    printf("standalone point: appkit=%u quartz=%u fixed=%u / 8191\n",n,cg,model.points.fixed);
    if(n!=8191 || cg!=8191 || model.points.fixed!=8191) return 7;
    assert(!model.changed && !model.taps.checked && model.points.partial==8190);
    CGEventSetDoubleValueField(event,kCGTabletEventPointPressure,.52);
    model.adjust(kCGEventTabletPointer,event);
    assert(model.points.native==1 && fabs(CGEventGetDoubleValueField(event,kCGTabletEventPointPressure)-.52)<.000025);
    CGEventSetDoubleValueField(event,kCGTabletEventPointPressure,0);
    CGEventSetIntegerValueField(event,kCGTabletEventPointButtons,0);
    model.adjust(kCGEventTabletPointer,event);
    assert(model.points.hover==1 && model.contact.start);
    CGEventSetIntegerValueField(event,kCGTabletEventPointButtons,1);
    model.arrival=uptimeNs(mach_absolute_time());
    CGEventSetIntegerValueField(event,kCGTabletEventDeviceID,33);
    model.adjust(kCGEventTabletPointer,event);
    assert(model.points.wrongDevice==1);
    CGEventSetIntegerValueField(event,kCGTabletEventDeviceID,31);
    ++model.origin;
    model.adjust(kCGEventTabletPointer,event);
    assert(model.points.wrongOrigin==1);
    --model.origin;
    CGEventSetTimestamp(event,8300000000ull);
    model.adjust(kCGEventTabletPointer,event);
    assert(model.points.wrongTime==1);
    CGEventSetTimestamp(event,8193000000ull);
    assert(model.history.add(8193000000ull,0));
    model.adjust(kCGEventTabletPointer,event);
    assert(model.points.stale==1 && model.points.fixed==8191);
    model.adjust(kCGEventLeftMouseUp,event);
    assert(!model.contact.start && !model.points.bound);
    model.adjust(kCGEventTabletPointer,event);
    assert(model.points.loose==2 && !CGEventGetDoubleValueField(event,kCGTabletEventPointPressure));
    CFRelease(event);return 0;
}

static int check() {
    if(int result=checkTabletStream()) return result;
    PenForceHistory h;
    assert(!h.add(1,-1) && !h.add(0,901) && !h.add(1,8192));
    assert(h.add(10000000,4095) && !h.add(9999999,120));
    assert(h.at(10000000,10000000)==4095/8191.0);
    assert(h.add(20000000,8191));
    assert(h.at(17000000,10000000)==4095/8191.0 && h.at(20000000,10000000)==1.0);
    assert(h.at(64000000,10000000)==1.0 && h.at(23000000,23000000)==0);
    assert(h.add(65000000,0) && !h.at(65000000,10000000));
    assert(h.add(71000000,1800));
    assert(h.at(71000000,10000000)==0 && h.at(71000000,71000000)==1800/8191.0);
    assert(h.at(67000000,67000000)==0 && h.at(71100000,74600000)==0);
    double p=0;
    assert(h.read(80000000,78000000,0.75,p)==PenForceHistory::Initial && p==0.75);
    assert(h.read(180000000,78000000,0.75,p)==PenForceHistory::Missing && p==0);
    PenContact c;
    assert(!c.begin(10,42,false) && !c.continues(11,42));
    assert(c.begin(10,42,true) && !c.continues(11,54));
    assert(c.begin(20,42,true) && !c.continues(19,42));
    assert(c.begin(20,42,true) && !c.continues(360000020,42));
    Link test;
    CGEventRef e=CGEventCreate(nullptr);
    CGEventSetType(e,kCGEventLeftMouseDragged);
    CGEventSetLocation(e,CGPointZero);
    CGEventSetIntegerValueField(e,kCGMouseEventSubtype,kCGEventMouseSubtypeTabletPoint);
    CGEventSetIntegerValueField(e,kCGTabletEventDeviceID,12);
    test.origin=CGEventGetIntegerValueField(e,kCGEventSourceUnixProcessID);
    assert(test.contact.begin(1000000,12,true));
    for(int i=1;i<=8191;++i) {
        const uint64_t t=1000000ull*(i+1);
        assert(test.history.add(t,i));
        CGEventSetTimestamp(e,t);
        CGEventSetDoubleValueField(e,kCGTabletEventPointPressure,0);
        test.adjust(kCGEventLeftMouseDragged,e);
        assert(fabs([NSEvent eventWithCGEvent:e].pressure-i/8191.0)<0.000025);
        assert(CGEventGetTimestamp(e)==t && CGEventGetType(e)==kCGEventLeftMouseDragged);
        assert(CGEventGetDoubleValueField(e,kCGMouseEventPressure)==0);
    }
    test.adjust(kCGEventLeftMouseDragged,e);
    assert(test.changed==8191 && test.native==1 && test.contact.start);
    test.adjust(kCGEventTabletPointer,e);
    assert(test.changed==8191 && test.native==1 && test.contact.start);
    CGEventSetDoubleValueField(e,kCGTabletEventPointPressure,0);
    CGEventSetDoubleValueField(e,kCGMouseEventPressure,1);
    CGEventSetTimestamp(e,8300000000);
    test.adjust(kCGEventLeftMouseDragged,e);
    assert(test.changed==8192 && test.dragFixed==8192 && test.fullHold==1);
    assert(CGEventGetDoubleValueField(e,kCGMouseEventPressure)==1);
    assert([NSEvent eventWithCGEvent:e].pressure==1);
    CGEventSetDoubleValueField(e,kCGTabletEventPointPressure,0);
    test.adjust(kCGEventLeftMouseUp,e);
    test.adjust(kCGEventLeftMouseDragged,e);
    assert(test.changed==8192 && !test.contact.start);
    test.contact.begin(8192000000,12,true);
    CGEventSetIntegerValueField(e,kCGMouseEventSubtype,0);
    test.adjust(kCGEventLeftMouseDragged,e);
    assert(test.changed==8192 && !test.contact.start);
    CFRelease(e);
    assert(missingForce(0.) && missingForce(1./65535) && !missingForce(1./8191) && !missingForce(.737));
    assert(c.begin(1000,14,true) && c.continues(9000000,14) && !c.continues(1001,14));
    assert(c.continues(10000000,14) && c.continues(9300000,14));
    Link rt;
    CGEventRef pen=CGEventCreate(nullptr);
    CGEventSetType(pen,kCGEventLeftMouseDragged);
    CGEventSetIntegerValueField(pen,kCGMouseEventSubtype,kCGEventMouseSubtypeTabletPoint);
    CGEventSetIntegerValueField(pen,kCGTabletEventDeviceID,0);
    rt.origin=CGEventGetIntegerValueField(pen,kCGEventSourceUnixProcessID);
    assert(rt.contact.begin(1000000,0,true));
    unsigned echoes=0, qEchoes=0, aEchoes=0;
    for(int i=1;i<=8191;++i) {
        @autoreleasepool {
            uint64_t t=(i+1ull)*1000000;
            assert(rt.history.add(t,i));
            CGEventSetTimestamp(pen,t);
            CGEventSetDoubleValueField(pen,kCGTabletEventPointPressure,0);
            CGEventSetDoubleValueField(pen,kCGMouseEventPressure,0);
            rt.adjust(kCGEventLeftMouseDragged,pen);
            if(fabs([NSEvent eventWithCGEvent:pen].pressure-i/8191.)>=0.000025) {
                printf("mismatch level %d native %.8g q %.8g mouse %.8g subtype %d valid %u srcBreak %u unbound %u stale %u\n",i,
                  [NSEvent eventWithCGEvent:pen].pressure,CGEventGetDoubleValueField(pen,kCGTabletEventPointPressure),
                  CGEventGetDoubleValueField(pen,kCGMouseEventPressure),isPoint(pen),rt.changed,rt.attrBreak,rt.drops,rt.stale);
                return 5;
            }
            CFDataRef data=CGEventCreateData(nullptr,pen);
            assert(data);
            CGEventRef restored=CGEventCreateFromData(nullptr,data);
            assert(restored);
            const double a=[NSEvent eventWithCGEvent:restored].pressure;
            const double q=CGEventGetDoubleValueField(restored,kCGTabletEventPointPressure);
            if(fabs(a-i/8191.)<0.000025) ++aEchoes;
            if(fabs(q-i/8191.)<0.000025) ++qEchoes;
            if(fabs(a-i/8191.)<0.000025 && fabs(q-i/8191.)<0.000025) ++echoes;
            else if(i==1 || i==33 || i==2048 || i==8191) printf("level=%d appkit=%g quartz=%g mouse=%g ",i,a,q,CGEventGetDoubleValueField(restored,kCGMouseEventPressure));
            assert(CGEventGetType(restored)==kCGEventLeftMouseDragged && CGEventGetTimestamp(restored)==t);
            CFRelease(restored); CFRelease(data);
        }
    }
    printf("pressure roundtrip %u / 8191\n",echoes);fflush(stdout);
    if(echoes!=8191) { printf("q=%u a=%u",qEchoes,aEchoes);return 6; }
    CGEventSetDoubleValueField(pen,kCGTabletEventPointPressure,0.5);
    CGEventSetDoubleValueField(pen,kCGMouseEventPressure,0.2);
    const auto savedPoint=CGEventGetDoubleValueField(pen,kCGTabletEventPointPressure);
    const auto savedMouse=CGEventGetDoubleValueField(pen,kCGMouseEventPressure);
    assert(fabs(savedPoint-0.5)<0.000025 && fabs(savedMouse-0.2)<0.004);
    rt.adjust(kCGEventLeftMouseDragged,pen);
    assert(CGEventGetDoubleValueField(pen,kCGTabletEventPointPressure)==savedPoint);
    assert(CGEventGetDoubleValueField(pen,kCGMouseEventPressure)==savedMouse);
    rt.clear();
    CGEventSetDoubleValueField(pen,kCGTabletEventPointPressure,0.);
    rt.adjust(kCGEventLeftMouseDown,pen);
    assert(!rt.contact.start && CGEventGetDoubleValueField(pen,kCGTabletEventPointPressure)==0.);
    CGEventSetFlags(pen,0);
    CGEventSetIntegerValueField(pen,kCGEventTargetUnixProcessID,100);
    CGEventSetIntegerValueField(pen,kCGMouseEventWindowUnderMousePointer,101);
    CGEventSetIntegerValueField(pen,kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent,101);
    TapRepair r;
    r.enabled=true;r.interval=500000000;r.mmX=r.mmY=.1;
    auto edge=[&](int t,double x,bool down,bool trusted=true,int count=1) {
        CGEventSetType(pen,down?kCGEventLeftMouseDown:kCGEventLeftMouseUp);
        CGEventSetIntegerValueField(pen,kCGMouseEventClickState,count);
        CGEventSetTimestamp(pen,t*1000000ull);
        CGEventSetLocation(pen,CGPointMake(x,0));
        r.apply(CGEventGetType(pen),pen,trusted);
        assert(CGEventGetLocation(pen).x==x && CGEventGetTimestamp(pen)==t*1000000ull);
        return CGEventGetIntegerValueField(pen,kCGMouseEventClickState);
    };
    if(TapRepair::targetWindow(pen)==101 && CGEventGetIntegerValueField(pen,kCGEventTargetUnixProcessID)==100) {
        assert(edge(1,0,true)==1 && edge(81,7,false)==1);
        assert(edge(152,13,true)==2 && edge(200,13,false)==2);
        assert(edge(300,13,true)==1 && edge(350,13,false)==1 && edge(410,27,true)==1);
        r.clear();
        assert(edge(1,0,true)==1 && edge(80,8,false)==1 && edge(141,1,true)==1);
        r.clear();
        assert(edge(1,0,true)==1 && edge(80,0,false)==1 && edge(141,1,true,false)==1);
        assert(r.written==1 && r.completed==1 && r.pair.far==1 && r.pair.movement==1);
        r.clear();
        assert(edge(1,0,true)==1 && edge(60,0,false)==1);
        CGEventSetIntegerValueField(pen,kCGEventTargetUnixProcessID,300);
        assert(edge(105,0,true)==1 && r.switchWindow==1);
        CGEventSetIntegerValueField(pen,kCGEventTargetUnixProcessID,100);
        r.clear();
        assert(edge(1,0,true)==1 && edge(60,0,false)==1 && edge(105,3,true)==2);
        assert(edge(130,4,false,true,0)==2 && r.completed==2 && r.upZero==1);
        r.clear();
        assert(edge(1,0,true)==1 && edge(60,0,false)==1 && edge(105,3,true)==2);
        assert(edge(140,16,false,true,0)==0 && r.upCanceled==1);
        r.clear();
        assert(edge(1,0,true)==1 && edge(60,0,false)==1 && edge(105,3,true)==2);
        assert(edge(300,3,false,true,0)==0 && r.upCanceled==2);
        r.clear();
        assert(edge(1,0,true)==1 && edge(60,0,false,true,0)==0);
        assert(edge(155,15,true,true,2)==2 && r.originalFar==1);
        r.strict=true;r.clear();
        assert(edge(1,0,true)==1 && edge(59,9,false)==1);
        assert(edge(108,41,true,true,2)==1 && edge(138,41,false,true,2)==1);
        assert(r.split==1 && r.splitUp==1 && !r.splitFailed);
        r.clear();
        assert(edge(1,0,true)==1 && edge(59,9,false)==1);
        assert(edge(108,19,true,true,2)==2 && edge(138,19,false,true,2)==2);
        r.clear();
        assert(edge(1,0,true)==1 && edge(59,9,false)==1);
        assert(edge(108,12,true,true,2)==2 && edge(138,12,false,true,2)==2);
        r.clear();
        assert(edge(1,0,true)==1 && edge(200,1,false)==1);
        assert(edge(300,55,true,true,2)==2);
        r.clear();
        assert(edge(1,0,true)==1 && edge(60,1,false)==1);
        CGEventSetIntegerValueField(pen,kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent,171);
        assert(edge(155,35,true,true,2)==2);
        CGEventSetIntegerValueField(pen,kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent,101);
        r.clear();
        assert(edge(1,0,true)==1 && edge(59,1,false)==1);
        assert(edge(108,41,true,true,2)==1 && edge(138,46,false,true,0)==0);
        assert(r.split==2 && r.splitUp==1);
        r.clear();
        assert(edge(1,0,true)==1 && edge(50,1,false)==1);
        assert(edge(100,40,true,false,2)==2 && r.split==2);
        puts("PASS near/far, lift, drag, long press, origin and window boundaries");
    } else puts("window fields unavailable on offline CGEvent");
    StylusPair t;
    for(int i=0;i<7;++i) {
        t.clear();
        assert(t.down(1000000,0,0,0,1,true,500000000)==StylusPair::Keep);
        t.point(52000000,0,i==1?.76:.75,0,true);
        auto outcome=t.down(i==2?55000000:i==3?502000000:174000000,0,i==4?1.36:1.35,0,
                            i==5?2:1,i!=6,500000000);
        assert((outcome==StylusPair::Promote)==(i==0));
    }
    assert(t.native==1 && t.added==1);
    CFRelease(pen);
    puts("PASS identity, release barriers, gesture bounds and 8191 pressure levels");
    return 0;
}

int main() {
    @autoreleasepool {
        if(int rc=check()) return rc;
        Ink test;
        assert(test.open(660,150));
        test.checkpoint();
        double values[]={.1,.5,1.,0.};
        for(int i=0;i<4;++i) {
            test.drawing=false;
            test.ink({25.+i*150,75.},values[i],false);
            test.ink({125.+i*150,75.},values[i],false);
            int width=test.pixelWidth(75+i*150);
            assert(fabs(width-Ink::width(values[i],false))<=1);
            printf("pressure %.1f -> %d px\n",values[i],width);
        }
        test.clear();assert(!test.pixelWidth(375));
        test.restore();assert(test.pixelWidth(375)==58);
        puts("PASS width readback and undo");return 0;
    }
}
