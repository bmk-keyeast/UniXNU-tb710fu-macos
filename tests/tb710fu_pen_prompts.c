// SPDX-License-Identifier: BSD-2-Clause-Patent
#undef NDEBUG
#include <assert.h>
#include "TBPenPrompt.h"
#include "Tb710fuHid.h"

static Metrics syntheticMetrics(bool routes) {
    char row[1024]="";
    for (unsigned i=0;i<(routes ? FieldCount : Requested);i++) {
        size_t used=strlen(row);
        snprintf(row+used,sizeof(row)-used," %s=0",fields[i]);
    }
    return parseMetrics(row);
}

static TBPenObservation contact(unsigned first, unsigned peak, double release, unsigned pairs) {
    TBPenObservation o={.focused=true,.ready=true,.latestHIDDown=1.0};
    o.hid.finePressure=true;
    uint8_t packet[TB710FU_HID_PEN_BYTES];
    tb710fu_hid_pen_report(1,1,1,0,1321,2234,(uint16_t)first,-58,52,packet,sizeof(packet));
    tbPenReport(&o.hid,4,packet,sizeof(packet),1.0);
    tb710fu_hid_pen_report(1,1,1,0,1321,2234,(uint16_t)peak,-58,52,packet,sizeof(packet));
    tbPenReport(&o.hid,4,packet,sizeof(packet),1.01);
    tb710fu_hid_pen_report(1,0,0,0,1321,2234,0,-58,52,packet,sizeof(packet));
    tbPenReport(&o.hid,4,packet,sizeof(packet),release);
    for (unsigned i=0;i<pairs;i++) {
        tbPenWindowDown(&o.window,1.01+i*.02,1,0,0,.5);
        tbPenWindowUp(&o.window,1);
    }
    return o;
}

static void testPromptSummary(void) {
    TBPenPromptSummary s={0};
    Metrics a=syntheticMetrics(false), b=a;
    assert(tbPenPromptNative(a) && !a.routes);
    b.value[PeakStart+4]=1;
    b.value[6]=b.value[7]=1;
    TBPenObservation o=contact(1200,2048,1.1,0);
    assert(tbPenPromptAdd(&s,0,o,a,b,2,0,0,0,0,0)==TBPenPromptValid);
    assert(s.cells[0][1][1][0][0].count==1); // Zero window events is a valid observation.

    o=contact(3000,8191,1.22,2);
    o.window.dupDown=1;
    assert(tbPenPromptAdd(&s,3,o,a,b,2,2,2,1,1,2)==TBPenPromptValid);
    TBPenPromptCell c=s.cells[3][3][2][1][2];
    assert(c.count==1 && c.moved==1 && c.firstJump==1 && c.dupDown==1 && c.tabletDown==2);
    assert(tbPenPromptAdd(&s,3,o,a,b,.5,2,2,1,1,2)==TBPenPromptLate);
    assert(tbPenPromptAdd(&s,3,o,a,b,2,1,1,1,1,1)==TBPenPromptWindow);
    o.hid.tip=2; o.hid.release=2;
    assert(tbPenPromptAdd(&s,3,o,a,b,2,2,2,1,1,2)==TBPenPromptMultiple);
    o.hid.down=true;
    assert(tbPenPromptAdd(&s,3,o,a,b,2,2,2,1,1,2)==TBPenPromptHeld);
    o.ready=false;
    assert(tbPenPromptAdd(&s,3,o,a,b,2,2,2,1,1,2)==TBPenPromptDevice);
    o.focused=false;
    assert(tbPenPromptAdd(&s,3,o,a,b,2,2,2,1,1,2)==TBPenPromptFocus);
    assert(s.discarded[3][TBPenPromptDevice]==1 && s.discarded[3][TBPenPromptFocus]==1);

    a=syntheticMetrics(true); b=a;
    assert(tbPenPromptNative(a) && a.routes);
    a.value[PeakStart+4]=a.value[6]=a.value[7]=UINT32_MAX;
    o=contact(6144,7100,1.02,1);
    assert(tbPenPromptAdd(&s,0,o,a,b,2,1,1,0,0,1)==TBPenPromptValid);
    assert(s.cells[0][3][0][1][1].firstHigh==1);
    b.value[PeakStart+1]=1;
    assert(tbPenPromptAdd(&s,0,o,a,b,2,1,1,0,0,1)==TBPenPromptDriver);
    b.value[PeakStart+1]=0;
    b.value[Requested]=1;
    assert(tbPenPromptAdd(&s,0,o,a,b,2,1,1,0,0,1)==TBPenPromptMode);
    b.value[Requested]=0;
    o.hid.invalid=1;
    assert(tbPenPromptAdd(&s,0,o,a,b,2,1,1,0,0,1)==TBPenPromptBadReport);
    assert(tbPenPromptAdd(&s,0,(TBPenObservation){.focused=true,.ready=true},a,b,2,0,0,0,0,0)==TBPenPromptNoContact);
}

static void testNativeRange(void) {
    TBPenPromptSummary s={0};
    TBPenPromptFineSummary fine={0};
    Metrics a=syntheticMetrics(false);
    for (unsigned p=1;p<=8191;p++) {
        Metrics b=a;
        unsigned k=p<=64 ? 0 : p<=128 ? 1 : p<=256 ? 2 : p<=512 ? 3 : 4;
        b.value[6]=b.value[7]=b.value[PeakStart+k]=1;
        TBPenObservation o=contact(p,p,1.1,0);
        assert(tbPenPromptAdd(&s,1,o,a,b,2,0,0,0,0,0)==TBPenPromptValid);
        tbPenPromptFineAdd(&fine,1,o);
    }
    assert(s.cells[1][0][1][0][0].count==2047);
    assert(s.cells[1][1][1][0][0].count==2048);
    assert(s.cells[1][2][1][0][0].count==2048);
    assert(s.cells[1][3][1][1][0].count==2048);
    static const unsigned expected[]={63,64,128,256,512,1024,2048,2048,1024,1024};
    for (unsigned i=0;i<TBPenFinePeaks;i++)
        assert(fine.cells[1][i][1][i>=8][0]==expected[i]);
    TBPenReports r={0};
    const uint8_t invalid[]={4,0x31,0,0,0,0,0,32,0,0};
    tbPenReport(&r,4,invalid,sizeof(invalid),1);
    assert(r.invalid==1 && !r.tip);
}

int main(void) {
    assert(!tbPenMetricsTest());
    testPromptSummary();
    testNativeRange();
    puts("PASS native pen prompts across pressures 1..8191, wire peaks, wrap and missing windows");
    return 0;
}
