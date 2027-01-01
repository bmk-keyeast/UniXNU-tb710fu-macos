/* Run with clang -std=c11 -Wall -Wextra -Werror -Iinclude -Isrc tests/region_test.c. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "nw_region_policy.h"

enum { CN = 0x434e, JP = 0x4a50, WORLD = NW_REGION_WORLD };
int main(void) {
  unsigned count = 0;
  for (unsigned n = 0; n < 65536; ++n) count += nw_region_code(n);
  assert(count == 249 && nw_region_code(CN) && nw_region_code(JP));
  assert(!nw_region_code(0) && !nw_region_code(WORLD) && !nw_region_code(0x5858));
  assert(!nw_region_code(0x5a5a) && !nw_region_code(0x636e) && !nw_region_code(CN + 65536u));

  const uint64_t detection = (1000ull << 16) | CN;
  assert(nw_region_recent(detection, CN, 1001));
  assert(!nw_region_recent(detection, CN, 999));
  assert(!nw_region_recent(detection, CN, 1000 + NW_REGION_GUARD_MS));
  assert(!nw_region_recent(detection, WORLD, 1200));
  assert(!nw_region_recent(detection, JP, 1200));
  assert(!nw_region_recent((1000ull << 16) | WORLD, WORLD, 1200));

  struct nw_region_policy p = {0};
  assert(!nw_region_step(&p, 1, 0, CN, 1, 1) && nw_region_submit(&p, CN, 1) == -EBUSY);
  assert(!nw_region_step(&p, 2, 0x5858, 0, 1, 1) && !p.status.applied);
  assert(!nw_region_step(&p, 3, CN, CN, 1, 1) && nw_region_submit(&p, JP, 3) == -EBUSY);
  assert(!nw_region_step(&p, 4, WORLD, 0, 0, 1) && nw_region_submit(&p, CN, 4) == -EOPNOTSUPP);
  assert(!nw_region_step(&p, 5, WORLD, 0, 1, 1));
  assert(!nw_region_step(&p, 8004, WORLD, 0, 1, 1));
  assert(!nw_region_step(&p, 8005, WORLD, 0, 1, 0));
  assert(nw_region_step(&p, 8006, WORLD, 0, 1, 1));
  assert(!nw_region_step(&p, 8007, WORLD, 0, 1, 1));
  assert(nw_region_submit(&p, CN, 8008) == -EBUSY);
  assert(!nw_region_step(&p, 90000, WORLD, 0, 1, 1));
  assert(nw_region_submit(&p, WORLD, 90001) == -EINVAL);
  assert(!nw_region_submit(&p, CN, 90002) && p.status.phase == NW_REGION_QUEUED);
  assert(nw_region_submit(&p, JP, 90002) == -EBUSY);
  assert(!nw_region_step(&p, 90003, JP, JP, 1, 1) && p.status.phase == NW_REGION_CONFLICT);
  assert(!nw_region_step(&p, 90004, WORLD, 0, 1, 1));
  assert(!nw_region_submit(&p, CN, 90005));
  assert(nw_region_step(&p, 90006, WORLD, 0, 1, 1));
  assert(!nw_region_step(&p, 90007, WORLD, CN, 1, 1) && p.status.phase == NW_REGION_WAITING);
  assert(!nw_region_step(&p, 90008, CN, CN, 1, 1) && p.status.phase == NW_REGION_CONFIRMED);
  assert(!nw_region_step(&p, 90009, WORLD, 0, 1, 1) && p.status.phase == NW_REGION_CHANGED);
  assert(!nw_region_submit(&p, 0, 90010) && !p.status.requested && p.status.phase == NW_REGION_AUTO);
  assert(!nw_region_submit(&p, CN, 180000));
  assert(!nw_region_step(&p, 200000, CN, CN, 1, 1) && p.status.phase == NW_REGION_TIMEOUT);
  assert(!nw_region_step(&p, 200001, WORLD, 0, 1, 1));
  assert(!nw_region_submit(&p, CN, 200002));
  assert(!nw_region_submit(&p, 0, 200003));
  assert(!nw_region_step(&p, 200004, CN, CN, 1, 1) && p.status.phase == NW_REGION_AUTO);
  struct nw_wifi_status channels = { .channels = 7,
    .channel_mhz = {2412, 5180, 5745, 5765, 5805, 5825, 5955}, .channel_passive = 1u << 3, .channel_radar = 1u << 4 };
  nw_region_channels(&p.status, &channels);
  assert(p.status.active5 == 3 && p.status.passive5 == 2 && p.status.upper_mask == 17);
  puts("PASS 11d guard, country selection, conflict, timeout, cancellation, DFS and passive channels");
  return 0;
}
