// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <stddef.h>
// Pressure-only history in RAM. The driver emits a 0 on every lift.
// IOHIDValue uses mach ticks, CGEvent uses nanoseconds.
struct PenForceHistory {
    struct Sample { uint64_t ns; uint16_t raw; };
    static constexpr unsigned Capacity=128;
    Sample buf[Capacity]={};
    unsigned next=0;
    static constexpr uint64_t MaxLag=42000000, Lead=2500000;
    void reset() { *this=PenForceHistory{}; }
    bool add(uint64_t t, int64_t raw) {
        if (!t || raw<0 || raw>8191) return false;
        const auto &last=buf[(next+Capacity-1)%Capacity];
        if (last.ns>t) return false;
        buf[next]={t,uint16_t(raw)};
        next=(next+1)%Capacity;
        return true;
    }
    // IOHIDValue is a change notification: a constant pressure (especially
    // 8191) need not generate more notifications while x and y keep moving.
    // Follow only the contact that began with the verified down. A pressure
    // zero is a barrier even when the application has yet to see the up.
    enum Status { Missing, Fresh, Held, Initial, Released };
    Status read(uint64_t event, uint64_t start, double initial, double &p) const {
        p=0;
        if (!event || !start || event<start) return Missing;
        const Sample *chosen=nullptr;
        for(unsigned i=0;i<Capacity;++i) {
            const auto &v=buf[(next+Capacity-1-i)%Capacity];
            if (!v.ns) break;
            if (v.ns>event) continue;
            if (v.ns<start && start-v.ns>Lead) break;
            if (!v.raw) {
                if (v.ns<start) break;
                return Released;
            }
            if (!chosen) chosen=&v;
        }
        if (chosen) {
            p=chosen->raw/8191.0;
            return event-chosen->ns>MaxLag ? Held : Fresh;
        }
        if (initial>0 && initial<=1 && event-start<=MaxLag) {
            p=initial;
            return Initial;
        }
        return Missing;
    }
    double at(uint64_t event, uint64_t start) const {
        double p=0;
        read(event,start,0,p);
        return p;
    }
};
struct PenContact {
    uint64_t start=0, last=0;
    int64_t device=0;
    double initial=0;
    void end() { start=last=0; device=0; initial=0; }
    bool begin(uint64_t ns,int64_t pen,bool senderVerified,double pressure=0) {
        end();
        if(!ns || !senderVerified) return false;
        device=pen; initial=pressure;
        start=last=ns;
        return true;
    }
    bool continues(uint64_t ns,int64_t pen) {
        if(!start || device!=pen) { end();return false; }
        // Never use a future value. A delayed sample is skipped without
        // throwing away the rest of a verified contact.
        if(ns<start || (ns<last && last-ns>5000000)) return false;
        if(ns>last && ns-last>350000000) { end();return false; }
        if(ns>last) last=ns;
        return true;
    }
};
