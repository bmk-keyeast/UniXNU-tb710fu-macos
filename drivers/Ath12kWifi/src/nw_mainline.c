/* Board requests/status and Ethernet ownership. Wireless state is exclusively
 * cfg80211/mac80211; password authentication is exclusively wpa_supplicant. */
#include "lx_pci.h"
#include <net/mac80211.h>
#include <net/regulatory.h>
#include "cfg80211/core.h"
#include "nw_mainline.h"
#include "nw_cfg80211_control.h"
#include "nw_scan_policy.h"
#include "nw_bss_policy.h"
#include "nw_country_ie.h"
#include "nw_events.h"

#define UI_BSS_MAX 128
static spinlock_t boundary_lock;
static struct nw_wifi_status status;
static struct nw_bss_info *bsses;
/* The extra slot belongs to the live association, never to a scan reader. */
static bool associated_valid, hidden_ambiguous;
static u64 associated_seen_ms;
static unsigned bss_count, rx_drops;
static u64 bss_snapshot_ms;
/* OPD2515 #13: one successful channel sweep cannot satisfy a later
 * location request for a different set of channels. The bitmap follows
 * this board's live regulatory channel table, including DFS channels. */
static struct {
  u64 pending, completed[NW_WIFI_MAX_CHANNELS], retry_after;
} scan_coverage;
static u64 bss_clear_ms;
static bool bss_clear_valid;
static bool bss_held[UI_BSS_MAX];
static unsigned scan_cursor, beacon_cursor;
static uint64_t page_revision[2];
static u8 joining_bssid[ETH_ALEN];
static s64 sleep_lead_ms;
/* Same lifetime as IEEE80211_SCAN_RESULT_EXPIRE in the pinned cfg80211. */
#define JOIN_HINT_MAX_AGE_MS 30000u
struct ui_request {
  u64 hint_until;
  unsigned operation, frequency;
  u8 ssid[32], ssid_length, bssid[6], has_bssid;
  char password[64];
  u8 password_length, enabled, scan_frequency_count;
  u32 scan_frequencies[NW_WIFI_SCAN_FREQUENCIES_MAX];
  struct nw_wifi_scan_names scan_names;
};
static struct ui_request ui;
static struct { bool pending, enabled, transition, applied; unsigned revision; } radio;
static u64 scan_deadline;
/* Only non-cached menu requests may trigger an associated scan. Give a new
 * link time to finish address setup, and bound retries even after an abort. */
#define MENU_SCAN_SETTLE_MS 10000u
#define MENU_SCAN_INTERVAL_MS 20000u
#define MENU_TX_QUIET_MS 2000u
#define MENU_TX_MAX_HOLD_MS 10000u
static u64 menu_tx_until, menu_hold_until;
static u64 menu_scan_after;
static bool scan_waiting, scan_dispatching;
static struct {
  bool active;
  u64 generation;
  unsigned long started;
} scan_refresh;
static u64 join_deadline;
static bool join_waiting;
/* airportd retries as a new JOIN, so the supplicant's first-scan hint would
 * otherwise be installed again. Keep only the last pre-auth miss, never a key. */
static bool hint_awaiting_auth;
static struct { u64 until_ms; u8 length, ssid[32]; } missed_hint;
/* An association that misses its deadline is usually the firmware scan losing
 * arbitration, not a bad key. wpa_supplicant owns its own retry timer, so the
 * deadline may only re-arm a bounded number of times before we give up. */
#define JOIN_ATTEMPT_MAX 3
static unsigned join_attempts;
struct tx_packet { struct tx_packet *next; unsigned length, epoch; void *context; nw_packet_reader reader; void (*release)(void *); u8 bytes[]; };
static struct tx_packet *tx_head, *tx_tail;
static unsigned tx_count, tx_bytes, epoch;
static bool stopping;
static enum { SCAN_ACK_NONE, SCAN_ACK_DEFERRED, SCAN_ACK_CANCELLED } scan_ack_pending;
static struct work_struct transmit_work;
static void transmit(void);
static void transmit_run(struct work_struct *work) {
  (void)work; transmit(); nw_mainline_poll();
}

static int status_result(int result) {
  switch (result) {
  case NW_CONTROL_OK: return NW_RES_OK;
  case NW_CONTROL_AUTH_FAILED: return NW_RES_BAD_KEY;
  case NW_CONTROL_TIMED_OUT: return NW_RES_TIMEOUT;
  case NW_CONTROL_NOT_FOUND: return NW_RES_NOT_FOUND;
  case NW_CONTROL_UNSUPPORTED: return NW_RES_UNSUPPORTED;
  default: return NW_RES_FAILED;
  }
}
/* Read under boundary_lock. The UI may reuse a snapshot throughout an
 * association, including after sleep. Never make an old entry young again. */
static u32 bss_age_ms(const struct nw_bss_info *entry, u64 now) {
  if (now < bss_snapshot_ms || now - bss_snapshot_ms > 0xffffffffu - entry->age_ms)
    return 0xffffffffu;
  return entry->age_ms + (u32)(now - bss_snapshot_ms);
}
static bool bss_cleared(const struct nw_bss_info *bss) {
  return bss_clear_valid &&
      (bss_snapshot_ms <= bss_clear_ms || bss->age_ms >= bss_snapshot_ms - bss_clear_ms);
}
/* The worker restores the radio before any new frames can arrive. Account
 * for the part of the elapsed time that jiffies (mach_absolute_time) missed.
 * Like UniXNU/Ath12kWifi, compare it with the sleep-inclusive clock. */
static s64 bss_clock_lead(void) {
  const u64 active = lx_now_ns();
  return ((s64)lx_boottime_ns() - (s64)active) / 1000000;
}
static void age_parked_bsses(void) {
  struct net_device *dev = nw_cfg80211_primary();
  const s64 lead = bss_clock_lead();
  const s64 elapsed = lead - sleep_lead_ms;
  if (!dev || elapsed <= 0) return;
  sleep_lead_ms = lead;
  struct cfg80211_registered_device *rdev = wiphy_to_rdev(dev->ieee80211_ptr->wiphy);
  if (elapsed >= 1000) cfg80211_bss_age(rdev, elapsed / 1000);
  /* The native helper takes whole seconds. Preserve the fractional part
   * across short sleeps so that the 30 s cutoff stays exact. */
  const unsigned long rest = msecs_to_jiffies(elapsed % 1000);
  if (rest) {
    struct cfg80211_internal_bss *entry;
    spin_lock_bh(&rdev->bss_lock);
    list_for_each_entry(entry, &rdev->bss_list, list) entry->ts -= rest;
    spin_unlock_bh(&rdev->bss_lock);
  }
}
/* boundary_lock protects both the snapshot and the current peer. Cached
 * apple80211 reads need not start a new scan. Keep the surviving rows dense
 * and in scan order without resetting the time base or the scan sequence. */
