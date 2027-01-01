// SPDX-License-Identifier: BSD-2-Clause-Patent
// Aggregate counters only. Do not save a trace, coordinates or raw packets.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <stddef.h>

// One disjoint band per observation. Keep only the band during contact.
enum {
    TBPenZero, TBPen1_64, TBPen65_512, TBPen513_2047, TBPen2048_4095,
    TBPen4096_6143, TBPen6144_8191, TBPenBandCount
};

static inline unsigned tbPenBand(unsigned pressure) {
    if (!pressure) return TBPenZero;
    if (pressure <= 64) return TBPen1_64;
    if (pressure <= 512) return TBPen65_512;
    if (pressure <= 2047) return TBPen513_2047;
    if (pressure <= 4095) return TBPen2048_4095;
    if (pressure <= 6143) return TBPen4096_6143;
    return TBPen6144_8191;
}

enum { TBPenFinePeaks = 10 };

static inline unsigned tbPenFineBand(unsigned pressure) {
    static const unsigned cuts[TBPenFinePeaks-1]={64,128,256,512,1024,2048,4096,6144,7168};
    unsigned band=0;
    while (band<TBPenFinePeaks-1 && pressure>=cuts[band]) ++band;
    return band;
}

typedef struct {
    unsigned packets, invalid, tip, release, mismatch;
    unsigned brief, shortHold, longer, exitHeld, hover, interrupted;
    unsigned first[TBPenBandCount], peaks[TBPenBandCount], peakBand;
    unsigned rise6144[3]; // Completed contacts with zero, one or multiple rising edges.
    unsigned rises;
    bool high;
    bool finePressure;
    unsigned finePeakBand, driverPeakBand;
    bool down, carryIn, awaitLift;
    double began;
} TBPenReports;

// Aggregate all pressure above the last low-pressure bin in the driver.
static inline unsigned tbPenHighPeaks(const TBPenReports *s) {
    return s->peaks[TBPen513_2047] + s->peaks[TBPen2048_4095] +
           s->peaks[TBPen4096_6143] + s->peaks[TBPen6144_8191];
}

static inline void tbPenReportsBeginStage(TBPenReports *s) {
    // AppKit may have ended the preceding stage before HID tip-up. Never
    // treat its trailing reports as a new tap or peak in the next stage.
    bool held = s->down || s->awaitLift;
    *s = (TBPenReports){0};
    s->carryIn = s->awaitLift = held;
    s->interrupted = held;
}

static inline void tbPenReportsInterrupt(TBPenReports *s) {
    s->interrupted += s->down;
    s->awaitLift = s->awaitLift || s->down;
    s->down = false;
    s->began = 0;
    s->peakBand = TBPenZero;
    s->finePeakBand = 0;
    s->rises = 0;
    s->high = false;
}

static inline void tbPenReport(TBPenReports *s, unsigned id, const uint8_t *p, size_t n, double time) {
    // IOKit can pass the report ID separately or retain it in byte zero.
    // Only accept the exact board descriptor. Ignore the absolute X and Y fields.
    if (id != 4 || !p || (n != 9 && n != 10) || (n == 10 && p[0] != 4)) {
        ++s->invalid;
        tbPenReportsInterrupt(s);
        return;
    }
    if (n == 10) ++p;
    unsigned pressure = p[5] | ((unsigned)p[6] << 8);
    bool tip = (p[0] & 1) != 0, button = (p[0] & 32) != 0, near = (p[0] & 16) != 0;
    // Legacy reports have two padding bits. New pens use bit 6 for hover
    // height only, never on contact or on exit.
    bool above = (p[0] & 0x40) != 0;
    if (!isfinite(time) || pressure > 8191 || (p[0] & 0x88) || (above && (tip || button)) ||
        (!near && p[0]) || (!tip && pressure)) {
        ++s->invalid;
        tbPenReportsInterrupt(s);
        return;
    }
    ++s->packets;
    s->mismatch += tip != button;
    s->hover += near && !tip;
    if (s->awaitLift) {
        if (!tip) s->awaitLift = false;
        return;
    }
    if (tip) {
        unsigned band = tbPenBand(pressure);
        if (!s->down) {
            s->began = time;
            s->peakBand = band;
            s->finePeakBand = 0;
            s->driverPeakBand = 0;
            ++s->first[band];
            ++s->tip;
        }
        if (band > s->peakBand) s->peakBand = band;
        unsigned driverBand = pressure <= 64 ? 0 : pressure <= 128 ? 1 :
                              pressure <= 256 ? 2 : pressure <= 512 ? 3 : 4;
        if (driverBand > s->driverPeakBand) s->driverPeakBand = driverBand;
        if (s->finePressure) {
            unsigned fine=tbPenFineBand(pressure);
            if (fine>s->finePeakBand) s->finePeakBand=fine;
        }
        // A first report already at or above 6144 counts as one rise.
        // A sustained high pressure can only count again after a drop.
        bool high = band == TBPen6144_8191;
        if (high && !s->high && s->rises < 2) ++s->rises;
        s->high = high;
    } else if (s->down) {
        ++s->release;
        s->exitHeld += !near;
        double elapsed = time - s->began;
        if (!isfinite(elapsed) || elapsed < 0) {
            ++s->interrupted;
        } else {
            ++s->rise6144[s->rises];
            if (elapsed < .040) ++s->brief;
            else if (elapsed < .180) ++s->shortHold;
            else ++s->longer;
        }
        ++s->peaks[s->peakBand];
        s->began = 0;
        s->peakBand = TBPenZero;
        s->rises = 0;
        s->high = false;
    }
    s->down = tip;
}

