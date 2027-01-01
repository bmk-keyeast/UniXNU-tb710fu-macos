/* Hardware-independent tests for rc, freshness and country-source ordering. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "nw_country_ie.h"
#include "nw_region_hint.h"

enum { CN = 0x434e, JP = 0x4a50, WORLD = NW_REGION_WORLD, ALL = 7 };
static uint64_t reply(unsigned id, unsigned alpha, unsigned error) {
  return (uint64_t)id << 32 | error << 16 | alpha;
}
static void evidence(void) {
  struct nw_country_observation o = {0};
  struct nw_bss_info a = {.bssid={2,0,0,0,1,1}, .freq_mhz=5300, .age_ms=20,
      .ie_len=10, .ie={0,0,7,6,'C','N',' ',36,4,20}};
  struct nw_bss_info b = a;
  assert(nw_country_ie(a.ie,10)==CN);
  for (unsigned len=0;len<10;len++) assert(nw_country_ie(a.ie,len)==0);
  for (unsigned v=0;v<=255;v++) {
    b.ie[3]=v;
    assert(nw_country_ie(b.ie,10)==(v==6?CN:0));
  }
  b=a; b.ie[6]=0; assert(!nw_country_ie(b.ie,10));
  b=a; b.ie[4]='X'; b.ie[5]='X'; assert(!nw_country_ie(b.ie,10));
  b=a; memcpy(b.ie+10,b.ie,10); assert(!nw_country_ie(b.ie,20));
  b=a;
  nw_country_record(&o,&a,0); assert(!nw_country_consensus(&o));
  b.bssid[5]++; nw_country_record(&o,&b,0); assert(!nw_country_consensus(&o));
  b.freq_mhz=5745; b.age_ms=15001; nw_country_record(&o,&b,0); assert(!nw_country_consensus(&o));
  b.age_ms=50; nw_country_record(&o,&b,0); assert(nw_country_consensus(&o)==CN);
  b.ie[4]='J'; b.ie[5]='P'; nw_country_record(&o,&b,0); assert(!nw_country_consensus(&o));
  memset(&o,0,sizeof(o)); nw_country_record(&o,&a,1); assert(nw_country_consensus(&o)==CN);
}
static void offline_build_gate(void) {
  struct nw_region_hint h = {0};
  /* Both a daemon replay and an explicit request must be rejected before
   * the first wiphy is available on the default build. */
  assert(!nw_hint_caps(ALL,1,0));
  assert(nw_hint_caps(ALL,0,0)==(NW_CAP_CURRENT|NW_CAP_11D));
  assert(nw_hint_set(&h,CN,1,nw_hint_caps(0,1,0))==-EOPNOTSUPP);
  assert(nw_hint_set(&h,CN,0,nw_hint_caps(0,1,0))==-EOPNOTSUPP);
  assert(!h.bootstrapped && !h.preference && !h.source);
  assert(!nw_hint_step(&h,100,WORLD,CN,NW_CAP_CURRENT|NW_CAP_11D,1,0));
  assert(nw_hint_step(&h,1800,WORLD,CN,NW_CAP_CURRENT|NW_CAP_11D,1,0)==NW_HINT_SEND);
  assert(h.source==NW_HINT_AIR && !h.preference);
  h=(struct nw_region_hint){0};
  assert(!nw_hint_set(&h,CN,1,nw_hint_caps(0,1,1)) && h.preference==CN);
  nw_hint_reset(&h);
  assert(h.preference==CN && h.phase==NW_REGION_QUEUED);
  assert(!nw_hint_step(&h,10,CN,CN,ALL,1,0) && h.phase==NW_REGION_CONFIRMED);
  assert(!nw_hint_set(&h,0,0,nw_hint_caps(0,1,0)) && !h.preference);
  assert(nw_hint_set(&h,JP,0,nw_hint_caps(0,0,1))==-EOPNOTSUPP);
}