static bool keep_cached_bss(const struct nw_bss_info *bss, bool held, u64 now) {
  if (held) return true;
  /* age_parked_bsses folds sleep into cfg80211 ages. Compare on the
   * sleep-inclusive timeline, even when a clear races resume or a reader
   * still holds the pre-sleep snapshot. Don't subtract an age from zero. */
  const bool cleared = bss_cleared(bss);
  if (!cleared && bss_age_ms(bss, now) <= JOIN_HINT_MAX_AGE_MS) return true;
  if (!(status.state >= NW_STA_AUTH && ether_addr_equal(status.bssid, bss->bssid)) &&
      !(status.state == NW_STA_AUTH && ether_addr_equal(joining_bssid, bss->bssid))) return false;
  /* Removing an old conflicting probe must not turn its hidden beacon
   * into a trusted current-network record for the same address. */
  if (!cleared) return true;
  if (status.freq_mhz && status.freq_mhz != bss->freq_mhz) return false;
  if (!status.ssid_len || !bss->ssid_len ||
      (status.ssid_len == bss->ssid_len && !memcmp(status.ssid, bss->ssid, bss->ssid_len))) return true;
  if (status.state >= NW_STA_ASSOC) hidden_ambiguous = true;
  return false;
}
static void expire_cached_bsses(u64 now) {
  unsigned kept = 0, scan_kept = 0, beacon_kept = 0;
  for (unsigned i = 0; i < bss_count; i++) {
    const struct nw_bss_info *bss = &bsses[i];
    if (!keep_cached_bss(bss, bss_held[i], now)) continue;
    /* Count the surviving rows already delivered to each reader. The original
     * cursors must stay fixed until every expired row has been accounted for. */
    if (i < scan_cursor) scan_kept++;
    if (i < beacon_cursor) beacon_kept++;
    if (kept != i) { bsses[kept] = *bss; bss_held[kept] = bss_held[i]; }
    kept++;
  }
  if (kept != bss_count) {
    ++page_revision[0]; ++page_revision[1];
    scan_cursor = scan_kept;
    beacon_cursor = beacon_kept;
    nw_wifi_stats.bss_seen = bss_count = kept;
  }
}
static bool hint_channel_valid(u32 frequency) {
  for (unsigned i = 0; i < status.channels; i++)
    if (status.channel_mhz[i] == frequency) return true;
  return false;
}
/* Called synchronously by the cfg80211 worker with boundary_lock held.
 * Inspect the actual request after regulatory filtering. */
static u64 wildcard_channels(struct net_device *dev) {
  if (!dev || !dev->ieee80211_ptr) return 0;
  struct cfg80211_registered_device *rdev = wiphy_to_rdev(dev->ieee80211_ptr->wiphy);
  if (!rdev->scan_req) return 0;
  const struct cfg80211_scan_request *req = &rdev->scan_req->req;
  for (unsigned i = 0; i < req->n_ssids; ++i)
    if (req->ssids[i].ssid_len) return 0;
  u64 mask = 0;
  for (unsigned i = 0; i < req->n_channels; ++i)
    for (unsigned j = 0; j < status.channels; ++j)
      if (req->channels[i]->center_freq == status.channel_mhz[j]) {
        mask |= 1ULL << j;
        break;
      }
  return mask;
}
static bool menu_scan_covered(const u32 *mhz, size_t count, u64 now) {
  if (!status.channels) return false;
  for (size_t i = 0; i < (count ? count : status.channels); ++i) {
    unsigned j = 0;
    if (!count) j = i;
    else while (j < status.channels && status.channel_mhz[j] != mhz[i]) ++j;
    if (j == status.channels) return false;
    const u64 seen = scan_coverage.completed[j];
    if (!seen || now < seen || now - seen >= MENU_SCAN_INTERVAL_MS) return false;
  }
  return true;
}
static bool scan_snapshot(struct net_device *dev) {
  bool refreshed = false;
  struct cfg80211_registered_device *rdev = wiphy_to_rdev(dev->ieee80211_ptr->wiphy);
  struct cfg80211_internal_bss *entry;
  rcu_read_lock(); spin_lock_bh(&rdev->bss_lock);
  cfg80211_bss_expire(rdev);
  lx_shared_spin_lock(&boundary_lock);
  bss_count = 0;
  scan_cursor = beacon_cursor = 0;
  ++page_revision[0]; ++page_revision[1];
  bss_snapshot_ms = lx_boottime_ns() / 1000000ULL;
  const unsigned long snapshot_tick = msecs_to_jiffies(lx_now_ns() / 1000000ULL);
  status.scan_seq++;
  status.listed5 = status.named5 = status.skipped5 = status.skip5 = 0;
  status.listed157 = status.named157 = 0;
  list_for_each_entry(entry, &rdev->bss_list, list) {
    if (bss_count == UI_BSS_MAX) break;
    const struct cfg80211_bss_ies *ies = rcu_dereference(entry->pub.ies);
    unsigned skip = nw_bss_skip_reasons(entry, jiffies);
    if (!ies || skip) {
      if (entry->pub.channel && entry->pub.channel->band == NL80211_BAND_5GHZ) {
        status.skipped5++;
        status.skip5 |= skip | (!ies ? 32u : 0u);
      }
      continue;
    }
    bss_held[bss_count] = atomic_read(&entry->hold) != 0;
    struct nw_bss_info *out = &bsses[bss_count]; memset(out, 0, sizeof(*out));
    memcpy(out->bssid, entry->pub.bssid, ETH_ALEN);
    out->freq_mhz = entry->pub.channel->center_freq;
    out->signal_dbm = rdev->wiphy.signal_type == CFG80211_SIGNAL_TYPE_MBM ? entry->pub.signal / 100 : entry->pub.signal;
    out->caps = entry->pub.capability; out->beacon_int = entry->pub.beacon_interval;
    out->age_ms = jiffies_to_msecs(snapshot_tick - entry->ts);
    out->ie_len = min_t(size_t, ies->len, sizeof(out->ie)); memcpy(out->ie, ies->data, out->ie_len);
    const struct element *ssid = cfg80211_find_elem(WLAN_EID_SSID, ies->data, ies->len);
    if (ssid && ssid->datalen <= 32) { out->ssid_len = ssid->datalen; memcpy(out->ssid, ssid->data, ssid->datalen); }
    if (!keep_cached_bss(out, bss_held[bss_count], bss_snapshot_ms)) continue;
    /* A completed scan may only have replayed older, still-valid rows. */
    if (scan_refresh.active && time_after(entry->ts, scan_refresh.started)) refreshed = true;
    bss_count++;
    if (entry->pub.channel->band == NL80211_BAND_5GHZ) {
      status.listed5++;
      if (out->ssid_len) status.named5++;
      if (out->freq_mhz == 5785) {
        status.listed157++;
        if (out->ssid_len) status.named157++;
      }
    }
  }
  nw_wifi_stats.bss_seen = bss_count;
  lx_shared_spin_unlock(&boundary_lock); spin_unlock_bh(&rdev->bss_lock); rcu_read_unlock();
  return refreshed;
}
static int packet_read(void *context, size_t offset, void *destination, size_t length) {
  struct sk_buff *packet = context;
  if (offset > packet->len || length > packet->len - offset) return -EINVAL;
  return skb_copy_bits(packet, offset, destination, length);
}
static int input(struct net_device *dev, struct sk_buff *packet) {
  (void)dev;
  if (!skb_mac_header_was_set(packet) || skb_headroom(packet) < ETH_HLEN ||
      skb_mac_header(packet) != packet->data - ETH_HLEN) { rx_drops++; kfree_skb(packet); return -EINVAL; }
  skb_push(packet, ETH_HLEN);
  if (nw_events.rx_packet) {
    nw_wifi_stats.frames++; nw_events.rx_packet(packet, packet->len, packet_read);
    kfree_skb(packet); return 0;
  }
  if (skb_linearize(packet)) { rx_drops++; kfree_skb(packet); return -ENOMEM; }
  nw_wifi_stats.frames++;
  if (nw_events.rx) nw_events.rx(packet->data, packet->len); else rx_drops++;
  kfree_skb(packet); return 0;
}
static void input_flush(struct net_device *dev) { (void)dev; if (nw_events.rx_flush) nw_events.rx_flush(); }
/* Only the executor publishes or consumes the pending regulatory table.
 * Defer a new request until cfg80211 has published the previous one. */
int nw_mainline_country_pending(struct wiphy *wiphy) {
  return READ_ONCE(wiphy_to_rdev(wiphy)->requested_regd) != NULL;
}

/* Worker only. The radio snapshot is stable between polls. Do not walk a
 * live cfg80211 list, disclose a BSSID, or take an extra scan cursor. */
static bool current_peer(const struct nw_bss_info *b) {
  return status.state == NW_STA_UP && status.ssid_len && status.ssid_len <= sizeof(b->ssid) &&
         status.freq_mhz == b->freq_mhz && ether_addr_equal(status.bssid, b->bssid) &&
         status.ssid_len == b->ssid_len && !memcmp(status.ssid, b->ssid, status.ssid_len);
}

