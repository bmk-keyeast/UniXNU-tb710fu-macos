// SPDX-License-Identifier: BSD-2-Clause-Patent
// Parse the fixed set of exported counters. A missing route is not a zero count.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif

static const char *const fields[]={
    "samples","frames","metadata","tails","hid_errors","touch_errors",
    "tip_down","tip_up","first_64","first_128","first_256","first_512","first_8191",
    "first_over","raw_64","raw_128","raw_256","raw_512","raw_8191","raw_over","zero_active",
    "peak_64","peak_128","peak_256","peak_512","peak_8191","peak_over",
    "pointer_requested","pointer_active","pointer_down","pointer_up"
};
enum { FieldCount=sizeof(fields)/sizeof(fields[0]), Requested=FieldCount-4,
       Active, PointerDown, PointerUp, PeakStart=Requested-6 };
typedef struct { uint32_t value[FieldCount]; bool ok, routes; } Metrics;

static Metrics parseMetrics(const char *s) {
    Metrics m={0};
    bool seen[FieldCount]={0};
    while (*s) {
        while (*s==' ') ++s;
        if (!*s) break;
        size_t n=strcspn(s," "), len=strcspn(s," =");
        if (len && len<n && s[len]=='=') {
            for (unsigned i=0;i<FieldCount;i++) {
                if (strlen(fields[i])!=len || memcmp(s,fields[i],len)) continue;
                if (seen[i] || n==len+1) return m;
                uint32_t v=0;
                for (size_t k=len+1;k<n;k++) {
                    unsigned d=(unsigned)(s[k]-'0');
                    if (d>9 || v>(UINT32_MAX-d)/10) return m;
                    v=v*10+d;
                }
                if ((i==Requested || i==Active) && v>1) return m;
                m.value[i]=v;
                seen[i]=true;
                break;
            }
        }
        s+=n;
    }
    for (unsigned i=0;i<Requested;i++) if (!seen[i]) return m;
    m.routes=seen[Requested];
    for (unsigned i=Active;i<FieldCount;i++) if (seen[i]!=m.routes) return m;
    m.ok=true;
    return m;
}

#ifdef __APPLE__
static inline Metrics counts(void) {
    char buf[2048]={0};
    size_t n=sizeof(buf);
    if (sysctlbyname("kern.tb710fu_pen_status",buf,&n,NULL,0) || !n || n>=sizeof(buf) || buf[n-1])
        return (Metrics){0};
    return parseMetrics(buf);
}
#endif

static bool metricsComparable(Metrics a, Metrics b) {
    return a.ok && b.ok && a.routes==b.routes &&
           (!a.routes || a.value[Requested]==b.value[Requested]);
}

static inline void reportChanges(Metrics a, Metrics b) {
    if (!metricsComparable(a,b)) return;
    for (unsigned i=0;i<Requested;i++) printf(" %s=%u",fields[i],b.value[i]-a.value[i]);
    printf(" routeFields=%d",b.routes);
    if (b.routes) {
        printf(" requestBefore=%u requestAfter=%u activeBefore=%u activeAfter=%u pointerDown=%u pointerUp=%u",
            a.value[Requested],b.value[Requested],a.value[Active],b.value[Active],
            b.value[PointerDown]-a.value[PointerDown],b.value[PointerUp]-a.value[PointerUp]);
    }
}

static int tbPenMetricsTest(void) {
    char row[1024]="enabled=1 battery=unknown age_ms=-1";
    for (unsigned i=0;i<Requested;i++) {
        size_t n=strlen(row);
        snprintf(row+n,sizeof(row)-n," %s=7",fields[i]);
    }
    size_t len=strlen(row);
    Metrics old=parseMetrics(row);
    if (!old.ok || old.routes || !metricsComparable(old,old)) return 1;
    const char *bad[]={" pointer_down=1"," tip_up=2",
        " pointer_requested=1 pointer_active=1 pointer_down=1 pointer_up=4294967296",
        " pointer_requested=1 pointer_active=2 pointer_down=0 pointer_up=1",
        " pointer_requested=1 pointer_active=1 pointer_down=-1 pointer_up=1"};
    for (unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++) {
        snprintf(row+len,sizeof(row)-len,"%s",bad[i]);
        if (parseMetrics(row).ok) return 1;
    }
    snprintf(row+len,sizeof(row)-len," pointer_requested=1 pointer_active=0 pointer_down=4294967295 pointer_up=7");
    Metrics a=parseMetrics(row),b=a;
    if (!a.ok || !a.routes || metricsComparable(old,a)) return 1;
    b.value[PointerDown]=1;
    b.value[Active]=1;
    if (!metricsComparable(a,b) || b.value[PointerDown]-a.value[PointerDown]!=2) return 1;
    b.value[Requested]=0;
    if (metricsComparable(a,b)) return 1;
    puts("PASS pen guide: native and pointer fields, pending switch, malformed input, wrap and changed route");
    return 0;
}
