// SPDX-License-Identifier: BSD-2-Clause-Patent
// Keep aggregate cells only. A prompt can contribute to at most one cell.
#pragma once
#include "TBPenMetrics.h"
#include "TBPenTrace.h"

enum { TBPenPromptGroups = 4, TBPenRawPeaks = 4, TBPenPromptBands = 3 };
enum TBPenPromptResult {
    TBPenPromptValid, TBPenPromptFocus, TBPenPromptDevice, TBPenPromptMode,
    TBPenPromptBadReport, TBPenPromptHeld, TBPenPromptNoContact, TBPenPromptMultiple,
    TBPenPromptDriver, TBPenPromptLate, TBPenPromptWindow, TBPenPromptResults
};

typedef struct {
    unsigned count, firstHigh, moved, firstJump, dupDown, dupUp, tabletDown;
} TBPenPromptCell;

typedef struct {
    TBPenPromptCell cells[TBPenPromptGroups][TBPenRawPeaks][TBPenPromptBands][TBPenPromptBands][TBPenPromptBands];
    unsigned discarded[TBPenPromptGroups][TBPenPromptResults];
} TBPenPromptSummary;

typedef struct {
    unsigned cells[TBPenPromptGroups][TBPenFinePeaks][TBPenPromptBands][TBPenPromptBands][TBPenPromptBands];
} TBPenPromptFineSummary;

static inline unsigned tbPenPromptDuration(TBPenReports r) { return r.brief ? 0 : r.shortHold ? 1 : 2; }
static inline unsigned tbPenPromptRises(TBPenReports r) { return r.rise6144[0] ? 0 : r.rise6144[1] ? 1 : 2; }
static inline unsigned tbPenPromptPairs(TBPenWindow w) { return w.downs<2 ? w.downs : 2; }

static inline bool tbPenPromptNative(Metrics m) {
    return m.ok && (!m.routes || (!m.value[Requested] && !m.value[Active]));
}

static inline unsigned tbPenPromptDelta(Metrics a, Metrics b, const char *field) {
    for (unsigned i=0;i<Requested;i++) if (!strcmp(fields[i],field)) return b.value[i]-a.value[i];
    return 0;
}

static inline enum TBPenPromptResult tbPenPromptAdd(TBPenPromptSummary *s, unsigned group,
    TBPenObservation o, Metrics a, Metrics b, double cutoff, unsigned viewDown, unsigned viewUp,
    unsigned moved, unsigned firstJump, unsigned tabletDown) {
    TBPenReports r=o.hid;
    TBPenWindow w=o.window;
    enum TBPenPromptResult result=TBPenPromptValid;
    if (!o.focused) result=TBPenPromptFocus;
    else if (!o.ready) result=TBPenPromptDevice;
    else if (!tbPenPromptNative(a) || !tbPenPromptNative(b) || !metricsComparable(a,b)) result=TBPenPromptMode;
    else if (r.carryIn || r.down || r.awaitLift) result=TBPenPromptHeld;
    else if (r.invalid || r.mismatch || r.exitHeld || r.interrupted) result=TBPenPromptBadReport;
    else if (!r.tip && !r.release) result=TBPenPromptNoContact;
    else if (r.tip!=1 || r.release!=1) result=TBPenPromptMultiple;
    else if (o.latestHIDDown>cutoff) result=TBPenPromptLate;
    else if (tbPenPromptDelta(a,b,"tip_down")!=1 || tbPenPromptDelta(a,b,"tip_up")!=1 ||
             tbPenPromptDelta(a,b,"hid_errors") || b.value[PointerDown]!=a.value[PointerDown] ||
             b.value[PointerUp]!=a.value[PointerUp]) result=TBPenPromptDriver;
    else if (w.downs!=w.ups || w.orphanUp || w.live || w.interrupted ||
             viewDown!=w.downs || viewUp!=w.ups) result=TBPenPromptWindow;

    unsigned peak=r.peaks[TBPen6144_8191] ? 3 : r.peaks[TBPen4096_6143] ? 2 : r.peaks[TBPen2048_4095] ? 1 : 0;
    if (result==TBPenPromptValid) {
        // The driver counts one successful release in a coarse peak bin.
        // Require that it describes this contact, even across uint32 wrap.
        for (unsigned i=0;i<6;i++) {
            uint32_t n=b.value[PeakStart+i]-a.value[PeakStart+i];
            if (n!=(i==r.driverPeakBand)) result=TBPenPromptDriver;
        }
    }
    if (result!=TBPenPromptValid) {
        ++s->discarded[group][result];
        return result;
    }
    unsigned duration=tbPenPromptDuration(r);
    unsigned rises=tbPenPromptRises(r);
    unsigned pairs=tbPenPromptPairs(w);
    TBPenPromptCell *c=&s->cells[group][peak][duration][rises][pairs];
    ++c->count;
    c->firstHigh+=r.first[TBPen6144_8191];
    c->moved+=moved;
    c->firstJump+=firstJump;
    c->dupDown+=w.dupDown;
    c->dupUp+=w.dupUp;
    c->tabletDown+=tabletDown;
    return result;
}

// Call only for a prompt already accepted by tbPenPromptAdd.
static inline void tbPenPromptFineAdd(TBPenPromptFineSummary *s, unsigned group, TBPenObservation o) {
    ++s->cells[group][o.hid.finePeakBand][tbPenPromptDuration(o.hid)][tbPenPromptRises(o.hid)][tbPenPromptPairs(o.window)];
}

static inline void tbPenPromptFineWrite(FILE *stream, const TBPenPromptFineSummary *s, const char *const *groups) {
    fputs("penFine version=2 maxPressure=8191\n",stream);
    for (unsigned g=0;g<TBPenPromptGroups;g++) for (unsigned p=0;p<TBPenFinePeaks;p++)
        for (unsigned t=0;t<TBPenPromptBands;t++) for (unsigned r=0;r<TBPenPromptBands;r++)
            for (unsigned w=0;w<TBPenPromptBands;w++) if (s->cells[g][p][t][r][w])
                fprintf(stream,"penFineCell group=%s wirePeakBand=%u durationBand=%u wireRises=%u windowPairs=%u count=%u\n",
                        groups[g],p,t,r,w,s->cells[g][p][t][r][w]);
}