unsigned nw_mainline_country_evidence(void) {
  struct nw_country_observation o = {0};
  const u64 now = lx_boottime_ns() / 1000000ULL;
  lx_shared_spin_lock(&boundary_lock);
  if (bsses && radio.enabled && !radio.transition && !stopping) {
    for (unsigned i = 0; i < bss_count; ++i) {
      const struct nw_bss_info *b = &bsses[i];
      if (bss_cleared(b) || bss_age_ms(b, now) > 15000u) continue;
      nw_country_record(&o, b, current_peer(b));
    }
    /* This is the authenticated association's own IE, never a stale scan.
     * clear_connection(), auth, power and rejoin invalidate it. */
    if (associated_valid && !hidden_ambiguous && now >= associated_seen_ms &&
        current_peer(&bsses[UI_BSS_MAX]))
      nw_country_record(&o, &bsses[UI_BSS_MAX], 1);
  }
  lx_shared_spin_unlock(&boundary_lock);
  return nw_country_consensus(&o);
}
/* Called from the worker under the wiphy lock. Publish only the bands this
 * station scans and the kernel's applied domain, never a nearby AP's hint. */
static unsigned published_domain;
unsigned nw_mainline_refresh_channels(struct wiphy *wiphy) {
  uint16_t mhz[NW_WIFI_MAX_CHANNELS];
  uint64_t radar = 0, passive = 0;
  _Static_assert(NW_WIFI_MAX_CHANNELS <= 64, "channel masks cover the complete frequency list");
  unsigned count = 0;
  char country[2] = {'X', 'X'};
  unsigned domain = 0;
  rcu_read_lock();
  const struct ieee80211_regdomain *regd = rcu_dereference(wiphy->regd);
  if (regd) domain = ((unsigned char)regd->alpha2[0] << 8) | (unsigned char)regd->alpha2[1];
  if (regd && regd->alpha2[0] >= 'A' && regd->alpha2[0] <= 'Z' &&
      regd->alpha2[1] >= 'A' && regd->alpha2[1] <= 'Z')
    memcpy(country, regd->alpha2, sizeof(country));
  rcu_read_unlock();
  for (unsigned band = 0; band < NUM_NL80211_BANDS; band++) {
    const struct ieee80211_supported_band *sb = wiphy->bands[band];
    if (!sb) continue;
    for (int i = 0; i < sb->n_channels && count < NW_WIFI_MAX_CHANNELS; i++) {
      const struct ieee80211_channel *channel = &sb->channels[i];
      if (!nw_scan_channel_usable(channel)) continue;
      if (channel->flags & IEEE80211_CHAN_RADAR) radar |= 1ULL << count;
      if (nw_scan_passive_only(channel)) passive |= 1ULL << count;
      mhz[count++] = channel->center_freq;
    }
  }
  lx_shared_spin_lock(&boundary_lock);
  /* A previous listen-only sweep does not cover a newly active channel.
   * An in-flight scan must not republish the old coverage on completion. */
  if (published_domain != domain || status.channel_passive != passive || status.channel_radar != radar ||
      status.channels != count || memcmp(status.channel_mhz, mhz, count * sizeof(mhz[0])))
    memset(&scan_coverage, 0, sizeof(scan_coverage));
  published_domain = domain;
  memcpy(status.alpha2, country, sizeof(country));
  memcpy(status.channel_mhz, mhz, count * sizeof(mhz[0]));
  status.channel_radar = radar;
  status.channel_passive = passive;
  status.channels = count;
  lx_shared_spin_unlock(&boundary_lock);
  return domain;
}
static void update_channels(struct wiphy *wiphy) {
  nw_mainline_refresh_channels(wiphy);
}
static void ready(struct net_device *dev) {
  dev->input = input; dev->input_flush = input_flush;
  lx_shared_spin_lock(&boundary_lock);
  memcpy(status.mac, dev->dev_addr, ETH_ALEN); status.state = NW_STA_IDLE;
  lx_shared_spin_unlock(&boundary_lock);
  nw_wifi_hw_ready(wiphy_to_ieee80211_hw(dev->ieee80211_ptr->wiphy));
  nw_wifi_stats.stage = 4;
}
static void note_attempt(unsigned gen, unsigned mhz, unsigned stage, int result, unsigned match, unsigned skip) {
  if (mhz < 5000 || mhz >= 5925) return;
  lx_shared_spin_lock(&boundary_lock);
  status.last5_gen = gen; status.last5_mhz = mhz; status.last5_stage = stage;
  status.last5_rc = result; status.last5_match = match; status.last5_skip = skip;
  lx_shared_spin_unlock(&boundary_lock);
}
/* cfg80211 lends this BSS only for the response callback. Copy the actual
 * probe/beacon, never the request or response IEs from the control frame. */