int main(void) {
  offline_build_gate();
  evidence();
  struct nw_region_hint h = {0};
  struct nw_region_status s = {0};
  uint64_t stale=reply(3, CN, 0);
  assert(!nw_hint_step(&h,100,WORLD,CN,ALL,1,stale));
  assert(!nw_hint_step(&h,1599,WORLD,CN,ALL,1,stale));
  assert(!nw_hint_step(&h,1600,WORLD,CN,ALL,0,stale));
  assert(nw_hint_step(&h,1800,WORLD,CN,ALL,1,stale)==NW_HINT_SEND);
  assert(h.source==NW_HINT_AIR && h.target==CN);
  assert(!nw_hint_step(&h,1850,CN,CN,ALL,1,stale) && h.phase==NW_REGION_WAITING);
  assert(!nw_hint_step(&h,1940,WORLD,CN,ALL,1,reply(4,CN,0)) && h.phase==NW_REGION_WAITING);
  assert(!nw_hint_step(&h,2000,CN,CN,ALL,1,reply(4,CN,0)) && h.phase==NW_REGION_CONFIRMED);
  assert(nw_hint_set(&h,0x5858,0,h.capabilities)==-EINVAL);
  assert(!nw_hint_set(&h,JP,0,h.capabilities));
  assert(!nw_hint_set(&h,CN,1,h.capabilities) && h.preference==JP);
  assert(nw_hint_step(&h,6000,CN,CN,ALL,1,reply(4,CN,0))==NW_HINT_SEND);
  assert(h.target==JP && h.source==NW_HINT_MANUAL);
  assert(nw_hint_set(&h,CN,0,h.capabilities)==-EBUSY);
  assert(!nw_hint_step(&h,7000,CN,CN,ALL,1,reply(5,0,3)) && h.phase==NW_REGION_FAILED);
  nw_hint_snapshot(&s,&h);
  assert(s.rejection==3 && s.target==JP && s.preference==JP && s.observed==CN);
  assert(!nw_hint_step(&h,9000,CN,CN,ALL,1,reply(6,JP,0)) && h.phase==NW_REGION_FAILED);
  nw_hint_reset(&h);
  assert(h.preference==JP && h.phase==NW_REGION_QUEUED);
  assert(nw_hint_step(&h,10000,WORLD,0,ALL,1,0)==NW_HINT_SEND);
  assert(!nw_hint_step(&h,22000,WORLD,0,ALL,1,0) && h.phase==NW_REGION_TIMEOUT);
  assert(!nw_hint_set(&h,0,0,h.capabilities));
  assert(nw_hint_step(&h,23000,WORLD,0,ALL,1,0)==NW_HINT_RELEASE);
  assert(!nw_hint_step(&h,24000,WORLD,0,ALL,1,0) && h.phase==NW_REGION_AUTO);
  assert(!nw_hint_set(&h,CN,0,h.capabilities));
  assert(!nw_hint_step(&h,27000,CN,0,ALL,1,0) && h.phase==NW_REGION_CONFIRMED);
  assert(!nw_hint_set(&h,JP,0,h.capabilities));
  assert(nw_hint_step(&h,27500,CN,0,ALL,1,0)==NW_HINT_SEND);
  assert(!nw_hint_set(&h,0,0,h.capabilities));
  assert(nw_hint_step(&h,28000,JP,CN,ALL,1,reply(1,JP,0))==NW_HINT_RELEASE);
  assert(!nw_hint_step(&h,30000,JP,CN,ALL,0,reply(1,JP,0)));
  assert(h.source==NW_HINT_RETURN && h.phase==NW_REGION_QUEUED);
  assert(nw_hint_step(&h,32000,JP,CN,ALL,1,reply(1,JP,0))==NW_HINT_SEND);
  assert(h.source==NW_HINT_AIR && !h.preference && h.target==CN);
  assert(!nw_hint_step(&h,33000,JP,0,ALL,1,reply(2,JP,0)) && h.phase==NW_REGION_CONFLICT);
  nw_hint_reset(&h);
  assert(!nw_hint_step(&h,34000,JP,CN,1,1,0));
  assert(nw_hint_set(&h,CN,0,h.capabilities)==-EOPNOTSUPP);
  assert(!nw_hint_step(&h,41000,JP,CN,1,1,0));
  assert(!nw_hint_step(&h,45000,0,CN,1,1,0));
  /* An associated station can acquire evidence after boot. Its native
   * update wins over an unsent automatic fallback. */
  h=(struct nw_region_hint){0};
  assert(!nw_hint_step(&h,10,WORLD,CN,ALL,1,0));
  assert(!nw_hint_step(&h,2000,WORLD,CN,ALL,0,0) && h.phase==NW_REGION_QUEUED);
  assert(!nw_hint_step(&h,2100,JP,CN,ALL,1,0) && !h.target && !h.source);
  assert(nw_hint_step(&h,2200,WORLD,CN,ALL,1,0)==NW_HINT_SEND);
  assert(!nw_hint_set(&h,JP,1,h.capabilities) && h.preference==JP);
  assert(!nw_hint_step(&h,3000,WORLD,CN,ALL,0,0));
  assert(nw_hint_step(&h,5500,CN,CN,ALL,1,reply(1,CN,0))==NW_HINT_SEND);
  assert(!nw_hint_step(&h,6500,JP,CN,ALL,1,reply(2,JP,0)) && h.phase==NW_REGION_CONFIRMED);
  assert(!nw_hint_set(&h,0,0,h.capabilities));
  assert(nw_hint_step(&h,6700,JP,0,ALL,0,0)==NW_HINT_RELEASE);
  assert(!nw_hint_step(&h,8000,JP,0,ALL,1,0) && h.phase==NW_REGION_AUTO);
  assert(!nw_hint_step(&h,9000,JP,CN,ALL,1,0));
  assert(nw_hint_step(&h,11000,JP,CN,ALL,1,0)==NW_HINT_SEND);
  assert(!nw_hint_step(&h,11900,WORLD,CN,ALL,1,reply(1,0,1)) && h.phase==NW_REGION_FAILED);
  assert(!nw_hint_step(&h,75000,WORLD,CN,ALL,1,reply(1,0,1)));
  assert(!nw_hint_step(&h,76000,WORLD,JP,ALL,1,reply(1,0,1)));
  assert(nw_hint_step(&h,78000,WORLD,JP,ALL,1,reply(1,0,1))==NW_HINT_SEND);
  assert(!h.rejection && h.attempts==2);
  assert(!nw_hint_step(&h,79000,WORLD,JP,ALL,1,reply(2,0,5)) && h.phase==NW_REGION_FAILED);
  assert(!nw_hint_step(&h,150000,WORLD,CN,ALL,1,0));
  assert(!nw_hint_step(&h,152000,WORLD,CN,ALL,1,0) && h.phase==NW_REGION_FAILED);
  assert(!nw_hint_set(&h,CN,0,h.capabilities));
  assert(!nw_hint_step(&h,160000,0,0,ALL,0,0));
  assert(!nw_hint_step(&h,181000,0,0,ALL,0,0) && h.phase==NW_REGION_TIMEOUT);
  assert(!nw_hint_set(&h,CN,0,h.capabilities));
  assert(nw_hint_step(&h,182000,WORLD,CN,ALL,1,0)==NW_HINT_SEND);
  puts("PASS region evidence, automatic mode, manual preference, reset, busy, startup race, rejection, stale reply and timeout");
  return 0;
}
