/* Execute original subsystem/device lifecycle with simulated radio operations. */
#include "lx_pci.h"
#include "lx_plat.h"
#include <net/mac80211.h>
#include "nw_abi.h"
#include "nw_mainline.h"
#include "nw_cfg80211_control.h"
#include "nw_control_endpoint.h"
#include <net/genetlink.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/nw_mainline.c"
#include "cfg80211/nl80211.h"
int backtrace(void **, int);
void backtrace_symbols_fd(void *const *, int, int);
struct nw_wifi_stats nw_wifi_stats;
static u64 ticks, slept_ms;
static u64 boot_ns(void) { return (ticks + slept_ms) * 1000000ULL; }
static unsigned allocations, frees, ready_count, starts, stops, interfaces;
static unsigned preemption_depth, scan_completions;
static void disable_preemption(void) { preemption_depth++; }
static void enable_preemption(void) { assert(preemption_depth); preemption_depth--; }
static struct ieee80211_hw *expected_hw;
static unsigned reads, releases, receives, wireless_events;
static unsigned power_events;
static uint64_t info_generation;
static u8 first_bss[ETH_ALEN];
static bool fail_allocation, block_info;
static unsigned joins_sent;
static uint64_t join_session;
static uint32_t join_mhz;
static u8 ethernet[1600], last_wireless[8192];
static size_t last_wireless_length;
static struct { void *allocation, *stack[8]; size_t length; int depth; } live[4096];
static void *allocate(size_t length) {
  if (fail_allocation) return NULL;
  void *p = malloc(length); if (!p) return NULL; allocations++;
  for (unsigned i = 0; i < ARRAY_SIZE(live); i++) if (!live[i].allocation) {
    live[i].allocation = p; live[i].length = length; live[i].depth = backtrace(live[i].stack, 8); return p;
  }
  abort();
}
static void release(void *p) {
  if (p) { frees++; for (unsigned i = 0; i < ARRAY_SIZE(live); i++) if (live[i].allocation == p) { live[i].allocation = NULL; break; } }
  free(p);
}
static void *dma_allocate(size_t length, u64 *bus) { void *p = calloc(1, length); *bus = (uintptr_t)p; return p; }
static void dma_release(size_t length, void *p, u64 bus) { (void)length; (void)bus; free(p); }
static u64 now(void) { return ticks; }
static void sleep_ms(unsigned ms) { assert(!preemption_depth); ticks += ms; }
static void poll(void) { nw_mainline_poll(); }
static void halt(void) { abort(); }
static void log_line(int level, const char *text) { if (level <= 4) fprintf(stderr, "%s\n", text); }
static int firmware(const char *name, const u8 **bytes, size_t *length) { (void)name; (void)bytes; (void)length; return -ENOENT; }
static const struct lx_platform platform = { .boottime_ns = boot_ns, .now_ms = now, .sleep_ms = sleep_ms, .poll = poll,
  .halt = halt, .log = log_line, .alloc = allocate, .free = release, .dma_alloc = dma_allocate,
  .dma_free = dma_release, .fw_get = firmware, .preempt_disable = disable_preemption, .preempt_enable = enable_preemption };
void nw_wifi_hw_ready(struct ieee80211_hw *hw) { assert(hw == expected_hw); ready_count++; }
static unsigned named_scans;
static int transport_send(void *context, uint64_t owner, const void *bytes, size_t length) {
  (void)context; (void)owner; struct nw_control_view view; assert(!nw_control_decode(bytes, length, &view));
  if (view.header.kind == NW_CONTROL_REPLY && view.header.operation == NW_CONTROL_INFO)
    info_generation = view.header.generation;
  if (view.header.kind == NW_CONTROL_REPLY && view.header.operation == NW_CONTROL_GET_BSS) {
    size_t size;
    const u8 *address = nw_control_get(&view, NW_CONTROL_ATTR_BSSID, &size);
    assert(view.header.status == NW_CONTROL_OK && address && size == ETH_ALEN);
    memcpy(first_bss, address, size);
  }
  if (view.header.kind == NW_CONTROL_REPLY && view.header.operation == NW_CONTROL_INFO && block_info)
    return NW_CONTROL_SEND_AGAIN;
  if (view.header.operation == NW_CONTROL_SCAN_REQUEST) {
    size_t size;
    const u8 *names = nw_control_get(&view, NW_CONTROL_ATTR_SCAN_SSIDS, &size);
    if (names) {
      assert(size == NW_WIFI_SCAN_NAMES_MAX * 33);
      for (unsigned i = 0; i < NW_WIFI_SCAN_NAMES_MAX; ++i) {
        assert(names[i * 33] == (i ? 1 : 0) && names[i * 33 + 1] == i);
        for (unsigned k = 2; k < 33; ++k) assert(names[i * 33 + k] == 0);
      }
      const u8 *freqs = nw_control_get(&view, NW_CONTROL_ATTR_SCAN_FREQUENCIES, &size);
      assert(freqs && size == NW_WIFI_SCAN_FREQUENCIES_MAX * 4);
      for (unsigned i = 0; i < NW_WIFI_SCAN_FREQUENCIES_MAX; ++i)
        assert(get_unaligned_le32(freqs + i * 4) == 5180 + (i % 4) * 20);
      ++named_scans;
    }
  }
  if (view.header.operation == NW_CONTROL_JOIN_REQUEST) {
    joins_sent++; join_session = owner; join_mhz = 0;
    nw_control_get_u32(&view, NW_CONTROL_ATTR_FREQUENCY, &join_mhz);
  }
  if (view.header.operation == NW_CONTROL_WIRELESS_EVENT) {
    assert(length <= sizeof(last_wireless)); memcpy(last_wireless, bytes, length); last_wireless_length = length; wireless_events++;
  }
  if (view.header.operation == NW_CONTROL_POWER_REQUEST) {
    uint32_t on;
    assert(!nw_control_get_u32(&view, NW_CONTROL_ATTR_OPERSTATE, &on));
    power_events++;
  }
  return NW_CONTROL_SEND_OK;
}
static void wake(void *context) { (void)context; }
static int start(struct ieee80211_hw *hw) { assert(hw == expected_hw); starts++; return 0; }
static void stop(struct ieee80211_hw *hw, bool suspend) { (void)suspend; assert(hw == expected_hw); stops++; }
static int add_interface(struct ieee80211_hw *hw, struct ieee80211_vif *vif) { assert(hw == expected_hw && vif->type == NL80211_IFTYPE_STATION); interfaces++; return 0; }
static void remove_interface(struct ieee80211_hw *hw, struct ieee80211_vif *vif) { (void)hw; (void)vif; assert(interfaces); interfaces--; }
static void tx(struct ieee80211_hw *hw, struct ieee80211_tx_control *control, struct sk_buff *skb) { (void)hw; (void)control; ieee80211_free_txskb(hw, skb); }
static int config(struct ieee80211_hw *hw, int radio_idx, u32 changed) { (void)hw; (void)radio_idx; (void)changed; return 0; }
static void changed(struct ieee80211_hw *hw, struct ieee80211_vif *vif, struct ieee80211_bss_conf *conf, u64 flags) { (void)hw; (void)vif; (void)conf; (void)flags; }
static void filter(struct ieee80211_hw *hw, unsigned changed, unsigned *total, u64 multicast) { (void)hw; (void)changed; (void)multicast; *total = 0; }
static void wake_tx(struct ieee80211_hw *hw, struct ieee80211_txq *txq) { (void)hw; (void)txq; }
static int rts(struct ieee80211_hw *hw, u32 threshold) { (void)hw; (void)threshold; return 0; }
static const struct ieee80211_ops ops = { .start = start, .stop = stop, .add_interface = add_interface,
  .remove_interface = remove_interface, .tx = tx, .config = config, .bss_info_changed = changed, .configure_filter = filter,
  .wake_tx_queue = wake_tx, .set_rts_threshold = rts, .add_chanctx = ieee80211_emulate_add_chanctx,
  .remove_chanctx = ieee80211_emulate_remove_chanctx, .change_chanctx = ieee80211_emulate_change_chanctx };