static void remember_association(const struct cfg80211_bss *bss) {
  if (!bss->channel || !is_valid_ether_addr(bss->bssid)) return;
  rcu_read_lock();
  const struct cfg80211_bss_ies *ies = rcu_dereference(bss->ies);
  const struct element *name = NULL, *elem;
  if (ies && ies->len > 0) {
    for_each_element_id(elem, WLAN_EID_SSID, ies->data, ies->len) {
      if (name) { name = NULL; break; }
      name = elem;
    }
  }
  lx_shared_spin_lock(&boundary_lock);
  if (!stopping && bsses && status.state == NW_STA_KEYS && name && name->datalen && status.ssid_len &&
      status.freq_mhz == bss->channel->center_freq && ether_addr_equal(status.bssid, bss->bssid)) {
    if (name->datalen != status.ssid_len || memcmp(name->data, status.ssid, status.ssid_len)) {
      hidden_ambiguous = true;
      goto done;
    }
    struct nw_bss_info *saved = &bsses[UI_BSS_MAX];
    memset(saved, 0, sizeof(*saved));
    memcpy(saved->bssid, bss->bssid, ETH_ALEN);
    saved->freq_mhz = status.freq_mhz;
    saved->ssid_len = name->datalen;
    memcpy(saved->ssid, name->data, name->datalen);
    saved->caps = bss->capability;
    saved->beacon_int = bss->beacon_interval;
    saved->ie_len = min_t(size_t, ies->len, sizeof(saved->ie));
    memcpy(saved->ie, ies->data, saved->ie_len);
    associated_seen_ms = (bss->ts_boottime ? bss->ts_boottime : lx_boottime_ns()) / 1000000ULL;
    associated_valid = true;
  }
done:
  lx_shared_spin_unlock(&boundary_lock);
  rcu_read_unlock();
}
static void clear_connection(unsigned state) {
  memset(&scan_coverage, 0, sizeof(scan_coverage));
  associated_valid = hidden_ambiguous = false;
  memset(joining_bssid, 0, sizeof(joining_bssid));
  memset(bss_held, 0, sizeof(bss_held));
  menu_tx_until = menu_hold_until = 0;
  hint_awaiting_auth = false;
  status.tx_rate_100kbps = 0;
  status.state = state; memset(status.bssid, 0, sizeof(status.bssid));
  status.ssid_len = 0; memset(status.ssid, 0, sizeof(status.ssid)); status.freq_mhz = 0; status.signal_dbm = 0;
}
static void event(unsigned operation, int result, const struct nw_control_view *view) {
  if (stopping) return;
  struct net_device *dev = nw_cfg80211_primary();
  uint32_t value; size_t length;
  if (operation == NW_CONTROL_SCAN_STARTED) {
    lx_shared_spin_lock(&boundary_lock);
    scan_refresh.active = radio.enabled && !result;
    scan_coverage.pending = scan_refresh.active ? wildcard_channels(dev) : 0;
    scan_refresh.generation = view->header.generation;
    scan_refresh.started = jiffies;
    lx_shared_spin_unlock(&boundary_lock);
  }
  if (operation == NW_CONTROL_SCAN_DONE) {
    /* Wake the UI even on abort, without publishing partial results as new. */
    bool fresh = false;
    if (!result && dev) { fresh = scan_snapshot(dev); nw_wifi_stats.scans++; }
    lx_shared_spin_lock(&boundary_lock);
    /* Pair existing, cumulative WMI counters with this snapshot. An abort
     * has no new list. Never log the identity or contents of a network. */
    const u32 seq = !result && dev ? status.scan_seq : 0;
    const u32 listed5 = seq ? status.listed5 : 0, named5 = seq ? status.named5 : 0;
    const u32 listed157 = seq ? status.listed157 : 0, named157 = seq ? status.named157 : 0;
    /* Power, join and disconnect can cancel a scan before the worker
     * changes generation. Only that cancellation already owns this reply.
     * A deferred request alone must not hide an independent completion. */
    const bool cancelled = scan_ack_pending == SCAN_ACK_CANCELLED;
    const bool same_scan = scan_refresh.active && scan_refresh.generation == view->header.generation;
    const bool publish = same_scan && fresh && radio.enabled && !cancelled;
    if (same_scan) {
      if (publish) {
        for (unsigned i = 0; i < status.channels; ++i)
          if (scan_coverage.pending & (1ULL << i)) scan_coverage.completed[i] = bss_snapshot_ms;
        if (scan_waiting) scan_coverage.retry_after = 0;
      }
      scan_coverage.pending = 0;
      scan_refresh.active = false;
    }
    if (!cancelled) {
      scan_waiting = false;
      if (status.state == NW_STA_SCANNING) status.state = NW_STA_IDLE;
    }
    lx_shared_spin_unlock(&boundary_lock);
    lx_log(6, "wifi: scan done gen=%llu status=%d seq=%u fresh=%u publish=%u listed5=%u named5=%u "
           "listed157=%u named157=%u foreign157=%u rx157=%u",
           (unsigned long long)view->header.generation, result, seq, fresh, publish,
           listed5, named5, listed157, named157,
           __atomic_load_n(&nw_wifi_stats.foreign157, __ATOMIC_RELAXED),
           __atomic_load_n(&nw_wifi_stats.rx157, __ATOMIC_RELAXED));
    if (cancelled) return;
    if (publish && nw_events.scan_refreshed) nw_events.scan_refreshed();
    else if (nw_events.scan_done) nw_events.scan_done();
    return;
  }
  lx_shared_spin_lock(&boundary_lock);
  if (radio.transition || ui.operation == NW_CONTROL_JOIN_REQUEST || ui.operation == NW_CONTROL_DISCONNECT_REQUEST) {
    lx_shared_spin_unlock(&boundary_lock); return;
  }
  switch (operation) {
  case NW_CONTROL_AUTHENTICATE: {
    associated_valid = hidden_ambiguous = false;
    hint_awaiting_auth = false;
    status.state = NW_STA_AUTH;
    const void *peer = nw_control_get(view, NW_CONTROL_ATTR_BSSID, &length);
    if (peer && length == ETH_ALEN) memcpy(joining_bssid, peer, ETH_ALEN);
    const void *ssid = nw_control_get(view, NW_CONTROL_ATTR_SSID, &length);
    if (ssid && length <= 32) { status.ssid_len = length; memcpy(status.ssid, ssid, length); }
    break;
  }
  case NW_CONTROL_ASSOC_RESULT: {
    associated_valid = hidden_ambiguous = false;
    hint_awaiting_auth = false;
    if (nw_control_get_u32(view, NW_CONTROL_ATTR_STATUS_CODE, &value) || value) {
      join_waiting = false; join_attempts = 0;
      clear_connection(NW_STA_IDLE); status.result = NW_RES_REJECTED;
      lx_shared_spin_unlock(&boundary_lock); if (nw_events.connect_done) nw_events.connect_done(NW_RES_REJECTED); return;
    }
    status.state = NW_STA_KEYS;
    const void *address = nw_control_get(view, NW_CONTROL_ATTR_BSSID, &length);
    if (address && length == ETH_ALEN) memcpy(status.bssid, address, ETH_ALEN);
    if (!nw_control_get_u32(view, NW_CONTROL_ATTR_FREQUENCY, &value)) status.freq_mhz = value;
    for (unsigned i = 0; i < bss_count; i++) if (ether_addr_equal(bsses[i].bssid, status.bssid)) { status.signal_dbm = bsses[i].signal_dbm; break; }
    if (!nw_control_get_u32(view, NW_CONTROL_ATTR_SIGNAL, &value) && (s32)value >= -127 && (s32)value < 0)
      status.signal_dbm = (s32)value;
    break;
  }
  case NW_CONTROL_SET_PORT:
    if (result && status.state != NW_STA_UP) {
      join_waiting = false; join_attempts = 0;
      status.state = NW_STA_UP; status.result = NW_RES_OK;
      menu_scan_after = lx_boottime_ns() / 1000000ULL + MENU_SCAN_SETTLE_MS;
      lx_shared_spin_unlock(&boundary_lock); if (nw_events.connect_done) nw_events.connect_done(NW_RES_OK); return;
    }
    if (!result && status.state == NW_STA_UP) {
      clear_connection(NW_STA_IDLE); epoch++;
      lx_shared_spin_unlock(&boundary_lock);
      if (nw_events.link_lost) nw_events.link_lost(WLAN_REASON_UNSPECIFIED);
      return;
    }
    break;
  case NW_CONTROL_SET_OPERSTATE:
    if (!result && status.state == NW_STA_UP) {
      clear_connection(NW_STA_IDLE); epoch++;
      lx_shared_spin_unlock(&boundary_lock);
      if (nw_events.link_lost) nw_events.link_lost(WLAN_REASON_UNSPECIFIED);
      return;
    }
    break;
  case NW_CONTROL_DISCONNECTED: {
    bool notify = status.state == NW_STA_UP;
    bool failed_join = join_waiting; join_waiting = false; join_attempts = 0;
    clear_connection(status.state == NW_STA_OFF ? NW_STA_OFF : NW_STA_IDLE); epoch++;
    lx_shared_spin_unlock(&boundary_lock);
    if (notify && nw_events.link_lost) {
      value = 0; nw_control_get_u32(view, NW_CONTROL_ATTR_REASON, &value); nw_events.link_lost(value);
    }
    if (failed_join && nw_events.connect_done) nw_events.connect_done(NW_RES_REJECTED);
    return;
  }
  case NW_CONTROL_REPORT_RESULT:
    if (!nw_control_get_u32(view, NW_CONTROL_ATTR_REASON, &value) && value == NW_CONTROL_SCAN_REQUEST) {
      scan_waiting = false; if (status.state == NW_STA_SCANNING) status.state = NW_STA_IDLE;
      lx_shared_spin_unlock(&boundary_lock);
      if (nw_events.scan_done) nw_events.scan_done(); return;
    }
    if (result) {
      join_waiting = false; join_attempts = 0;
      clear_connection(NW_STA_IDLE); status.result = status_result(result);
      int completion = status.result; lx_shared_spin_unlock(&boundary_lock);
      if (nw_events.connect_done) nw_events.connect_done(completion); return;
    }
    break;
  }
  lx_shared_spin_unlock(&boundary_lock);
}
int nw_mainline_init(void) {
  memset(&scan_coverage, 0, sizeof(scan_coverage));
  scan_refresh.active = false;
  ++page_revision[0]; ++page_revision[1];
  associated_valid = hidden_ambiguous = false;
  scan_cursor = beacon_cursor = 0;
  bss_clear_valid = false;
  sleep_lead_ms = bss_clock_lead();
  memset(joining_bssid, 0, sizeof(joining_bssid));
  bss_snapshot_ms = menu_scan_after = menu_tx_until = menu_hold_until = 0;
  hint_awaiting_auth = false; memset(&missed_hint, 0, sizeof(missed_hint));
  spin_lock_init(&boundary_lock); memset(&status, 0, sizeof(status)); stopping = false;
  published_domain = 0;
  memzero_explicit(&ui, sizeof(ui)); bss_count = rx_drops = 0; scan_ack_pending = SCAN_ACK_NONE;
  memset(&radio, 0, sizeof(radio)); radio.enabled = true; scan_waiting = scan_dispatching = false; scan_deadline = 0;
  /* The radio is powered as soon as the module starts, so the station is idle and
   * not off. Leaving the zeroed NW_STA_OFF here makes every caller that asks for
   * the radio power read "off" until a join happens, and macOS then writes power
   * zero back and never associates. */
  status.state = NW_STA_IDLE;
  join_waiting = false; join_deadline = 0; join_attempts = 0;
  INIT_WORK(&transmit_work, transmit_run);
  /* Keep the UI snapshot outside the kernel collection's fixed data gap. */
  bsses = kcalloc(UI_BSS_MAX + 1, sizeof(*bsses), GFP_KERNEL);
  if (!bsses) return -ENOMEM;
  const struct nw_cfg80211_observer callbacks = { .ready = ready, .event = event, .channels = update_channels,
                                                  .attempt = note_attempt, .associated = remember_association };
  nw_cfg80211_observe(&callbacks);
  return 0;
}
static int request_scan(const u8 *ssid, size_t length, const u32 *mhz, size_t count,
                        bool menu, const struct nw_wifi_scan_names *names) {
  if (length > 32 || (length && !ssid) || count > NW_WIFI_SCAN_FREQUENCIES_MAX || (count && !mhz)) return -EINVAL;
  bool wildcard = !length && !names;
  if (names) {
    if (length || !names->count || names->count > NW_WIFI_SCAN_NAMES_MAX) return -EINVAL;
    for (unsigned i = 0; i < names->count; ++i) {
      if (names->records[i][0] > 32) return -EINVAL;
      if (!names->records[i][0]) wildcard = true;
    }
  }
  const bool directed = length || names;
  lx_shared_spin_lock(&boundary_lock);
  if (stopping || !radio.enabled) { lx_shared_spin_unlock(&boundary_lock); return -ENETDOWN; }
  /* A restricted scan can arrive while an unrestricted scan is still queued.
   * Narrow only an unsent wildcard, never a join or a scan already on air. */
  if (scan_waiting && !((count || directed) && !scan_dispatching && ui.operation == NW_CONTROL_SCAN_REQUEST &&
                        !ui.scan_frequency_count && !ui.ssid_length && !ui.scan_names.count &&
                        status.state < NW_STA_AUTH)) {
    lx_shared_spin_unlock(&boundary_lock);
    return menu && directed ? NW_MENU_BUSY : 0;
  }
  if (menu && (status.state >= NW_STA_AUTH || join_waiting || radio.transition ||
               (ui.operation && !scan_waiting))) {
    const u64 now = lx_boottime_ns() / 1000000ULL;
    if (status.state != NW_STA_UP || join_waiting || ui.operation || radio.transition ||
        now < menu_scan_after || now < scan_coverage.retry_after ||
        (!directed && bss_count && menu_scan_covered(mhz, count, now))) {
      lx_shared_spin_unlock(&boundary_lock);
      return NW_MENU_CACHED;
    }
    /* A wildcard scan under load on 5 GHz can leave TX completions ageing
     * out after returning to the home channel. Prefer the last snapshot
     * during a burst. Never renew its timestamp or extend the hold on TX.
     * A quiet retry can scan immediately, even before the hard deadline. */
    if (wildcard && bss_count && status.freq_mhz >= 5000 && status.freq_mhz < 5925 &&
        (tx_count || now < menu_tx_until)) {
      if (!menu_hold_until) menu_hold_until = now + MENU_TX_MAX_HOLD_MS;
      if (now < menu_hold_until) {
        lx_shared_spin_unlock(&boundary_lock);
        return NW_MENU_CACHED;
      }
    }
    menu_hold_until = 0;
    /* Retain the retry bound for a refused, aborted or empty sweep.
     * Only wildcard probes populate the per-channel timestamps. */
    scan_coverage.retry_after = now + MENU_SCAN_INTERVAL_MS;
  }
  if (!ui.operation || ui.operation == NW_CONTROL_SCAN_REQUEST) {
    memzero_explicit(&ui, sizeof(ui)); ui.operation = NW_CONTROL_SCAN_REQUEST;
    ui.ssid_length = length; if (length) memcpy(ui.ssid, ssid, length);
    if (names) {
      ui.scan_names.count = names->count;
      for (unsigned i = 0; i < names->count; ++i)
        memcpy(ui.scan_names.records[i], names->records[i], 1u + names->records[i][0]);
    }
    ui.scan_frequency_count = count;
    if (count) memcpy(ui.scan_frequencies, mhz, count * sizeof(*mhz));
    if (!scan_waiting) scan_deadline = lx_now_ms() + 12000;
    scan_waiting = true;
  } else if (!scan_ack_pending) scan_ack_pending = SCAN_ACK_DEFERRED;
  lx_shared_spin_unlock(&boundary_lock); return 0;
}
int nw_wifi_scan(const u8 *ssid, size_t length) { return request_scan(ssid, length, NULL, 0, false, NULL); }
int nw_wifi_menu_scan(const u8 *ssid, size_t length) { return request_scan(ssid, length, NULL, 0, true, NULL); }
int nw_wifi_scan_frequencies(const u8 *ssid, size_t length, const u32 *mhz, size_t count) {
  return request_scan(ssid, length, mhz, count, false, NULL);
}
int nw_wifi_menu_scan_frequencies(const u8 *ssid, size_t length, const u32 *mhz, size_t count) {
  return request_scan(ssid, length, mhz, count, true, NULL);
}
int nw_wifi_menu_scan_names(const struct nw_wifi_scan_names *names, const u32 *mhz, size_t count) {
  if (!names) return -EINVAL;
  return request_scan(NULL, 0, mhz, count, true, names);
}
int nw_wifi_scan_pending(void) {
  lx_shared_spin_lock(&boundary_lock);
  const int pending = scan_waiting || scan_ack_pending;
  lx_shared_spin_unlock(&boundary_lock);
  return pending;
}
int nw_wifi_connect(const u8 *ssid, size_t length, const u8 *address, const char *password, size_t password_length) {
  if (!ssid || !length || length > 32 || password_length > 64 ||
      (password && password_length < 8) || (!password && password_length)) return -EINVAL;
  lx_shared_spin_lock(&boundary_lock);
  if (stopping || !radio.enabled) { lx_shared_spin_unlock(&boundary_lock); return -ENETDOWN; }
  if (ui.operation == NW_CONTROL_DISCONNECT_REQUEST) { lx_shared_spin_unlock(&boundary_lock); return -EBUSY; }
  if (scan_waiting) { scan_refresh.active = false; scan_waiting = false; scan_ack_pending = SCAN_ACK_CANCELLED; }
  memzero_explicit(&ui, sizeof(ui)); ui.operation = NW_CONTROL_JOIN_REQUEST;
  memcpy(ui.ssid, ssid, length); ui.ssid_length = length;
  if (address) { ui.has_bssid = 1; memcpy(ui.bssid, address, ETH_ALEN); }
  /* A Settings snapshot may cover just the previous 2.4 GHz channel. For
   * an SSID join on a dual-band radio, only a 5 GHz hit can narrow the scan.
   * Otherwise let the SME discover both bands. A requested BSSID stays exact. */
  bool prefer_5ghz = false;
  for (unsigned i = 0; !address && i < status.channels; i++) {
    if (status.channel_mhz[i] >= 5000 && status.channel_mhz[i] < 5925) {
      prefer_5ghz = true;
      break;
    }
  }
  int best_signal = -200;
  const u64 now = lx_boottime_ns() / 1000000ULL;
  for (unsigned i = 0; i < bss_count; i++) {
    const struct nw_bss_info *bss = &bsses[i];
    if (bss->ssid_len != length || memcmp(bss->ssid, ssid, length) ||
        (prefer_5ghz && (bss->freq_mhz < 5000 || bss->freq_mhz >= 5925)) ||
        bss_age_ms(bss, now) >= JOIN_HINT_MAX_AGE_MS || !hint_channel_valid(bss->freq_mhz) ||
        (address && !ether_addr_equal(address, bss->bssid)) || bss->signal_dbm <= best_signal) continue;
    best_signal = bss->signal_dbm; ui.frequency = bss->freq_mhz;
    ui.hint_until = now + (JOIN_HINT_MAX_AGE_MS - bss_age_ms(bss, now));
  }
  /* Drop only the optional speed-up. Explicit peer constraints, the SSID,
   * security profile and the kernel's channel policy remain authoritative. */
  if (missed_hint.length == length && now < missed_hint.until_ms &&
      !memcmp(missed_hint.ssid, ssid, length))
    ui.frequency = 0;
  memset(&missed_hint, 0, sizeof(missed_hint));
  if (password) { ui.password_length = password_length; memcpy(ui.password, password, password_length); }
  clear_connection(NW_STA_AUTH);
  if (address) memcpy(joining_bssid, address, ETH_ALEN);
  status.ssid_len = length; memcpy(status.ssid, ssid, length); epoch++;
  join_waiting = true; join_deadline = lx_now_ms() + 30000; join_attempts = 0;
  lx_shared_spin_unlock(&boundary_lock); return 0;
}
void nw_wifi_disconnect(void) {
  lx_shared_spin_lock(&boundary_lock); memzero_explicit(&ui, sizeof(ui)); ui.operation = NW_CONTROL_DISCONNECT_REQUEST;
  if (join_waiting && hint_awaiting_auth && status.state == NW_STA_AUTH && status.ssid_len) {
    missed_hint.length = status.ssid_len;
    memcpy(missed_hint.ssid, status.ssid, status.ssid_len);
    missed_hint.until_ms = lx_boottime_ns() / 1000000ULL + JOIN_HINT_MAX_AGE_MS;
  }
  join_waiting = false; join_attempts = 0;
  if (scan_waiting) { scan_refresh.active = false; scan_waiting = false; scan_ack_pending = SCAN_ACK_CANCELLED; }
  clear_connection(radio.enabled ? NW_STA_IDLE : NW_STA_OFF); epoch++; lx_shared_spin_unlock(&boundary_lock);
}
int nw_wifi_disconnect_pending(void) {
  lx_shared_spin_lock(&boundary_lock);
  int pending = ui.operation == NW_CONTROL_DISCONNECT_REQUEST;
  lx_shared_spin_unlock(&boundary_lock);
  return pending;
}
void nw_wifi_power(int enabled) {
  lx_shared_spin_lock(&boundary_lock);
  if (!enabled) scan_refresh.active = false;
  /* macOS rewrites the power state on every settings change and after every
   * link event, so the same value arrives repeatedly. Only a real transition
   * may drop the pending request, the join deadline and the live connection;
   * otherwise a repeated "on" aborts an association that is already running. */
  const bool changed = radio.enabled != !!enabled;
  /* Repeated writes are common at link-up. Preserve the first vote and
   * retries after a failed enable, but never mask SET_PORT for a no-op. */
  if (!changed && (radio.pending || radio.applied)) {
    lx_shared_spin_unlock(&boundary_lock);
    return;
  }
  if (changed) {
    radio.transition = true;
    memset(&missed_hint, 0, sizeof(missed_hint));
    memzero_explicit(&ui, sizeof(ui));
    join_waiting = false; join_attempts = 0;
    if (scan_waiting) { scan_waiting = false; scan_ack_pending = SCAN_ACK_CANCELLED; }
    clear_connection(enabled ? NW_STA_IDLE : NW_STA_OFF);
    epoch++;
  }
  radio.pending = true; radio.enabled = !!enabled; radio.revision++;
  lx_shared_spin_unlock(&boundary_lock);
}
int nw_wifi_bss_count(void) {
  lx_shared_spin_lock(&boundary_lock);
  expire_cached_bsses(lx_boottime_ns() / 1000000ULL);
  unsigned count = bss_count;
  lx_shared_spin_unlock(&boundary_lock);
  return count;
}
/* A held association is useful to CURRENT_NETWORK even after a long sleep
 * or an explicit cache clear. It cannot by itself satisfy a scan request.
 * Do not rewind either reader or renew the age of any surviving entry. */
