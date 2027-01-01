// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <cmath>

// The caller supplies verified points from a single window in mm. A second
// physical press is required; a timeout, lift or hover can never make a click.
struct StylusPair {
    enum Action { Keep, Promote };
    uint64_t start=0, last=0, lift=0;
    int64_t device=0;
    double x=0,y=0;
    bool pressed=false, qualified=false, repaired=false, initialSingle=false;
    double liftX=0,liftY=0;
    static constexpr double landingMM=1.35, driftMM=.75;
    // The native double-click recognizer sometimes accepts a second
    // point beyond the calibrated radius even when the first tap drifted.
    // Require the second point to be outside BOTH the down and up circles.
    bool farNative(uint64_t t,int64_t pen,double tx,double ty,int count,uint64_t interval) const {
        if(count!=2 || pressed || !initialSingle || !start || !lift || t<lift ||
           pen!=device || lift<start || lift-start>180000000 ||
           t-start<45000000 || t-start>interval || t-lift<8000000 ||
           !std::isfinite(tx) || !std::isfinite(ty) ||
           !std::isfinite(liftX) || !std::isfinite(liftY)) return false;
        const double dx=tx-liftX,dy=ty-liftY;
        return !within(tx,ty,landingMM) && dx*dx+dy*dy>landingMM*landingMM;
    }
    unsigned aligned=0, native=0, added=0, far=0, movement=0, delayed=0, longPress=0, early=0;
    void clear() {
        start=last=lift=0; pressed=qualified=repaired=false;
        device=0; x=y=liftX=liftY=0;initialSingle=false;
    }
    bool within(double tx, double ty, double limit) const {
        const double dx=tx-x,dy=ty-y;
        return dx*dx+dy*dy<=limit*limit;
    }
    Action down(uint64_t t,int64_t pen,double px,double py,int count,bool verified,
                uint64_t interval,double landing=landingMM) {
        bool can=false;
        if(!verified || !t || count<1 || !std::isfinite(px) || !std::isfinite(py)) {
            clear();return Keep;
        }
        if(count==2) ++native;
        if(!pressed && qualified && lift && t>=lift && pen==device) {
            if(t-start<45000000 || t-lift<8000000) ++early;
            else if(t-start>interval) ++delayed;
            else if(!within(px,py,landing)) ++far;
            else { ++aligned;can=(count==1); }
        }
        clear();pressed=true;start=last=t;device=pen;x=px;y=py;
        initialSingle=qualified=!can && count==1;
        if(can) { ++added; repaired=true;return Promote; }
        return Keep;
    }
    Action point(uint64_t t,int64_t pen,double px,double py,bool up,double tolerance=driftMM) {
        if(!pressed || pen!=device || t<start || (last>t && last-t>5000000)) {
            clear();return Keep;
        }
        if(t>last) last=t;
        if(qualified) {
            if(t-start>180000000) { ++longPress;qualified=false; }
            else if(!std::isfinite(px) || !std::isfinite(py) || !within(px,py,tolerance)) { ++movement;qualified=false; }
        }
        const auto result=repaired?Promote:Keep;
        if(up) { pressed=false;lift=t;liftX=px;liftY=py;repaired=false; }
        return result;
    }
};
