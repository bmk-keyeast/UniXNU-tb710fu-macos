/* A choice asks the on-board 802.11d detector to check a location. It
 * never supplies a country code to WMI, changes channel flags, or disables
 * subsequent discovery. A valid applied domain always wins. */
#ifndef NW_REGION_POLICY_H
#define NW_REGION_POLICY_H
#include "nw_abi.h"

#define NW_REGION_WORLD 0x3030u
#define NW_REGION_AUTO_DELAY 8000u
#define NW_REGION_WAIT_MS 20000u
#define NW_REGION_GUARD_MS 60000u

struct nw_region_policy {
  struct nw_region_status status;
  uint64_t deadline, auto_at, next_scan;
  unsigned automatic_done;
};

/* ISO 3166-1 alpha-2 only. Exclude pseudo-regions and world even for a
 * privileged caller. Keep this list in sync with the region picker. */
static inline int nw_region_code(unsigned value) {
  static const char codes[] =
      "ADAEAFAGAIALAMAOAQARASATAUAWAXAZ"
      "BABBBDBEBFBGBHBIBJBLBMBNBOBQBRBSBTBVBWBYBZ"
      "CACCCDCFCGCHCICKCLCMCNCOCRCUCVCWCXCYCZ"
      "DEDJDKDMDODZECEEEGEHERESETFIFJFKFMFOFR"
      "GAGBGDGEGFGGGHGIGLGMGNGPGQGRGSGTGUGWGY"
      "HKHMHNHRHTHUIDIEILIMINIOIQIRISITJEJMJOJP"
      "KEKGKHKIKMKNKPKRKWKYKZLALBLCLILKLRLSLTLULVLY"
      "MAMCMDMEMFMGMHMKMLMMMNMOMPMQMRMSMTMUMVMWMXMYMZ"
      "NANCNENFNGNINLNONPNRNUNZOMPAPEPFPGPHPKPLPMPNPRPSPTPWPY"
      "QARERORSRURWSASBSCSDSESGSHSISJSKSLSMSNSOSRSSSTSVSXSYSZ"
      "TCTDTFTGTHTJTKTLTMTNTOTRTTTVTWTZUAUGUMUSUYUZ"
      "VAVCVEVGVIVNVUWFWSYEYTZAZMZW";
  if (value < 0x4141 || value > 0x5a5a) return 0;
  for (unsigned i = 0; i + 1 < sizeof(codes) - 1; i += 2)
    if (((unsigned)codes[i] << 8 | (unsigned)codes[i + 1]) == value) return 1;
  return 0;
}

static inline int nw_region_recent(uint64_t event, unsigned domain, uint64_t now) {
  return event && nw_region_code(domain) && (event & 0xffffu) == domain &&
         now >= (event >> 16) && now - (event >> 16) < NW_REGION_GUARD_MS;
}

static inline int nw_region_pending(const struct nw_region_status *s) {
  return s->phase == NW_REGION_QUEUED || s->phase == NW_REGION_WAITING;
}

static inline int nw_region_submit(struct nw_region_policy *p, unsigned code, uint64_t now) {
  struct nw_region_status *s = &p->status;
  if (!code) {
    s->requested = 0;
    if (s->phase != NW_REGION_OFFLINE && s->phase != NW_REGION_UNSUPPORTED) s->phase = NW_REGION_AUTO;
    p->deadline = 0;
    return 0;
  }
  if (!nw_region_code(code)) return -EINVAL;
  if (s->phase == NW_REGION_OFFLINE) return -ENETDOWN;
  if (s->phase == NW_REGION_UNSUPPORTED) return -EOPNOTSUPP;
  if (s->applied != NW_REGION_WORLD || nw_region_pending(s) || now < p->next_scan) return -EBUSY;
  s->requested = code;
  s->phase = NW_REGION_QUEUED;
  p->deadline = now + NW_REGION_WAIT_MS;
  return 0;
}

/* Step on the wireless executor. Return true once per permitted refresh.
 * A missing domain, an unknown code and the actual world domain differ.
 * A delayed result cannot turn a failed or cancelled request into success. */
static inline int nw_region_step(struct nw_region_policy *p, uint64_t now,
                                 unsigned domain, unsigned learned, int supported, int ready) {
  struct nw_region_status *s = &p->status;
  s->applied = domain == NW_REGION_WORLD || nw_region_code(domain) ? domain : 0;
  s->learned = nw_region_code(learned) ? learned : 0;
  if (!supported) {
    s->phase = NW_REGION_UNSUPPORTED;
    s->requested = 0;
    return 0;
  }
  if (s->phase == NW_REGION_OFFLINE || s->phase == NW_REGION_UNSUPPORTED)
    s->phase = NW_REGION_AUTO;
  if (nw_region_pending(s) && now >= p->deadline) s->phase = NW_REGION_TIMEOUT;
  if (s->phase == NW_REGION_CONFIRMED && s->applied != s->requested)
    s->phase = NW_REGION_CHANGED;
  if (s->applied != NW_REGION_WORLD) {
    p->auto_at = 0;
    if (nw_region_pending(s) && s->applied)
      s->phase = (s->requested == s->applied) ? NW_REGION_CONFIRMED : NW_REGION_CONFLICT;
    return 0;
  }
  if (!p->auto_at) p->auto_at = now + NW_REGION_AUTO_DELAY;
  if (!ready || now < p->next_scan) return 0;
  if (s->phase == NW_REGION_QUEUED) {
    s->phase = NW_REGION_WAITING;
  } else if (s->phase != NW_REGION_AUTO || p->automatic_done || now < p->auto_at) {
    return 0;
  }
  p->automatic_done = 1;
  p->next_scan = now + NW_REGION_GUARD_MS;
  return 1;
}

static inline void nw_region_channels(struct nw_region_status *out, const struct nw_wifi_status *in) {
  out->active5 = out->passive5 = out->upper_mask = 0;
  for (unsigned i = 0; i < in->channels && i < NW_WIFI_MAX_CHANNELS; ++i) {
    unsigned mhz = in->channel_mhz[i];
    if (mhz < 5000 || mhz >= 5925) continue;
    if (((in->channel_radar | in->channel_passive) >> i) & 1u) { ++out->passive5; continue; }
    ++out->active5;
    if (mhz >= 5745 && mhz <= 5825 && !((mhz - 5745) % 20))
      out->upper_mask |= 1u << ((mhz - 5745) / 20);
  }
}
#endif
