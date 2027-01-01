/* Country IEs are evidence of location only. The wiphy and firmware
 * remain the sole source of every channel and power limit. */
#ifndef NW_COUNTRY_IE_H
#define NW_COUNTRY_IE_H
#include "nw_region_policy.h"

struct nw_country_observation {
  unsigned first, other, linked;
  uint8_t addr[6];
  unsigned frequency;
  int corroborated;
};

/* Require a complete three-byte country and at least one sub-band, with
 * optional zero padding. Ignore a truncated tail in the bounded scan cache.
 * A bad/duplicate country element is never a location hint. */
static inline unsigned nw_country_ie(const uint8_t *p, unsigned len) {
  unsigned code = 0;
  for (unsigned i = 0; i + 2 <= len;) {
    unsigned type = p[i++], n = p[i++];
    if (n > len - i) return type == 7 ? 0 : code;
    if (type == 7) {
      if (code || n < 6 || n % 3 == 2 || (n % 3 == 1 && p[i+n-1] != 0)) return 0;
      if (p[i+2] != ' ' && p[i+2] != 'I' && p[i+2] != 'O' && p[i+2] != 'X' &&
          !(p[i+2] >= 1 && p[i+2] <= 5)) return 0;
      code = ((unsigned)p[i] << 8) | p[i+1];
      if (!nw_region_code(code)) return 0;
    }
    i += n;
  }
  return code;
}

static inline void nw_country_record(struct nw_country_observation *o,
                                     const struct nw_bss_info *b, int current) {
  if (!b->ie_len || b->ie_len > sizeof(b->ie) || !b->freq_mhz ||
      (b->bssid[0] & 1) || b->age_ms > 15000u) return;
  if (!(b->bssid[0] | b->bssid[1] | b->bssid[2] | b->bssid[3] | b->bssid[4] | b->bssid[5])) return;
  unsigned code = nw_country_ie(b->ie, b->ie_len);
  if (!code) return;
  if (current) o->linked = code;
  if (!o->first) {
    o->first = code;
    o->frequency = b->freq_mhz;
    for (unsigned i = 0; i < 6; ++i) o->addr[i] = b->bssid[i];
  } else if (code != o->first) {
    o->other = code;
  } else if (b->freq_mhz != o->frequency) {
    for (unsigned i = 0; i < 6; ++i)
      if (o->addr[i] != b->bssid[i]) o->corroborated = 1;
  }
}

static inline unsigned nw_country_consensus(const struct nw_country_observation *o) {
  /* Multiple SSIDs on a single radio count only once. A lone unassociated
   * beacon is never sufficient. Do not vote through conflicting evidence. */
  if (o->other || (!o->corroborated && !o->linked)) return 0;
  return o->first;
}
#endif