int lx_init_cfg80211_init(void); int lx_init_ieee80211_init(void);
void lx_exit_cfg80211_exit(void); void lx_exit_ieee80211_exit(void);
static int read_packet(void *context, size_t offset, void *target, size_t length) {
  assert(context == ethernet && offset <= sizeof(ethernet) && length <= sizeof(ethernet) - offset);
  reads++; memcpy(target, ethernet + offset, length); return 0;
}
static void release_packet(void *context) { assert(context == ethernet); releases++; }
static void receive_packet(void *context, size_t length, nw_packet_reader reader) {
  u8 bytes[1600]; assert(length == sizeof(bytes) && !reader(context, 0, bytes, length));
  assert(!memcmp(bytes, ethernet, length));
  assert(!reader(context, 20, bytes, 100) && !memcmp(bytes, ethernet + 20, 100)); receives++;
}
static void authorized_fixture(void) {
  /* Simulate port authorization; the original MAC still has no radio peer. */
  memzero_explicit(&ui, sizeof(ui)); /* This fixture's new request has been consumed. */
  u8 bytes[64]; struct nw_control_builder b; struct nw_control_view view;
  assert(!nw_control_begin(&b, bytes, sizeof(bytes), NW_CONTROL_REQUEST, NW_CONTROL_SET_PORT, 1, 1, 1, 0));
  assert(!nw_control_decode(bytes, b.length, &view)); event(NW_CONTROL_SET_PORT, 1, &view);
}
static void repeated_power_events(void) {
  /* The first ON still has to reach the worker, but neither that vote nor
   * a duplicate may hide a port authorization arriving before the worker. */
  assert(radio.enabled && !radio.applied && !radio.pending);
  status.state = NW_STA_KEYS;
  nw_wifi_power(1);
  unsigned revision = radio.revision;
  nw_wifi_power(1);
  assert(radio.pending && !radio.transition && radio.revision == revision);
  authorized_fixture(); assert(status.state == NW_STA_UP);
  nw_mainline_run(); assert(radio.applied && !radio.pending && status.state == NW_STA_UP);
  struct nw_control_view view = {0};
  nw_wifi_power(1);
  assert(!radio.pending && radio.revision == revision);
  event(NW_CONTROL_DISCONNECTED, 0, &view); assert(status.state == NW_STA_IDLE);
  status.state = NW_STA_KEYS;
  nw_wifi_power(1); authorized_fixture(); assert(status.state == NW_STA_UP);
  nw_wifi_power(1); event(NW_CONTROL_SET_OPERSTATE, 0, &view);
  assert(status.state == NW_STA_IDLE && !radio.pending && radio.revision == revision);
}
static void data_boundary(struct net_device *dev) {
  for (unsigned i = 0; i < sizeof(ethernet); i++) ethernet[i] = (u8)i;
  ethernet[0] = 2; ethernet[6] = 2; ethernet[12] = 8; ethernet[13] = 0;
  authorized_fixture();
  assert(!nw_wifi_tx_packet(ethernet, 60, read_packet, release_packet));
  wiphy_lock(dev->ieee80211_ptr->wiphy); nw_mainline_poll(); lx_pump(); wiphy_unlock(dev->ieee80211_ptr->wiphy);
  assert(reads == 1 && releases == 1 && !nw_mainline_pending());
  assert(!nw_wifi_tx_packet(ethernet, 60, read_packet, release_packet));
  nw_wifi_disconnect(); nw_mainline_poll(); lx_pump();
  assert(reads == 1 && releases == 2); /* A previous connection's payload is never copied or sent. */
  assert(nw_wifi_tx_packet(ethernet, 60, read_packet, release_packet) == -ENOBUFS && releases == 2);
  authorized_fixture();
  for (unsigned i = 0; i < 256; i++) assert(!nw_wifi_tx_packet(ethernet, 60, read_packet, release_packet));
  assert(nw_wifi_tx_packet(ethernet, 60, read_packet, release_packet) == -ENOBUFS);
  nw_wifi_disconnect(); nw_mainline_poll(); for (unsigned i = 0; i < 8; i++) lx_pump();
  assert(!nw_mainline_pending() && reads == 1 && releases == 258);
  struct sk_buff *parent = alloc_skb(1632, GFP_KERNEL), *child = alloc_skb(64, GFP_KERNEL); assert(parent && child);
  skb_reserve(parent, 32); memcpy(skb_put(parent, 1600), ethernet, 1600);
  skb_reserve(child, 32); memcpy(skb_put(child, 32), ethernet, 32);
  struct page *page = virt_to_head_page(parent->head); get_page(page);
  skb_add_rx_frag(child, 0, page, (int)(parent->data + 32 - parent->head), 1568, 1568); kfree_skb(parent);
  struct nw_wifi_events events = { .rx_packet = receive_packet }; nw_wifi_set_events(&events);
  child->protocol = eth_type_trans(child, dev);
  struct nw_buffer_stats before, after; nw_wifi_buffer_stats_get(&before);
  assert(!dev->input(dev, child) && receives == 1); nw_wifi_buffer_stats_get(&after);
  assert(before.dma_allocations == after.dma_allocations && after.live_dma + 2 == before.live_dma);
}
static int copy_message(void *source, void *target, size_t length) { memcpy(target, source, length); return 0; }
static void scan_completed(void) { scan_completions++; }
static unsigned join_completions, signal_updates;
static int join_result;
static void joined(int result) { join_completions++; join_result = result; }
static void signal_changed(const struct nw_wifi_status *copy) { assert(copy->state == NW_STA_UP && copy->signal_dbm < 0); signal_updates++; }
static void join_completion_and_signal(void) {
  const struct nw_wifi_events callbacks = {.connect_done = joined, .link_update = signal_changed}; nw_wifi_set_events(&callbacks);
  const u8 name[] = "timeout", address[] = {2,3,4,5,6,7}, other[] = {2,3,4,5,6,8};
  assert(!nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0));
  ticks += 29999; nw_mainline_run(); assert(join_waiting && !join_completions);
  /* A deadline that expires while the SME is still working is re-armed a bounded
   * number of times; only the last one is reported as a timeout. */
  ticks++; nw_mainline_run(); assert(join_waiting && !join_completions);
  ticks += 30000; nw_mainline_run(); assert(join_waiting && !join_completions);
  ticks += 30000; nw_mainline_run(); assert(!join_waiting && join_completions == 1 && join_result == NW_RES_TIMEOUT && status.state == NW_STA_IDLE);
  nw_mainline_run(); assert(join_completions == 1);
  /* No control owner exists in the timeout fixture. The timeout's teardown
   * must not be overwritten by an immediate reconnect. */
  assert(nw_wifi_disconnect_pending());
  assert(nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0) == -EBUSY);
  nw_wifi_power(0); nw_mainline_run(); nw_wifi_power(1); nw_mainline_run();
  assert(!nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0)); nw_wifi_disconnect();
  ticks += 30001; nw_mainline_run(); assert(!join_waiting && join_completions == 1);
  memzero_explicit(&ui, sizeof(ui)); status.state = NW_STA_AUTH;
  u8 bytes[256]; struct nw_control_builder builder; struct nw_control_view view;
  assert(!nw_control_begin(&builder, bytes, sizeof(bytes), NW_CONTROL_EVENT, NW_CONTROL_ASSOC_RESULT, 0, 1, 1, 0));
  assert(!nw_control_put_u32(&builder, NW_CONTROL_ATTR_STATUS_CODE, 0));
  assert(!nw_control_put(&builder, NW_CONTROL_ATTR_BSSID, address, sizeof(address)));
  assert(!nw_control_put_u32(&builder, NW_CONTROL_ATTR_FREQUENCY, 5180));
  assert(!nw_control_put_u32(&builder, NW_CONTROL_ATTR_SIGNAL, (u32)-46));
  assert(!nw_control_decode(bytes, builder.length, &view)); event(NW_CONTROL_ASSOC_RESULT, 0, &view);
  assert(status.state == NW_STA_KEYS && status.signal_dbm == -46 && !bss_count);
  authorized_fixture(); assert(join_completions == 2);
  nw_mainline_signal_update(address, -40); assert(signal_updates == 1 && status.signal_dbm == -40);
  nw_mainline_signal_update(address, -41); nw_mainline_signal_update(other, -60);
  nw_mainline_signal_update(address, 0); nw_mainline_signal_update(address, -200);
  assert(signal_updates == 1 && status.signal_dbm == -40);
  ticks += 30001; nw_mainline_run(); assert(join_completions == 2 && status.state == NW_STA_UP);
  nw_wifi_disconnect(); nw_mainline_run();
}
static void join_channel_hint(void) {
  const u8 name[] = "hint", first[] = {2,3,4,5,6,7}, second[] = {2,3,4,5,6,8};
  const struct nw_wifi_status saved = status;
  status.channels = 2; status.channel_mhz[0] = 2412; status.channel_mhz[1] = 5180;
  bss_snapshot_ms = ticks;
  bss_count = 2;
  for (unsigned i = 0; i < bss_count; i++) {
    memset(&bsses[i], 0, sizeof(bsses[i])); bsses[i].ssid_len = sizeof(name) - 1;
    memcpy(bsses[i].ssid, name, sizeof(name) - 1);
  }
  memcpy(bsses[0].bssid, first, ETH_ALEN); bsses[0].signal_dbm = -35; bsses[0].freq_mhz = 2412;
  memcpy(bsses[1].bssid, second, ETH_ALEN); bsses[1].signal_dbm = -72; bsses[1].freq_mhz = 5180;
  /* Both scan orders must prefer a weaker, eligible 5 GHz peer. */
  struct nw_bss_info tmp = bsses[0]; bsses[0] = bsses[1]; bsses[1] = tmp;
  assert(!nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0) && ui.frequency == 5180);
  bsses[1] = bsses[0]; bsses[0] = tmp;
  assert(!nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0) && ui.frequency == 5180);
  u8 bytes[64]; struct nw_control_builder builder; struct nw_control_view view;
  assert(!nw_control_begin(&builder, bytes, sizeof(bytes), NW_CONTROL_REQUEST, NW_CONTROL_SET_PORT, 1, 1, 1, 0));
  assert(!nw_control_decode(bytes, builder.length, &view)); event(NW_CONTROL_SET_PORT, 1, &view);
  assert(status.state == NW_STA_AUTH); /* Old authorization cannot complete a queued new join. */
  assert(!nw_wifi_connect(name, sizeof(name) - 1, first, NULL, 0) && ui.frequency == 2412);
  assert(!nw_wifi_connect((const u8 *)"missing", 7, NULL, NULL, 0) && !ui.frequency);
  status.channels = 1;
  assert(!nw_wifi_connect(name, sizeof(name) - 1, second, NULL, 0) && !ui.frequency);
  assert(!nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0) && ui.frequency == 2412);
  status.channels = 2; bsses[1].age_ms = 8000;
  ticks += 22000;
  struct nw_bss_info aged;
  assert(!nw_wifi_bss_get(1, &aged) && aged.age_ms == 30000);
  /* A low-band-only snapshot must not suppress discovery on legal 5 GHz channels. */
  assert(!nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0) && !ui.frequency && !ui.has_bssid);
  ticks += 8000;
  assert(!nw_wifi_connect(name, sizeof(name) - 1, NULL, NULL, 0) && !ui.frequency);
  assert(!nw_wifi_connect(name, sizeof(name) - 1, second, NULL, 0) && !ui.frequency && ui.has_bssid);
  bsses[0].age_ms = 0xfffffffeu;
  assert(bss_age_ms(&bsses[0], ticks) == 0xffffffffu);
  assert(!nw_wifi_bss_get(0, &aged) && ether_addr_equal(aged.bssid, second));
  assert(nw_wifi_bss_count() == 1); /* Only the pinned join may outlive the cache. */
  status = saved;
  memcpy(status.bssid, first, ETH_ALEN); status.state = NW_STA_UP;
  nw_mainline_rate_update(first, 12010); nw_mainline_rate_update(second, 999);
  struct nw_wifi_status copy; nw_wifi_status_get(&copy); assert(copy.tx_rate_100kbps == 12010);
  nw_wifi_power(1); nw_mainline_run(); nw_wifi_status_get(&copy);
  assert(copy.tx_rate_100kbps == 12010 && copy.state == NW_STA_UP); /* A repeated ON leaves the live link alone. */
  nw_wifi_power(0); nw_wifi_power(1); nw_mainline_run(); nw_wifi_status_get(&copy);
  assert(!copy.tx_rate_100kbps); bss_count = 0;
  authorized_fixture(); event(NW_CONTROL_SET_PORT, 0, &view); nw_wifi_status_get(&copy);
  assert(copy.state == NW_STA_IDLE && !copy.ssid_len && !copy.freq_mhz && !copy.tx_rate_100kbps);
  authorized_fixture(); event(NW_CONTROL_SET_OPERSTATE, 0, &view); nw_wifi_status_get(&copy);
  assert(copy.state == NW_STA_IDLE && !copy.ssid_len);
}
static void power_and_scan_ordering(struct net_device *dev) {
  struct nw_wifi_events callbacks = {.scan_done = scan_completed}; nw_wifi_set_events(&callbacks);
  nw_wifi_power(0); assert(nw_wifi_scan(NULL, 0) == -ENETDOWN);
  authorized_fixture(); assert(radio.transition && status.state == NW_STA_OFF);
  nw_mainline_run();
  assert(!netif_running(dev) && !radio.pending && !radio.enabled);
  nw_wifi_power(1); assert(!nw_wifi_scan(NULL, 0));
  assert(radio.pending && ui.operation == NW_CONTROL_SCAN_REQUEST); /* Scan cannot replace the power vote. */
  const u32 single_channel = 5200;
  u64 deadline = scan_deadline;
  assert(!nw_wifi_scan_frequencies(NULL, 0, &single_channel, 1));
  assert(ui.scan_frequency_count == 1 && ui.scan_frequencies[0] == single_channel);
  assert(!nw_wifi_scan(NULL, 0) && ui.scan_frequency_count == 1 && scan_deadline == deadline);
  assert(nw_wifi_scan_frequencies(NULL, 0, NULL, 1) == -EINVAL);
  assert(nw_wifi_scan_frequencies(NULL, 0, &single_channel, NW_WIFI_SCAN_FREQUENCIES_MAX + 1) == -EINVAL);
  nw_mainline_run(); assert(netif_running(dev) && !radio.pending && radio.enabled);
  assert(scan_waiting && ui.operation == NW_CONTROL_SCAN_REQUEST); /* No user daemon has connected yet. */
  assert(!nw_wifi_scan(NULL, 0)); ticks += 12001; nw_mainline_run();
  assert(!scan_waiting && !ui.operation && scan_completions == 1);
  nw_wifi_disconnect(); assert(!nw_wifi_scan(NULL, 0) && ui.operation == NW_CONTROL_DISCONNECT_REQUEST);
  assert(!nw_wifi_scan_frequencies(NULL, 0, &single_channel, 1) && ui.operation == NW_CONTROL_DISCONNECT_REQUEST);
  nw_mainline_run(); assert(scan_completions == 2); /* Scan cannot replace a queued disconnect either. */
  assert(nw_wifi_disconnect_pending() && status.state == NW_STA_IDLE);
  assert(nw_wifi_connect((const u8 *)"test", 4, NULL, NULL, 0) == -EBUSY);
  nw_wifi_power(1); nw_mainline_run(); assert(nw_wifi_disconnect_pending());
  /* Without a daemon, only a real power transition cancels this request. */
  nw_wifi_power(0); nw_mainline_run(); nw_wifi_power(1); nw_mainline_run();
  assert(!nw_wifi_disconnect_pending());
  struct nw_control_view aborted = {0};
  unsigned before = nw_wifi_stats.scans;
  bss_count = 1; scan_waiting = true; status.state = NW_STA_SCANNING;
  event(NW_CONTROL_SCAN_DONE, NW_CONTROL_DRIVER_FAILED, &aborted);
  assert(nw_wifi_stats.scans == before && bss_count == 1 && !scan_waiting);
  assert(scan_completions == 3 && status.state == NW_STA_IDLE); bss_count = 0;
  u8 refused[128]; struct nw_control_builder report;
  assert(!nw_control_begin(&report, refused, sizeof(refused), NW_CONTROL_REQUEST, NW_CONTROL_REPORT_RESULT, 1, 1, 1, 0));
  assert(!nw_control_put_u32(&report, NW_CONTROL_ATTR_STATUS_CODE, NW_CONTROL_BUSY));
  assert(!nw_control_put_u32(&report, NW_CONTROL_ATTR_REASON, NW_CONTROL_SCAN_REQUEST));
  assert(!nw_control_decode(refused, report.length, &aborted));
  scan_waiting = true; status.state = NW_STA_SCANNING;
  event(NW_CONTROL_REPORT_RESULT, NW_CONTROL_BUSY, &aborted);
  assert(scan_completions == 4 && status.state == NW_STA_IDLE && !scan_waiting);
  assert(nw_wifi_stats.scans == before);
}
static void send_initial_info(uint64_t session) {
  u8 bytes[64]; struct nw_control_builder info;
  assert(!nw_control_begin(&info, bytes, sizeof(bytes), NW_CONTROL_REQUEST, NW_CONTROL_INFO, 1, session, 0, 0));
  assert(!nw_wifi_control_receive(session, info.length, copy_message, bytes)); nw_wifi_control_poll(); lx_pump();
}
static void scanner_handoff(struct net_device *dev, unsigned age) {
  const unsigned sent = joins_sent;
  uint64_t scanner, daemon;
  assert(!nw_wifi_control_attach_scanner(&scanner)); send_initial_info(scanner);
  assert(!nw_wifi_control_join_ready(scanner));
  /* airportd disconnects first. A scan-only session can drain that event. */
  nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_disconnect_pending() && netif_running(dev));
  bss_count = 1; bss_snapshot_ms = ticks; memset(bsses, 0, sizeof(*bsses));
  bsses[0].ssid_len = 4; memcpy(bsses[0].ssid, "boot", 4);
  bsses[0].freq_mhz = 5785; bsses[0].signal_dbm = -41; bsses[0].age_ms = age;
  assert(!nw_wifi_connect((const u8 *)"boot", 4, NULL, NULL, 0) && ui.frequency == 5785);
  const unsigned prior_stops = stops;
  const u64 deadline = join_deadline;
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(ui.operation == NW_CONTROL_JOIN_REQUEST && !hint_awaiting_auth && join_waiting);
  assert(joins_sent == sent && stops == prior_stops);
  ticks += 2500;
  nw_wifi_control_detach(scanner);
  assert(!nw_wifi_control_attach(&daemon));
  block_info = true; send_initial_info(daemon);
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_control_join_ready(daemon) && joins_sent == sent && ui.operation == NW_CONTROL_JOIN_REQUEST);
  block_info = false; nw_wifi_control_writable(daemon); nw_wifi_control_poll(); lx_pump();
  assert(nw_wifi_control_join_ready(daemon) && !nw_wifi_control_join_ready(scanner));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(joins_sent == sent + 1 && join_session == daemon && !ui.operation);
  assert(join_waiting && join_deadline == deadline);
  assert(join_mhz == (age ? 0u : 5785u) && hint_awaiting_auth == !age);
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(joins_sent == sent + 1);
  nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nw_wifi_control_detach(daemon); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_control_join_ready(daemon));
  bss_count = 0;
}
static void cancel_scanner_join(void) {
  uint64_t scanner, daemon;
  const unsigned sent = joins_sent;
  assert(!nw_wifi_control_attach_scanner(&scanner)); send_initial_info(scanner);
  assert(!nw_wifi_connect((const u8 *)"test", 4, NULL, NULL, 0));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(join_waiting && ui.operation == NW_CONTROL_JOIN_REQUEST);
  nw_wifi_disconnect();
  nw_wifi_control_detach(scanner);
  assert(!nw_wifi_control_attach(&daemon)); send_initial_info(daemon);
  for (int i = 0; i < 3; ++i) {
    nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  }
  assert(!join_waiting && !ui.operation && joins_sent == sent);
  nw_wifi_control_detach(daemon); nw_wifi_control_poll(); lx_pump();
}
static void report_ap(u16 id) {
  struct wiphy *wiphy = expected_hw->wiphy;
  u8 address[ETH_ALEN] = {2, 9};
  put_unaligned_be16(id, address + 4);
  static const u8 ies[] = {WLAN_EID_SUPP_RATES, 1, 12};
  struct cfg80211_bss *ap = cfg80211_inform_bss(wiphy, ieee80211_get_channel(wiphy, 5180),
    CFG80211_BSS_FTYPE_PRESP, address, 0, WLAN_CAPABILITY_ESS, 100, ies, sizeof(ies), 0, GFP_KERNEL);
  assert(ap); cfg80211_put_bss(wiphy, ap);
}
static void scan_reader_expiry(void) {
  struct nw_bss_info row;
  bss_count = 5;
  bss_snapshot_ms = lx_boottime_ns() / 1000000ULL;
  memset(bss_held, 0, sizeof(bss_held));
  memset(bsses, 0, bss_count * sizeof(*bsses));
  for (unsigned i = 0; i < bss_count; i++) {
    bsses[i].bssid[0] = 2;
    bsses[i].bssid[5] = (u8)(i + 1);
    bsses[i].age_ms = i == 1 || i == 2 ? 30000 : 0;
  }
  nw_wifi_bss_rewind(1);
  assert(nw_wifi_bss_next(1, &row) == 1 && row.bssid[5] == 1);
  assert(nw_wifi_bss_next(1, &row) == 2 && row.bssid[5] == 2);
  for (int i = 1; i <= 4; ++i)
    assert(nw_wifi_bss_next(0, &row) == i && row.bssid[5] == i);
  ticks++;
  /* Any reader can compact the snapshot, even the indexed diagnostics API. */
  assert(nw_wifi_bss_count() == 3 && !nw_wifi_bss_get(1, &row) && row.bssid[5] == 4);
  assert(nw_wifi_bss_next(0, &row) == 3 && row.bssid[5] == 5);
  assert(nw_wifi_bss_next(1, &row) == 2 && row.bssid[5] == 4);
  assert(nw_wifi_bss_next(0, &row) == -ENOENT);
  assert(nw_wifi_bss_next(0, &row) == 1 && row.bssid[5] == 1);
  nw_wifi_bss_rewind(0);
  assert(nw_wifi_bss_next(1, &row) == 3 && row.bssid[5] == 5);
  assert(nw_wifi_bss_next(1, &row) == -ENOENT);
  assert(nw_wifi_bss_next(0, &row) == 1 && row.bssid[5] == 1);
  assert(nw_wifi_bss_next(1, &row) == 1 && row.bssid[5] == 1);
}
static void scan_reader_clear(void) {
  struct nw_bss_info row;
  const unsigned seq = status.scan_seq;
  bss_snapshot_ms = lx_boottime_ns() / 1000000ULL;
  bss_count = 6;
  memset(bss_held, 0, sizeof(bss_held));
  memset(bsses, 0, bss_count * sizeof(*bsses));
  for (unsigned i = 0; i < bss_count; i++) {
    bsses[i].bssid[0] = 2;
    bsses[i].bssid[5] = (u8)(i < 4 ? 1 : i);
    bsses[i].freq_mhz = i ? 5180 : 2412;
    bsses[i].ssid_len = i == 3 ? 0 : 1;
    bsses[i].ssid[0] = i == 2 ? 'B' : 'A';
  }
  status.state = NW_STA_UP;
  memcpy(status.bssid, bsses[1].bssid, ETH_ALEN);
  status.freq_mhz = 5180;
  status.ssid_len = 1;
  status.ssid[0] = 'A';
  bss_held[4] = true;
  nw_wifi_bss_rewind(1);
  assert(nw_wifi_bss_next(0, &row) == 1 && nw_wifi_bss_next(0, &row) == 2);
  assert(nw_wifi_bss_next(1, &row) == 1);
  nw_wifi_bss_clear();
  assert(nw_wifi_bss_count() == 3 && nw_wifi_stats.bss_seen == 3 && status.scan_seq == seq);
  assert(!nw_wifi_bss_cache_fresh()); /* Cleared rows are held for association only. */
  assert(!nw_wifi_bss_current(&row) && row.freq_mhz == 5180 && row.ssid[0] == 'A');
  assert(nw_wifi_bss_next(0, &row) == 2 && !row.ssid_len);
  assert(nw_wifi_bss_next(1, &row) == 1 && row.ssid[0] == 'A');
  assert(nw_wifi_bss_next(0, &row) == 3 && row.bssid[5] == 4);
  nw_wifi_bss_clear();
  assert(nw_wifi_bss_next(0, &row) == -ENOENT);
  assert(nw_wifi_bss_next(1, &row) == 2 && !row.ssid_len);
  status.state = NW_STA_AUTH;
  memcpy(joining_bssid, status.bssid, ETH_ALEN);
  memset(status.bssid, 0, ETH_ALEN);
  memset(bss_held, 0, sizeof(bss_held));
  assert(nw_wifi_bss_count() == 2);
  status.state = NW_STA_IDLE;
  memset(joining_bssid, 0, ETH_ALEN);
  assert(!nw_wifi_bss_count());
}
static void scan_cache_expiry(struct net_device *dev) {
  struct cfg80211_registered_device *rdev = wiphy_to_rdev(expected_hw->wiphy);
  /* Retire the passive-channel fixture and sync the simulated jiffies. */
  ticks += 30001; (void)lx_now_ms(); scan_snapshot(dev);
  assert(!rdev->bss_entries && !nw_wifi_bss_count());
  for (unsigned i = 0; i < UI_BSS_MAX; ++i) report_ap(i);
  struct cfg80211_internal_bss *held = list_first_entry(&rdev->bss_list, struct cfg80211_internal_bss, list);
  cfg80211_hold_bss(held);
  ticks += 30000; (void)lx_now_ms();
  scan_snapshot(dev);
  assert(nw_wifi_bss_count() == UI_BSS_MAX); /* Exactly 30 s is still valid. */
  assert(nw_wifi_bss_cache_fresh());
  struct nw_bss_info result;
  assert(nw_wifi_bss_next(0, &result) == 1 && nw_wifi_bss_next(1, &result) == 1);
  ticks++; (void)lx_now_ms(); report_ap(500);
  scan_snapshot(dev);
  assert(nw_wifi_bss_next(0, &result) == 1 && nw_wifi_bss_next(1, &result) == 1);
  assert(nw_wifi_bss_count() == 2 && !nw_wifi_bss_get(0, &result));
  assert(ether_addr_equal(result.bssid, held->pub.bssid) && result.age_ms == 30001);
  assert(!nw_wifi_bss_get(1, &result) && get_unaligned_be16(result.bssid + 4) == 500 && !result.age_ms);
  assert(nw_wifi_bss_cache_fresh()); /* The second row was just received. */
  cfg80211_unhold_bss(held);

  /* The daemon can request results before a new UI snapshot is taken. */
  for (unsigned i = 0; i < 256; ++i) report_ap(i);
  ticks += 30001; (void)lx_now_ms(); report_ap(501);
  uint64_t session; assert(!nw_wifi_control_attach(&session));
  struct nw_control_builder query; u8 request[80];
  assert(!nw_control_begin(&query, request, sizeof(request), NW_CONTROL_REQUEST, NW_CONTROL_INFO, 1, session, 0, 0));
  assert(!nw_wifi_control_receive(session, query.length, copy_message, request)); nw_wifi_control_poll(); lx_pump();
  assert(!nw_control_begin(&query, request, sizeof(request), NW_CONTROL_REQUEST, NW_CONTROL_GET_BSS, 2, session, info_generation, 0));
  assert(!nw_control_put_u32(&query, NW_CONTROL_ATTR_BSS_INDEX, 0));
  assert(!nw_wifi_control_receive(session, query.length, copy_message, request)); nw_wifi_control_poll(); lx_pump();
  assert(rdev->bss_entries == 1 && get_unaligned_be16(first_bss + 4) == 501);
  nw_wifi_control_detach(session); nw_wifi_control_poll(); lx_pump();
  scan_snapshot(dev);
  ticks += 20000;
  assert(!nw_wifi_bss_get(0, &result) && result.age_ms == 20000);
  ticks += 10000;
  assert(nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &result) && result.age_ms == 30000);
  ticks++;
  assert(nw_wifi_bss_get(0, &result) == -ENOENT && !nw_wifi_bss_count());
  (void)lx_now_ms();
  report_ap(502); scan_snapshot(dev);
  nw_wifi_power(0); nw_mainline_run();
  slept_ms += 18250;
  nw_wifi_power(1); nw_mainline_run();
  ticks += 1000; (void)lx_now_ms();
  report_ap(503); scan_snapshot(dev);
  assert(nw_wifi_bss_count() == 2 && !nw_wifi_bss_get(0, &result));
  assert(result.age_ms == 19250 && get_unaligned_be16(result.bssid + 4) == 502);
  assert(!nw_wifi_bss_get(1, &result) && !result.age_ms);
  ticks += 10751;
  assert(nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &result));
  assert(get_unaligned_be16(result.bssid + 4) == 503 && result.age_ms == 10751);
  (void)lx_now_ms();
  for (unsigned i = 0; i < UI_BSS_MAX; ++i) report_ap(i);
  scan_snapshot(dev);
  nw_wifi_power(0); nw_mainline_run();
  slept_ms += 180000;
  assert(!nw_wifi_bss_count());
  nw_wifi_power(1); nw_mainline_run();
  ticks++; (void)lx_now_ms(); report_ap(504);
  scan_snapshot(dev);
  assert(rdev->bss_entries == 1 && nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &result));
  assert(get_unaligned_be16(result.bssid + 4) == 504 && !result.age_ms);
  memcpy(status.bssid, result.bssid, ETH_ALEN); status.state = NW_STA_UP;
  ticks += 45000;
  assert(nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &result) && result.age_ms == 45000);
  assert(!nw_wifi_bss_cache_fresh());
  clear_connection(NW_STA_IDLE);
  assert(!nw_wifi_bss_count());

  /* Reproduce a wake with a retained peer and an expired scan list. */
  (void)lx_now_ms(); /* Sync jiffies after the idle interval above. */
  for (unsigned i = 0; i < 80; ++i) report_ap(i);
  scan_snapshot(dev);
  assert(nw_wifi_bss_cache_fresh() && nw_wifi_bss_count() == 80);
  bss_held[0] = bss_held[1] = true;
  ticks += 30001; (void)lx_now_ms();
  assert(!nw_wifi_bss_cache_fresh() && nw_wifi_bss_count() == 2);
  assert(!nw_wifi_bss_get(0, &result) && result.age_ms == 30001);
  nw_wifi_power(0); nw_mainline_run();
  slept_ms += 85000;
  nw_wifi_power(1); nw_mainline_run();
  /* The power transition has released both holds, even before a scan. */
  assert(!nw_wifi_bss_cache_fresh() && !nw_wifi_bss_count());
  ticks++; (void)lx_now_ms();
  for (unsigned i = 0; i < 97; ++i) report_ap(i);
  scan_snapshot(dev);
  assert(nw_wifi_bss_cache_fresh() && nw_wifi_bss_count() == 97);
  puts("scan cache: UI/daemon limits, continuous age across sleep, held, joining and connected APs passed");
}
static void notification_boundary(struct net_device *dev) {
  uint64_t session; assert(!nw_wifi_control_attach(&session));
  u8 bytes[64]; struct nw_control_builder info;
  assert(!nw_control_begin(&info, bytes, sizeof(bytes), NW_CONTROL_REQUEST, NW_CONTROL_INFO, 1, session, 0, 0));
  assert(!nw_wifi_control_receive(session, info.length, copy_message, bytes)); nw_wifi_control_poll(); lx_pump();
  nw_wifi_disconnect(); assert(nw_wifi_disconnect_pending());
  unsigned prior_stops = stops;
  unsigned before = power_events;
  nw_wifi_power(1); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(power_events == before && !nw_wifi_disconnect_pending());
  nw_wifi_power(0); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(power_events == before + 1 && !netif_running(dev));
  before = power_events;
  nw_wifi_power(1); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(power_events == before + 1);
  nw_wifi_power(1); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(power_events == before + 1);
  nw_wifi_power(0); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nw_wifi_power(1); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(power_events == before + 3);
  assert(stops > prior_stops && netif_running(dev) && !nw_wifi_disconnect_pending());
  /* A second airportd JOIN for the same SSID gets an unrestricted first
   * scan after a pre-auth cancellation, even with a fresh 5 GHz candidate. */
  const u8 ap[] = {2,1,2,3,4,8};
  bss_count = 1; bss_snapshot_ms = ticks; memset(bsses, 0, sizeof(*bsses));
  bsses[0].ssid_len = 4; memcpy(bsses[0].ssid, "test", 4); memcpy(bsses[0].bssid, ap, ETH_ALEN);
  bsses[0].freq_mhz = 5180; bsses[0].signal_dbm = -43;
  assert(!nw_wifi_connect((const u8 *)"test", 4, NULL, NULL, 0));
  assert(ui.frequency == 5180);
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!ui.operation && status.state == NW_STA_AUTH && hint_awaiting_auth);
  ticks += 10000; nw_wifi_disconnect(); nw_wifi_disconnect();
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_connect((const u8 *)"test", 4, ap, NULL, 0));
  assert(!ui.frequency && ui.has_bssid && !memcmp(ui.bssid, ap, ETH_ALEN));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_connect((const u8 *)"test", 4, NULL, NULL, 0) && ui.frequency == 5180);
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  struct nw_control_view accepted;
  assert(!nw_control_decode(bytes, info.length, &accepted));
  event(NW_CONTROL_AUTHENTICATE, 0, &accepted);
  assert(!hint_awaiting_auth);
  nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_connect((const u8 *)"test", 4, NULL, NULL, 0) && ui.frequency == 5180);
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump(); bss_count = 0;
  cfg80211_cqm_beacon_loss_notify(dev, GFP_KERNEL); nw_wifi_control_poll(); lx_pump();
  assert(wireless_events == 1);
  struct nw_control_view view; size_t length;
  assert(!nw_control_decode(last_wireless, last_wireless_length, &view));
  const u8 *encoded = nw_control_get(&view, NW_CONTROL_ATTR_FRAME, &length);
  assert(encoded && length >= 20 && get_unaligned_le32(encoded) == length && encoded[16] == NL80211_CMD_NOTIFY_CQM);
  unsigned remaining = length - 20; const u8 *at = encoded + 20; bool found = false;
  while (remaining >= 4) {
    unsigned size = get_unaligned_le16(at), aligned = NLA_ALIGN(size);
    assert(size >= 4 && aligned <= remaining);
    if ((get_unaligned_le16(at + 2) & NLA_TYPE_MASK) == NL80211_ATTR_CQM) {
      assert(size == 8 && get_unaligned_le16(at + 4) == 4 &&
        get_unaligned_le16(at + 6) == NL80211_ATTR_CQM_BEACON_LOSS_EVENT); found = true;
    }
    at += aligned; remaining -= aligned;
  }
  assert(found && !remaining);
  struct sk_buff *old = nlmsg_new(32, GFP_KERNEL); assert(old);
  const struct genl_family family = {.id = 0x13, .version = 1};
  void *header = genlmsg_put(old, 0, 0, &family, 0, NL80211_CMD_NOTIFY_CQM); assert(header); genlmsg_end(old, header);
  nw_wifi_control_detach(session); nw_wifi_control_poll(); lx_pump();
  assert(genlmsg_unicast(NULL, old, 1) == -ESTALE && wireless_events == 1);
}
static void association_record(struct net_device *dev, struct ieee80211_channel *channel) {
  uint64_t session; assert(!nw_wifi_control_attach(&session)); send_initial_info(session);
  struct cfg80211_registered_device *rdev = wiphy_to_rdev(dev->ieee80211_ptr->wiphy);
  struct cfg80211_bss ap = { .channel = channel, .beacon_interval = 100,
      .capability = 0x11, .bssid = {2,1,2,3,4,8}, .signal = -54 };
  const u8 country[] = {7, 6, 'C', 'N', ' ', 36, 4, 20};
  u8 raw[sizeof(struct cfg80211_bss_ies) + 3 + sizeof(country)] __aligned(8) = {0};
  struct cfg80211_bss_ies *ies = (void *)raw;
  ies->len = 3; ies->data[1] = 1; ies->data[2] = 'A'; ap.ies = ies;
  u8 frame[30] = {0}; memcpy(frame + 16, ap.bssid, ETH_ALEN);
  struct cfg80211_rx_assoc_resp_data data = { .buf = frame, .len = sizeof(frame) };
  data.links[0].bss = &ap;
  struct nw_bss_info row;
  nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_connect((const u8 *)"A", 1, ap.bssid, NULL, 0));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!bss_count && status.state == NW_STA_AUTH);
  ap.ts_boottime = lx_boottime_ns() - 7000000ULL;
  nl80211_send_rx_assoc(rdev, dev, &data);
  assert(status.state == NW_STA_KEYS && nw_wifi_bss_current(&row) == -ENOENT);
  authorized_fixture(); nw_wifi_bss_clear(); ticks += 4;
  ies->data[2] = 'X'; ap.capability = 0x21;
  assert(!nw_wifi_bss_current(&row) && row.ssid_len == 1 && row.ssid[0] == 'A');
  assert(row.beacon_int == 100 && row.caps == 0x11 && row.ie_len == 3 && row.ie[2] == 'A');
  assert(row.age_ms == 11 && !nw_wifi_bss_count());
  nw_wifi_disconnect(); assert(nw_wifi_bss_current(&row) == -ENOENT);
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_connect((const u8 *)"A", 1, ap.bssid, NULL, 0));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  frame[26] = 1; nl80211_send_rx_assoc(rdev, dev, &data);
  assert(status.state == NW_STA_IDLE && nw_wifi_bss_current(&row) == -ENOENT);
  /* A successful retry at the same address must replace the old IEs. */
  ies->data[2] = 'A';
  ies->len = 3 + sizeof(country);
  memcpy(ies->data + 3, country, sizeof(country));
  assert(!nw_wifi_connect((const u8 *)"A", 1, ap.bssid, NULL, 0));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  frame[26] = 0; nl80211_send_rx_assoc(rdev, dev, &data);
  assert(!nw_mainline_country_evidence());
  authorized_fixture();
  assert(!nw_wifi_bss_current(&row) && row.bssid[5] == 8 && row.caps == 0x21);
  assert(nw_mainline_country_evidence() == 0x434e);
  ticks += 300000;
  assert(nw_mainline_country_evidence() == 0x434e);
  status.freq_mhz++;
  assert(!nw_mainline_country_evidence());
  status.freq_mhz--;
  nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_mainline_country_evidence());
  /* Same address, different probe name. Never reuse the previous IEs. */
  ies->data[2] = 'X';
  assert(!nw_wifi_connect((const u8 *)"A", 1, ap.bssid, NULL, 0));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nl80211_send_rx_assoc(rdev, dev, &data); authorized_fixture();
  assert(nw_wifi_bss_current(&row) == -ENOENT);
  nw_wifi_power(0); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nw_wifi_power(1); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  ap.bssid[5] = frame[21] = 9; ies->data[2] = 'A';
  assert(!nw_wifi_connect((const u8 *)"A", 1, ap.bssid, NULL, 0));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nl80211_send_rx_assoc(rdev, dev, &data); authorized_fixture();
  assert(!nw_wifi_bss_current(&row) && row.bssid[5] == 9 && row.caps == 0x21);
  nw_wifi_power(0); assert(nw_wifi_bss_current(&row) == -ENOENT);
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nw_wifi_power(1); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(!nw_wifi_bss_count() && nw_wifi_bss_current(&row) == -ENOENT);
  /* A late response cannot revive the record across a shutdown. */
  nw_mainline_shutdown();
  nl80211_send_rx_assoc(rdev, dev, &data);
  assert(!bsses && nw_wifi_bss_current(&row) == -ENOENT);
  nw_wifi_control_detach(session); nw_wifi_control_poll(); lx_pump();
  assert(!nw_mainline_init());
  update_channels(&rdev->wiphy);
  fprintf(stderr, "associated BSS lifetime and UI isolation passed\n");
}
static void standby_scan_boundary(struct net_device *dev) {
  struct cfg80211_registered_device *rdev = wiphy_to_rdev(dev->ieee80211_ptr->wiphy);
  const struct nw_wifi_events prior = nw_events, callbacks = {.scan_done = scan_completed};
  uint64_t session; assert(!nw_wifi_control_attach(&session)); send_initial_info(session);
  nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  nw_wifi_set_events(&callbacks);
  /* Exercise the largest event, including its zero-length wildcard and
   * unused caller padding. The event must own its bytes after admission. */
  struct nw_wifi_scan_names names;
  memset(&names, 0xa5, sizeof(names));
  names.count = NW_WIFI_SCAN_NAMES_MAX;
  for (unsigned i = 0; i < names.count; ++i) {
    names.records[i][0] = i ? 1 : 0;
    names.records[i][1] = i;
  }
  u32 freqs[NW_WIFI_SCAN_FREQUENCIES_MAX];
  for (unsigned i = 0; i < ARRAY_SIZE(freqs); ++i) freqs[i] = 5180 + (i % 4) * 20;
  const unsigned prior_count = scan_completions;
  assert(!nw_wifi_menu_scan_names(&names, freqs, ARRAY_SIZE(freqs)));
  memset(&names, 0, sizeof(names));
  memset(freqs, 0, sizeof(freqs));
  nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
  assert(named_scans == 1 && nw_wifi_scan_pending());
  nl80211_send_scan_start(rdev, dev->ieee80211_ptr);
  struct sk_buff *result = nl80211_build_scan_msg(rdev, dev->ieee80211_ptr, false);
  assert(result); nl80211_send_scan_msg(rdev, result);
  assert(!nw_wifi_scan_pending() && scan_completions == prior_count + 1);
  for (unsigned mode = 0; mode < 6; ++mode) {
    const unsigned before = scan_completions;
    assert(!nw_wifi_menu_scan(NULL, 0) && nw_wifi_scan_pending());
    if (mode != 5) {
      nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
      assert(!ui.operation && scan_waiting);
    }
    /* No old completion arrives in modes 4 (sent) and 5 (queued). */
    struct sk_buff *old = mode < 4 ? nl80211_build_scan_msg(rdev, dev->ieee80211_ptr, mode != 1) : NULL;
    assert(mode >= 4 || old);
    nw_wifi_power(0);
    assert(!scan_waiting && scan_ack_pending);
    /* nw_wifi_step pumps work before nw_mainline_run changes generation. */
    if (mode < 2) nl80211_send_scan_msg(rdev, old);
    nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
    fprintf(stderr, "standby scan case %u: parked completions=%u pending=%d\n",
            mode, scan_completions - before, nw_wifi_scan_pending());
    assert(!netif_running(dev) && !nw_wifi_scan_pending() && !ui.operation);
    assert(scan_completions == before + 1);
    if (mode == 2) nl80211_send_scan_msg(rdev, old);
    nw_wifi_power(1); nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
    assert(netif_running(dev) && !nw_wifi_scan_pending() && scan_completions == before + 1);
    assert(!nw_wifi_menu_scan(NULL, 0));
    nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
    if (mode == 3) nl80211_send_scan_msg(rdev, old);
    assert(nw_wifi_scan_pending() && scan_completions == before + 1);
    nl80211_send_scan_start(rdev, dev->ieee80211_ptr);
    struct sk_buff *fresh = nl80211_build_scan_msg(rdev, dev->ieee80211_ptr, false);
    assert(fresh); nl80211_send_scan_msg(rdev, fresh);
    assert(!nw_wifi_scan_pending() && scan_completions == before + 2);
  }
  nw_wifi_control_detach(session); nw_wifi_control_poll(); lx_pump();
  nw_wifi_set_events(&prior);
  fprintf(stderr, "standby scan: early success/abort, late old generation and first wake scan passed\n");
}
static void scan_replaced_by_request(struct net_device *dev) {
  struct cfg80211_registered_device *rdev = wiphy_to_rdev(dev->ieee80211_ptr->wiphy);
  const struct nw_wifi_events prior = nw_events, callbacks = {.scan_done = scan_completed};
  uint64_t session; assert(!nw_wifi_control_attach(&session)); send_initial_info(session);
  nw_wifi_set_events(&callbacks);
  unsigned mismatches = 0;
  for (unsigned op = 0; op < 2; ++op) {
    for (unsigned mode = 0; mode < 5; ++mode) {
      const unsigned before = scan_completions, joins = joins_sent;
      /* Mode 4 has an independent radio completion and a deferred reply,
       * but no cancelled UI scan. Both still have to be delivered. */
      if (mode != 4) {
        assert(!nw_wifi_menu_scan(NULL, 0));
        nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
        assert(!ui.operation && scan_waiting);
      }
      struct sk_buff *old = mode == 3 ? NULL : nl80211_build_scan_msg(rdev, dev->ieee80211_ptr, mode == 1);
      assert(mode == 3 || old);
      if (op) assert(!nw_wifi_connect((const u8 *)"A", 1, NULL, NULL, 0));
      else nw_wifi_disconnect();
      assert(ui.operation == (op ? NW_CONTROL_JOIN_REQUEST : NW_CONTROL_DISCONNECT_REQUEST));
      if (mode == 4) assert(!nw_wifi_scan(NULL, 0));
      assert(!scan_waiting && scan_ack_pending && nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED);
      if (mode == 0 || mode == 1 || mode == 4) nl80211_send_scan_msg(rdev, old);
      nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
      assert(!ui.operation && !nw_wifi_scan_pending() && joins_sent == joins + op);
      assert(status.state == (op ? NW_STA_AUTH : NW_STA_IDLE));
      const unsigned replies = scan_completions - before;
      fprintf(stderr, "%s scan case %u: completions=%u pending=0\n", op ? "join" : "disconnect", mode, replies);
      if (replies != (mode == 4 ? 2u : 1u)) ++mismatches;
      if (op) { nw_wifi_disconnect(); nw_mainline_run(); nw_wifi_control_poll(); lx_pump(); }
      assert(!nw_wifi_menu_scan(NULL, 0));
      nw_mainline_run(); nw_wifi_control_poll(); lx_pump();
      if (mode == 2) nl80211_send_scan_msg(rdev, old);
      assert(nw_wifi_scan_pending() && scan_completions == before + replies);
      struct sk_buff *fresh = nl80211_build_scan_msg(rdev, dev->ieee80211_ptr, false);
      assert(fresh); nl80211_send_scan_msg(rdev, fresh);
      assert(!nw_wifi_scan_pending() && scan_completions == before + replies + 1);
    }
  }
  nw_wifi_control_detach(session); nw_wifi_control_poll(); lx_pump();
  nw_wifi_set_events(&prior);
  assert(!mismatches);
  fprintf(stderr, "join/disconnect scan cancellation and independent replies passed\n");
}
static void passive_bss_lookup(struct net_device *dev, struct ieee80211_channel *channel) {
  struct wiphy *wiphy = dev->ieee80211_ptr->wiphy;
  const u8 ap[] = {2,1,2,3,4,9};
  const u8 ie[] = "\x00\x16" "passive-5g-network-157";
  assert(sizeof(ie) - 3 == ie[1] && (channel->flags & IEEE80211_CHAN_NO_IR));
  const struct element *ssid = cfg80211_find_elem(WLAN_EID_SSID, ie, sizeof(ie) - 1);
  assert(ssid && ssid->datalen == ie[1]);
  assert(cfg80211_find_elem_match(WLAN_EID_SSID, ie, sizeof(ie) - 1, ie + 2, ie[1], 0) == ssid);
  assert(!cfg80211_find_elem_match(WLAN_EID_SSID, ie, sizeof(ie) - 1, (const u8 *)"x", 1, 0));
  struct cfg80211_bss *reported = cfg80211_inform_bss(wiphy, channel, CFG80211_BSS_FTYPE_PRESP,
    ap, 0, WLAN_CAPABILITY_ESS, 100, ie, sizeof(ie) - 1, -4100, GFP_KERNEL);
  assert(reported);
  scan_snapshot(dev);
  struct nw_bss_info candidate;
  assert(status.listed5 == 1 && status.named5 == 1 && status.listed157 == 1 && status.named157 == 1);
  assert(!status.skipped5 && !status.skip5);
  assert(nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &candidate));
  assert(candidate.freq_mhz == 5785 && !memcmp(candidate.bssid, ap, ETH_ALEN));
  assert(candidate.ssid_len == ie[1] && !memcmp(candidate.ssid, ie + 2, ie[1]));
  struct cfg80211_bss *match = cfg80211_get_bss(wiphy, channel, candidate.bssid, candidate.ssid,
    candidate.ssid_len, IEEE80211_BSS_TYPE_ESS, IEEE80211_PRIVACY_ANY);
  assert(match == reported);
  cfg80211_put_bss(wiphy, match);
  candidate.ssid[candidate.ssid_len - 1] ^= 1;
  assert(!cfg80211_get_bss(wiphy, channel, candidate.bssid, candidate.ssid, candidate.ssid_len,
    IEEE80211_BSS_TYPE_ESS, IEEE80211_PRIVACY_ANY));
  channel->flags |= IEEE80211_CHAN_DISABLED;
  scan_snapshot(dev);
  assert(!status.listed5 && !status.named157 && status.skipped5 == 1 && (status.skip5 & NW_BSS_CHANNEL));
  channel->flags &= ~IEEE80211_CHAN_DISABLED;
  cfg80211_unlink_bss(wiphy, reported);
  cfg80211_put_bss(wiphy, reported);
  scan_snapshot(dev); assert(!nw_wifi_bss_count());
}
static void connected_menu_scan(void) {
  struct nw_control_view done = {0};
  struct nw_wifi_events callbacks = {.scan_done = scan_completed};
  nw_wifi_set_events(&callbacks);
  nw_wifi_power(0); nw_mainline_run(); nw_wifi_power(1); nw_mainline_run();
  status.state = NW_STA_KEYS;
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED && !scan_waiting);
  authorized_fixture();
  assert(status.state == NW_STA_UP);
  const unsigned original_epoch = epoch;
  unsigned before = scan_completions;
  ticks += MENU_SCAN_SETTLE_MS - 1;
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED);
  bss_count = 1; bss_snapshot_ms = ticks;
  status.channels = 2; status.channel_mhz[0] = 2412; status.channel_mhz[1] = 5180;
  scan_coverage.completed[0] = ticks;
  assert(!menu_scan_covered(NULL, 0, ticks));
  scan_coverage.completed[1] = ticks;
  ticks += MENU_SCAN_INTERVAL_MS - 1;
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED && !ui.operation);
  ticks++;
  assert(!nw_wifi_menu_scan(NULL, 0) && scan_waiting && ui.operation == NW_CONTROL_SCAN_REQUEST);
  assert(nw_wifi_scan_pending());
  assert(!nw_wifi_menu_scan(NULL, 0)); /* duplicate request */
  memzero_explicit(&ui, sizeof(ui)); /* consumed by the simulated daemon */
  event(NW_CONTROL_SCAN_DONE, NW_CONTROL_DRIVER_FAILED, &done);
  assert(status.state == NW_STA_UP && bss_count == 1 && scan_completions == before + 1);
  assert(!nw_wifi_scan_pending());
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED);
  ticks += MENU_SCAN_INTERVAL_MS;
  assert(!nw_wifi_menu_scan(NULL, 0));
  ticks += 12001; nw_mainline_run();
  assert(status.state == NW_STA_UP && epoch == original_epoch && !scan_waiting && !ui.operation);
  assert(scan_completions == before + 2);
  /* On a busy 5 GHz link, delay only wildcard menu refreshes. */
  status.freq_mhz = 5785;
  const u64 stamp = bss_snapshot_ms;
  ticks += MENU_SCAN_INTERVAL_MS;
  assert(!nw_wifi_tx(ethernet, 60));
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED && !scan_waiting);
  const u64 deadline = menu_hold_until;
  transmit();
  ticks += MENU_TX_QUIET_MS - 1;
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED && !ui.operation);
  const struct nw_wifi_scan_names mixed = { .count = 2, .records = {{1, 1}, {0}} };
  assert(nw_wifi_menu_scan_names(&mixed, NULL, 0) == NW_MENU_CACHED && !ui.operation);
  assert(menu_hold_until == deadline && bss_snapshot_ms == stamp);
  ticks++;
  assert(!nw_wifi_menu_scan(NULL, 0) && scan_waiting && !menu_hold_until);
  for (unsigned test = 0; test < 5; test++) {
    memzero_explicit(&ui, sizeof(ui));
    event(NW_CONTROL_SCAN_DONE, NW_CONTROL_DRIVER_FAILED, &done);
    ticks += MENU_SCAN_INTERVAL_MS;
    status.freq_mhz = test == 3 ? 2457 : 5785;
    bss_count = test == 4 ? 0 : 1;
    assert(!nw_wifi_tx(ethernet, 60));
    if (!test) {
      assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED);
      ticks += MENU_TX_MAX_HOLD_MS;
    }
    if (test == 1) assert(!nw_wifi_menu_scan((const u8 *)"abc", 3));
    else if (test == 2) assert(!nw_wifi_scan(NULL, 0));
    else assert(!nw_wifi_menu_scan(NULL, 0));
    assert(scan_waiting && ui.operation == NW_CONTROL_SCAN_REQUEST);
    transmit();
  }
  memzero_explicit(&ui, sizeof(ui));
  event(NW_CONTROL_SCAN_DONE, NW_CONTROL_DRIVER_FAILED, &done);
  bss_count = 1;
  ticks += MENU_SCAN_INTERVAL_MS;
  assert(!nw_wifi_tx(ethernet, 60));
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED && menu_hold_until);
  transmit();
  note_attempt(29, 5785, 2, -ENOENT, 3, 0);
  note_attempt(31, 2457, 3, 0, 7, 0);
  assert(status.last5_gen == 29 && status.last5_rc == -ENOENT && status.last5_match == 3);
  nw_wifi_disconnect();
  assert(nw_wifi_menu_scan(NULL, 0) == NW_MENU_CACHED && nw_wifi_disconnect_pending());
  assert(!menu_tx_until && !menu_hold_until);
}
int main(void) {
  lx_plat = &platform; lx_root_init();
  fail_allocation = true; assert(nw_mainline_init() == -ENOMEM); nw_mainline_shutdown();
  fail_allocation = false; assert(!nw_mainline_init());
  const struct nw_control_transport transport = { .send = transport_send, .wake = wake };
  assert(!nw_wifi_control_transport_set(&transport));
  assert(!lx_init_cfg80211_init()); assert(!lx_init_ieee80211_init());
  expected_hw = ieee80211_alloc_hw(16, &ops); assert(expected_hw);
  expected_hw->queues = 4; ieee80211_hw_set(expected_hw, HAS_RATE_CONTROL);
  expected_hw->wiphy->interface_modes = BIT(NL80211_IFTYPE_STATION);
  static struct ieee80211_channel channels[] = {
    { .band = NL80211_BAND_5GHZ, .center_freq = 5180, .hw_value = 36, .max_power = 20 },
    { .band = NL80211_BAND_5GHZ, .center_freq = 5785, .hw_value = 157, .max_power = 20, .flags = IEEE80211_CHAN_NO_IR },
  };
  static struct ieee80211_rate rates[] = {{ .bitrate = 60, .hw_value = 0 }, { .bitrate = 120, .hw_value = 1 }, { .bitrate = 240, .hw_value = 2 }};
  static struct ieee80211_supported_band band = { .band = NL80211_BAND_5GHZ, .channels = channels,
    .n_channels = ARRAY_SIZE(channels), .bitrates = rates, .n_bitrates = ARRAY_SIZE(rates) };
  expected_hw->wiphy->bands[NL80211_BAND_5GHZ] = &band;
  u8 address[] = {2,1,2,3,4,5}; SET_IEEE80211_PERM_ADDR(expected_hw, address);
  assert(!ieee80211_register_hw(expected_hw));
  for (unsigned i = 0; i < 10; i++) { lx_pump(); ticks++; }
  struct net_device *dev = nw_cfg80211_primary(); assert(dev && ready_count == 1 && nw_wifi_stats.stage == 4);
  struct nw_wifi_status state; nw_wifi_status_get(&state); assert(state.channels == 2 && !memcmp(state.mac, address, 6));
  /* Same frequencies, different detection permissions. Reusing an older
   * passive sweep would hide a newly available directed probe. */
  wiphy_lock(expected_hw->wiphy);
  const u32 original_flags = channels[1].flags;
  scan_coverage.completed[1] = scan_coverage.pending = 2;
  update_channels(expected_hw->wiphy);
  assert(scan_coverage.pending == 2 && scan_coverage.completed[1] == 2);
  channels[1].flags ^= IEEE80211_CHAN_NO_IR;
  update_channels(expected_hw->wiphy);
  assert(!scan_coverage.pending && !scan_coverage.completed[1]);
  scan_coverage.pending = 3;
  channels[1].flags ^= IEEE80211_CHAN_RADAR;
  update_channels(expected_hw->wiphy);
  assert(!scan_coverage.pending);
  channels[1].flags = original_flags;
  update_channels(expected_hw->wiphy);
  const unsigned original_domain = published_domain;
  scan_coverage.pending = 1;
  published_domain ^= 1;
  assert(nw_mainline_refresh_channels(expected_hw->wiphy) == original_domain);
  assert(!scan_coverage.pending);
  wiphy_unlock(expected_hw->wiphy);
  rtnl_lock(); assert(!dev_open(dev, NULL)); rtnl_unlock();
  assert(starts == 1 && interfaces == 1);
  assert(!nw_cfg80211_set_power(0)); assert(!netif_running(dev) && !interfaces && stops == 1);
  assert(!nw_cfg80211_set_power(1)); assert(netif_running(dev) && interfaces == 1 && starts == 2);
  repeated_power_events(); data_boundary(dev); power_and_scan_ordering(dev);
  join_channel_hint(); join_completion_and_signal();
  scanner_handoff(dev, 28000); scanner_handoff(dev, 0);
  cancel_scanner_join();
  notification_boundary(dev);
  association_record(dev, &channels[0]);
  standby_scan_boundary(dev);
  scan_replaced_by_request(dev);
  passive_bss_lookup(dev, &channels[1]);
  connected_menu_scan();
  scan_cache_expiry(dev);
  scan_reader_expiry();
  scan_reader_clear();
  /* Clear while a scan is outstanding. A failure cannot republish the
   * old rows, and on success they must not crowd out a new observation. */
  ticks++; (void)lx_now_ms();
  for (unsigned i = 0; i < UI_BSS_MAX; ++i) report_ap(i);
  scan_snapshot(dev);
  assert(nw_wifi_bss_count() == UI_BSS_MAX);
  assert(!nw_wifi_scan(NULL, 0));
  nw_wifi_bss_clear();
  assert(nw_wifi_scan_pending() && !nw_wifi_bss_count());
  struct nw_control_view done = {0};
  unsigned before = scan_completions;
  memzero_explicit(&ui, sizeof(ui));
  event(NW_CONTROL_SCAN_DONE, NW_CONTROL_DRIVER_FAILED, &done);
  assert(!nw_wifi_scan_pending() && scan_completions == before + 1 && !nw_wifi_bss_count());
  assert(!nw_wifi_menu_scan(NULL, 0));
  memzero_explicit(&ui, sizeof(ui));
  ticks++; (void)lx_now_ms(); report_ap(900);
  event(NW_CONTROL_SCAN_DONE, 0, &done);
  struct nw_bss_info row;
  assert(!nw_wifi_scan_pending() && scan_completions == before + 2);
  assert(nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &row));
  assert(get_unaligned_be16(row.bssid + 4) == 900 && !row.age_ms && status.listed5 == 1);
  uint64_t stale_page;
  uint32_t page_seq;
  assert(nw_wifi_bss_reserve(0, &row, &stale_page, &page_seq) == 1 && page_seq == status.scan_seq);
  scan_snapshot(dev);
  assert(nw_wifi_bss_next(0, &row) == 1);
  nw_wifi_bss_retry(0, stale_page);
  assert(nw_wifi_bss_next(0, &row) == -ENOENT); /* same row in a rebuilt snapshot */
  nw_wifi_bss_clear();
  ticks += 1000; (void)lx_now_ms(); report_ap(901);
  scan_snapshot(dev);
  assert(nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &row));
  nw_wifi_power(0); nw_mainline_run();
  slept_ms += 3000;
  nw_wifi_power(1); nw_mainline_run();
  scan_snapshot(dev);
  assert(nw_wifi_bss_count() == 1 && !nw_wifi_bss_get(0, &row));
  assert(get_unaligned_be16(row.bssid + 4) == 901 && row.age_ms == 3000);
  ticks += 27001; (void)lx_now_ms();
  assert(!nw_wifi_bss_count());
  nw_mainline_shutdown(); ieee80211_unregister_hw(expected_hw); ieee80211_free_hw(expected_hw);
  lx_exit_ieee80211_exit(); lx_exit_cfg80211_exit();
  for (unsigned i = 0; i < 10; i++) { lx_pump(); ticks++; }
  rcu_barrier(); nw_wifi_buffer_pool_configure(0);
  for (unsigned i = 0; i < ARRAY_SIZE(live); i++) if (live[i].allocation) {
    fprintf(stderr, "live allocation: %zu bytes\n", live[i].length); backtrace_symbols_fd(live[i].stack, live[i].depth, 2);
  }
  fprintf(stderr, "lifecycle: interfaces=%u stops=%u allocations=%u frees=%u\n", interfaces, stops, allocations, frees);
  assert(!interfaces && stops == starts && allocations == frees && !preemption_depth);
  puts("mainline runtime: original cfg80211/mac80211 lifecycle, radio off/on, retained TX ownership/bounds/epoch, data progress under wiphy lock, nonlinear RX without linearization, original CQM notification encoding, stale-event rejection and complete teardown passed (radio operations simulated)");
  return 0;
}