int nw_wifi_bss_cache_fresh(void) {
  lx_shared_spin_lock(&boundary_lock);
  const u64 now = lx_boottime_ns() / 1000000ULL;
  expire_cached_bsses(now);
  int fresh = 0;
  for (unsigned i = 0; i < bss_count; ++i) {
    if (!bss_cleared(&bsses[i]) && bss_age_ms(&bsses[i], now) <= JOIN_HINT_MAX_AGE_MS) {
      fresh = 1;
      break;
    }
  }
  lx_shared_spin_unlock(&boundary_lock);
  return fresh;
}
int nw_wifi_bss_get(int index, struct nw_bss_info *out) {
  if (!out) return -EINVAL; lx_shared_spin_lock(&boundary_lock);
  const u64 now = lx_boottime_ns() / 1000000ULL;
  expire_cached_bsses(now);
  int result = index < 0 || (unsigned)index >= bss_count ? -ENOENT : 0;
  if (!result) {
    *out = bsses[index];
    out->age_ms = bss_age_ms(out, now);
  }
  lx_shared_spin_unlock(&boundary_lock); return result;
}
void nw_wifi_bss_clear(void) {
  /* Only the worker may walk cfg80211. Invalidate the UI snapshot now and
   * apply the same cutoff on each rebuild, without cancelling a radio scan
   * or discarding the supplicant's references and association state. */
  lx_shared_spin_lock(&boundary_lock);
  bss_clear_ms = lx_boottime_ns() / 1000000ULL;
  memset(&scan_coverage, 0, sizeof(scan_coverage));
  bss_clear_valid = true;
  ++page_revision[0]; ++page_revision[1];
  /* Keep each reader's position among the surviving association records.
   * A new request or scan completion rewinds its own walk as usual. */
  expire_cached_bsses(bss_clear_ms);
  lx_shared_spin_unlock(&boundary_lock);
}
void nw_wifi_bss_rewind(int include_beacon) {
  lx_shared_spin_lock(&boundary_lock);
  scan_cursor = 0; ++page_revision[0];
  if (include_beacon) { beacon_cursor = 0; ++page_revision[1]; }
  lx_shared_spin_unlock(&boundary_lock);
}
int nw_wifi_bss_next(int beacon, struct nw_bss_info *out) {
  return nw_wifi_bss_reserve(beacon, out, NULL, NULL);
}
int nw_wifi_bss_reserve(int beacon, struct nw_bss_info *out, uint64_t *ticket, uint32_t *sequence) {
  if (!out) return -EINVAL;
  lx_shared_spin_lock(&boundary_lock);
  const u64 now = lx_boottime_ns() / 1000000ULL;
  expire_cached_bsses(now);
  unsigned *cursor = beacon ? &beacon_cursor : &scan_cursor;
  uint64_t revision = ++page_revision[!!beacon];
  if (sequence) *sequence = status.scan_seq;
  int result = -ENOENT;
  if (*cursor < bss_count) {
    *out = bsses[(*cursor)++];
    out->age_ms = bss_age_ms(out, now);
    result = (int)*cursor;
    if (ticket) *ticket = revision;
  } else {
    *cursor = 0;
  }
  lx_shared_spin_unlock(&boundary_lock);
  return result;
}
void nw_wifi_bss_retry(int beacon, uint64_t ticket) {
  lx_shared_spin_lock(&boundary_lock);
  unsigned *cursor = beacon ? &beacon_cursor : &scan_cursor;
  if (*cursor && page_revision[!!beacon] == ticket) {
    --*cursor;
    ++page_revision[!!beacon];
  }
  lx_shared_spin_unlock(&boundary_lock);
}
int nw_wifi_bss_current(struct nw_bss_info *out) {
  if (!out) return -EINVAL;
  lx_shared_spin_lock(&boundary_lock);
  if (!bsses) { lx_shared_spin_unlock(&boundary_lock); return -ENOENT; }
  const u64 now = lx_boottime_ns() / 1000000ULL;
  expire_cached_bsses(now);
  const struct nw_bss_info *match = NULL;
  const struct nw_bss_info *hidden = NULL;
  bool conflicting_name = false;
  if (status.state >= NW_STA_ASSOC) {
    for (unsigned i = 0; i < bss_count; ++i) {
      const struct nw_bss_info *b = &bsses[i];
      if (!ether_addr_equal(b->bssid, status.bssid) ||
          (status.freq_mhz && status.freq_mhz != b->freq_mhz)) continue;
      /* Prefer the probe response over a hidden beacon. Never carry the
       * capabilities or IEs of another network into the current record. */
      if (status.ssid_len && !b->ssid_len) {
        if (status.freq_mhz && !hidden) hidden = b;
        continue;
      }
      if (status.ssid_len && (status.ssid_len != b->ssid_len ||
          memcmp(status.ssid, b->ssid, status.ssid_len))) {
        conflicting_name = true;
        continue;
      }
      match = b;
      break;
    }
    /* Prefer a fresh named scan. A matching row held across a rejoin can
     * predate the actual association, even at the same address. */
    if (status.state == NW_STA_UP && associated_valid &&
        (!match || bss_age_ms(match, now) > now - associated_seen_ms)) {
      const struct nw_bss_info *saved = &bsses[UI_BSS_MAX];
      if (ether_addr_equal(saved->bssid, status.bssid) && saved->freq_mhz == status.freq_mhz &&
          saved->ssid_len == status.ssid_len && !memcmp(saved->ssid, status.ssid, status.ssid_len))
        match = saved;
    }
    if (!match && !conflicting_name && !hidden_ambiguous) match = hidden;
  }
  if (match) {
    *out = *match;
    if (match == &bsses[UI_BSS_MAX]) {
      u64 age = now - associated_seen_ms;
      out->age_ms = age > 0xffffffffu ? 0xffffffffu : (u32)age;
    } else out->age_ms = bss_age_ms(match, now);
    out->signal_dbm = status.signal_dbm;
    if (!out->ssid_len && status.ssid_len) {
      out->ssid_len = status.ssid_len;
      memcpy(out->ssid, status.ssid, status.ssid_len);
    }
  }
  lx_shared_spin_unlock(&boundary_lock);
  return match ? 0 : -ENOENT;
}
void nw_wifi_status_get(struct nw_wifi_status *out) { lx_shared_spin_lock(&boundary_lock); *out = status; lx_shared_spin_unlock(&boundary_lock); }
void nw_mainline_rate_update(const u8 *bssid, unsigned rate) {
  lx_shared_spin_lock(&boundary_lock);
  if (status.state == NW_STA_UP && ether_addr_equal(status.bssid, bssid)) status.tx_rate_100kbps = rate;
  lx_shared_spin_unlock(&boundary_lock);
}
void nw_mainline_signal_update(const u8 *bssid, int signal) {
  if (signal < -127 || signal >= 0) return;
  struct nw_wifi_status snapshot; bool changed = false;
  lx_shared_spin_lock(&boundary_lock);
  if (status.state == NW_STA_UP && ether_addr_equal(status.bssid, bssid) &&
      (!status.signal_dbm || signal - status.signal_dbm >= 3 || status.signal_dbm - signal >= 3)) {
    status.signal_dbm = signal; snapshot = status; changed = true;
  }
  lx_shared_spin_unlock(&boundary_lock);
  if (changed && nw_events.link_update) nw_events.link_update(&snapshot);
}
static int queue_packet(struct tx_packet *packet) {
  unsigned length = packet->length; packet->next = NULL;
  lx_shared_spin_lock(&boundary_lock);
  if (stopping || status.state != NW_STA_UP || tx_count >= 256 || tx_bytes + length > 512 * 1024) {
    lx_shared_spin_unlock(&boundary_lock); lx_free(packet); return -ENOBUFS;
  }
  packet->epoch = epoch;
  if (!tx_count && status.freq_mhz >= 5000 && status.freq_mhz < 5925)
    menu_tx_until = lx_boottime_ns() / 1000000ULL + MENU_TX_QUIET_MS;
  if (tx_tail) tx_tail->next = packet; else tx_head = packet;
  tx_tail = packet; tx_count++; tx_bytes += length; lx_shared_spin_unlock(&boundary_lock); return 0;
}
int nw_wifi_tx(const u8 *bytes, size_t length) {
  if (!bytes || length < ETH_HLEN || length > 2000) return -EINVAL;
  struct tx_packet *packet = lx_alloc(sizeof(*packet) + length, 1);
  if (!packet) return -ENOMEM;
  packet->length = length; memcpy(packet->bytes, bytes, length); return queue_packet(packet);
}
int nw_wifi_tx_packet(void *context, size_t length, nw_packet_reader reader, void (*release)(void *)) {
  if (!context || !reader || !release || length < ETH_HLEN || length > 2000) return -EINVAL;
  struct tx_packet *packet = lx_alloc(sizeof(*packet), 1);
  if (!packet) return -ENOMEM;
  packet->length = length; packet->context = context; packet->reader = reader; packet->release = release;
  return queue_packet(packet);
}
static void transmit(void) {
  u64 started = lx_now_ns();
  for (unsigned budget = 0; budget < 64; budget++) {
    lx_shared_spin_lock(&boundary_lock); struct tx_packet *item = tx_head;
    bool allowed = !stopping && status.state == NW_STA_UP && item && item->epoch == epoch;
    if (item) { tx_head = item->next; if (!tx_head) tx_tail = NULL; tx_count--; tx_bytes -= item->length; }
    lx_shared_spin_unlock(&boundary_lock); if (!item) return;
    struct net_device *dev = nw_cfg80211_primary();
    if (allowed && dev && netif_running(dev)) {
      unsigned reserve = dev->needed_headroom + 64;
      struct sk_buff *packet = alloc_skb(reserve + item->length + dev->needed_tailroom, GFP_KERNEL);
      if (packet) {
        skb_reserve(packet, reserve); void *destination = skb_put(packet, item->length);
        int error = item->reader ? item->reader(item->context, 0, destination, item->length) : 0;
        if (!item->reader) memcpy(destination, item->bytes, item->length);
        if (error) { kfree_skb(packet); packet = NULL; }
      }
      if (packet) {
        packet->dev = dev; packet->protocol = get_unaligned((__be16 *)(packet->data + 12));
        skb_reset_mac_header(packet); skb_set_network_header(packet, ETH_HLEN); packet->ip_summed = CHECKSUM_NONE;
        dev_queue_xmit(packet);
      }
    }
    if (item->release) item->release(item->context);
    lx_free(item);
    if (lx_now_ns() - started >= 2000000ULL) return;
  }
}
void nw_mainline_run(void) {
  bool timed_out = false, rearmed = false; unsigned attempt = 0;
  lx_shared_spin_lock(&boundary_lock);
  if (join_waiting && lx_now_ms() >= join_deadline) {
    if (status.state == NW_STA_UP) {
      /* The link came up before the deadline was noticed; stop waiting. */
      join_waiting = false; join_attempts = 0;
    } else if (++join_attempts < JOIN_ATTEMPT_MAX) {
      /* A deadline that expires while the SME is still trying is recoverable:
       * re-arm it a bounded number of times instead of tearing the association
       * down and leaving the interface idle until the user selects a network.
       * wpa_supplicant keeps its own retry timer running across these. */
      join_deadline = lx_now_ms() + 30000;
      rearmed = true; attempt = join_attempts;
    } else {
      join_waiting = false; timed_out = true;
      memzero_explicit(&ui, sizeof(ui)); ui.operation = NW_CONTROL_DISCONNECT_REQUEST;
      clear_connection(NW_STA_IDLE); status.result = NW_RES_TIMEOUT; epoch++;
    }
  }
  lx_shared_spin_unlock(&boundary_lock);
  /* Logging is kept outside the lock: lx_log may sleep. */
  if (rearmed) lx_log(6, "wifi: join still pending, attempt %u", attempt);
  if (timed_out && nw_events.connect_done) nw_events.connect_done(NW_RES_TIMEOUT);
  bool power_pending, power_enabled; unsigned power_revision;
  lx_shared_spin_lock(&boundary_lock); power_pending = radio.pending; power_enabled = radio.enabled; power_revision = radio.revision; lx_shared_spin_unlock(&boundary_lock);
  if (power_pending) {
    if (power_enabled) age_parked_bsses();
    int result = nw_cfg80211_set_power(power_enabled);
    if (!result) {
      lx_shared_spin_lock(&boundary_lock);
      bool same_vote = radio.revision == power_revision;
      if (same_vote) {
        radio.pending = radio.transition = false;
        radio.applied = true;
      }
      lx_shared_spin_unlock(&boundary_lock);
      if (same_vote) {
        u8 bytes[64]; struct nw_control_builder b;
        if (!nw_cfg80211_event_begin(&b, bytes, sizeof(bytes), NW_CONTROL_POWER_REQUEST, 0) &&
            !nw_control_put_u32(&b, NW_CONTROL_ATTR_OPERSTATE, power_enabled))
          nw_cfg80211_event_send(&b);
        lx_log(6, "wifi: radio %s applied", power_enabled ? "on" : "off");
      }
    } else {
      nw_wifi_stats.last_err = result;
      /* An unsuccessful enable remains off; a new UI request can retry it. */
      lx_shared_spin_lock(&boundary_lock); if (radio.revision == power_revision) { radio.pending = radio.transition = radio.applied = false; radio.enabled = false; clear_connection(NW_STA_OFF); }
      lx_shared_spin_unlock(&boundary_lock); lx_log(4, "wifi: radio request failed: %d", result);
    }
  }
  struct ui_request pending;
  lx_shared_spin_lock(&boundary_lock);
  const bool scan_timeout = scan_waiting && lx_now_ms() >= scan_deadline;
  if (scan_timeout) {
    scan_refresh.active = false;
    scan_waiting = false; scan_ack_pending = SCAN_ACK_DEFERRED;
    if (ui.operation == NW_CONTROL_SCAN_REQUEST) memzero_explicit(&ui, sizeof(ui));
    if (status.state == NW_STA_SCANNING) status.state = NW_STA_IDLE;
  }
  bool scan_ack = scan_ack_pending != SCAN_ACK_NONE; scan_ack_pending = SCAN_ACK_NONE;
  /* A delayed handoff must not turn a stale optional hint into a pinned
   * scan. Preserve the explicit BSSID and the original JOIN deadline. */
  if (ui.operation == NW_CONTROL_JOIN_REQUEST && ui.frequency &&
      (lx_boottime_ns() / 1000000ULL >= ui.hint_until || !hint_channel_valid(ui.frequency)))
    ui.frequency = 0;
  pending = ui; bool power_changing = radio.pending;
  scan_dispatching = !power_changing && pending.operation == NW_CONTROL_SCAN_REQUEST;
  lx_shared_spin_unlock(&boundary_lock);
  if (scan_ack && nw_events.scan_done) nw_events.scan_done();
  if (power_changing) { memzero_explicit(&pending, sizeof(pending)); nw_mainline_poll(); return; }
  if (pending.operation) {
    u8 bytes[256 + NW_WIFI_SCAN_FREQUENCIES_MAX * 4 + sizeof(pending.scan_names.records)];
    struct nw_control_builder b;
    int result = nw_cfg80211_event_begin(&b, bytes, sizeof(bytes), pending.operation, 0);
    if (!result && pending.operation == NW_CONTROL_JOIN_REQUEST) {
      result = nw_cfg80211_begin_attempt();
      if (!result) {
        result = nw_cfg80211_event_begin(&b, bytes, sizeof(bytes), pending.operation, 0) ||
          nw_control_put(&b, NW_CONTROL_ATTR_SSID, pending.ssid, pending.ssid_length) ||
          nw_control_put(&b, NW_CONTROL_ATTR_PASSWORD, pending.password, pending.password_length) ||
          (pending.frequency && nw_control_put_u32(&b, NW_CONTROL_ATTR_FREQUENCY, pending.frequency)) ||
          (pending.has_bssid && nw_control_put(&b, NW_CONTROL_ATTR_BSSID, pending.bssid, ETH_ALEN));
      }
    } else if (!result && pending.operation == NW_CONTROL_DISCONNECT_REQUEST) {
      result = nw_cfg80211_begin_attempt();
      if (!result) nw_cfg80211_event_begin(&b, bytes, sizeof(bytes), pending.operation, 0);
    } else if (!result && pending.operation == NW_CONTROL_SCAN_REQUEST) {
      if (pending.scan_names.count)
        result = nw_control_put(&b, NW_CONTROL_ATTR_SCAN_SSIDS, pending.scan_names.records,
                                pending.scan_names.count * sizeof(pending.scan_names.records[0]));
      else if (pending.ssid_length)
        result = nw_control_put(&b, NW_CONTROL_ATTR_SSID, pending.ssid, pending.ssid_length);
      if (!result && pending.scan_frequency_count) {
        u8 frequencies[NW_WIFI_SCAN_FREQUENCIES_MAX * 4];
        for (unsigned i = 0; i < pending.scan_frequency_count; ++i)
          put_unaligned_le32(pending.scan_frequencies[i], frequencies + 4 * i);
        result = nw_control_put(&b, NW_CONTROL_ATTR_SCAN_FREQUENCIES, frequencies, pending.scan_frequency_count * 4u);
      }
    }
    if (!result) result = nw_cfg80211_event_send(&b);
    if (!result && pending.operation == NW_CONTROL_JOIN_REQUEST)
      lx_log(6, "wifi: join queued hint_mhz=%u pinned=%u", pending.frequency, pending.has_bssid);
    if (!result || pending.operation == NW_CONTROL_SCAN_REQUEST) {
      lx_shared_spin_lock(&boundary_lock);
      scan_dispatching = false;
      if (!result && !memcmp(&ui, &pending, sizeof(ui))) {
        memzero_explicit(&ui, sizeof(ui));
        if (pending.operation == NW_CONTROL_SCAN_REQUEST && status.state == NW_STA_IDLE) status.state = NW_STA_SCANNING;
        if (pending.operation == NW_CONTROL_JOIN_REQUEST) {
          hint_awaiting_auth = pending.frequency != 0;
          status.state = NW_STA_AUTH; status.result = NW_RES_OK; epoch++;
        }
      }
      lx_shared_spin_unlock(&boundary_lock);
    }
    memzero_explicit(bytes, sizeof(bytes));
  }
  memzero_explicit(&pending, sizeof(pending)); nw_mainline_poll();
}
void nw_mainline_poll(void) {
  /* ndo_start_xmit is a nonblocking softirq entry in Linux. Let data move
   * through firmware/control waits; it never acquires the wiphy mutex. */
  if (nw_mainline_pending() && !stopping) queue_work(system_bh_wq, &transmit_work);
}
void nw_mainline_shutdown(void) {
  lx_shared_spin_lock(&boundary_lock); stopping = true; join_waiting = false; join_attempts = 0; memzero_explicit(&ui, sizeof(ui)); clear_connection(NW_STA_OFF); epoch++;
  memset(&missed_hint, 0, sizeof(missed_hint));
  lx_shared_spin_unlock(&boundary_lock);
  cancel_work_sync(&transmit_work);
  while (nw_mainline_pending()) transmit();
  lx_shared_spin_lock(&boundary_lock); struct nw_bss_info *snapshot = bsses; bsses = NULL; bss_count = 0; lx_shared_spin_unlock(&boundary_lock);
  kfree(snapshot);
}
int nw_mainline_pending(void) { lx_shared_spin_lock(&boundary_lock); bool pending = tx_count != 0; lx_shared_spin_unlock(&boundary_lock); return pending; }
unsigned nw_rx_backlog(void) { return 0; } /* Input is delivered at the NAPI boundary, without another RX queue. */
unsigned nw_rx_dropped(void) { return rx_drops; }