// Compare adjacent edges of the same kind only within the current stage.
// Neither field leaves the window or affects the click classifier.
typedef struct {
    int64_t number;
    double timestamp;
    bool valid;
} TBPenEdge;

static inline bool tbPenEdgeRepeated(TBPenEdge *previous, int64_t number, double timestamp) {
    if (!isfinite(timestamp)) {
        *previous = (TBPenEdge){0};
        return false;
    }
    bool same = previous->valid && previous->number == number && previous->timestamp == timestamp;
    *previous = (TBPenEdge){number,timestamp,true};
    return same;
}

typedef struct {
    unsigned downs, ups, nativeDouble, firstLost, secondLost, close, far, pairs, hoverAway;
    unsigned secondDownDouble, bothUp, orphanUp, interrupted;
    unsigned dupDown, dupUp;
    TBPenEdge lastDown, lastUp;
    bool live, waiting, second, firstUpZero, hoverFar;
    double start, x, y;
} TBPenWindow;

typedef struct {
    TBPenReports hid;
    TBPenWindow window;
    bool focused, ready;
    double lastEdge, latestHIDDown;
} TBPenObservation;

static inline void tbPenWindowClearPair(TBPenWindow *s) {
    s->interrupted += s->live;
    s->live = s->waiting = s->second = s->firstUpZero = s->hoverFar = false;
    s->start = s->x = s->y = 0;
}

static inline void tbPenWindowClear(TBPenWindow *s) {
    tbPenWindowClearPair(s);
    s->lastDown = s->lastUp = (TBPenEdge){0};
}

static inline void tbPenWindowMove(TBPenWindow *s, double time, double x, double y, double limit) {
    if (!s->waiting) return;
    if (time < s->start || time - s->start > limit) tbPenWindowClearPair(s);
    else if ((x - s->x)*(x - s->x) + (y - s->y)*(y - s->y) > 16) s->hoverFar = true;
}

static inline void tbPenWindowDown(TBPenWindow *s, double time, unsigned clicks, double x, double y, double limit) {
    ++s->downs;
    s->nativeDouble += clicks == 2;
    if (s->live) tbPenWindowClearPair(s);
    s->second = s->waiting && time >= s->start && time-s->start <= limit;
    if (s->second) {
        ++s->pairs;
        s->secondDownDouble += clicks == 2;
        s->firstLost += s->firstUpZero;
        s->hoverAway += s->hoverFar;
        if ((x - s->x)*(x - s->x) + (y - s->y)*(y - s->y) <= 16) ++s->close;
        else ++s->far;
    } else {
        s->firstUpZero = false;
    }
    s->waiting = s->hoverFar = false;
    s->live = true;
    s->x = x;
    s->y = y;
    s->start = time;
}

static inline void tbPenWindowUp(TBPenWindow *s, unsigned clicks) {
    ++s->ups;
    if (!s->live) { ++s->orphanUp; tbPenWindowClearPair(s); return; }
    s->live = false;
    if (s->second) {
        s->secondLost += !clicks;
        s->bothUp += clicks && !s->firstUpZero;
        tbPenWindowClearPair(s);
    } else {
        s->firstUpZero = !clicks;
        s->waiting = true;
    }
}
