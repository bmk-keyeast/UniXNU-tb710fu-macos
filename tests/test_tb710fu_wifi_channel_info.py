"""Host replay of the 26C5035r channel table and scan cache notifications."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "package/Tb710fuWifi"
DRIVER = ROOT / "drivers/Ath12kWifi"


def part(source, first, end):
    start = source.index(first)
    return source[start:source.index(end, start)]


class ChannelInfo(unittest.TestCase):
    def test_channel_info(self):
        board = (BOARD / "Tb710fuWifiApple80211.cpp").read_text()
        net = (BOARD / "Tb710fuWifiNet.cpp").read_text()
        driver = (DRIVER / "src/nw_mainline.c").read_text()
        get = part(board, "int apple80211(bool set,", "  union Out {")
        self.assertIn("type == kChannelsInfo", get)
        self.assertIn("0x3c00", part(net, "enum { kInputSize", "bool administrator"))
        self.run_cpp([
            r"""
#include <cstdlib>
#include <cerrno>
#define _Static_assert static_assert
#define user_addr_t tb_test_user_addr_t
using tb_test_user_addr_t = uint8_t *;
static int copyout(const void *src, user_addr_t dst, size_t n) { memcpy(dst, src, n); return 0; }
static void *IOMallocData(size_t n) { return malloc(n); }
static void IOFreeData(void *p, size_t) { free(p); }
enum { NL80211_BAND_2GHZ, NL80211_BAND_5GHZ, NUM_NL80211_BANDS };
enum { IEEE80211_CHAN_RADAR=1, IEEE80211_CHAN_NO_IR=2, IEEE80211_CHAN_DISABLED=4, IEEE80211_CHAN_NO_20MHZ=8 };
struct ieee80211_channel { int band; unsigned flags, center_freq; };
struct ieee80211_supported_band { int n_channels; ieee80211_channel *channels; };
struct ieee80211_regdomain { char alpha2[2]; };
struct wiphy { ieee80211_regdomain *regd; ieee80211_supported_band *bands[2]; };
#define rcu_dereference(x) (x)
static void rcu_read_lock() {}
static void rcu_read_unlock() {}
static bool boundary_lock;
static void lx_shared_spin_lock(bool *p) { assert(!*p); *p = true; }
static void lx_shared_spin_unlock(bool *p) { assert(*p); *p = false; }
static nw_wifi_status status;
""",
            part(driver, "static struct {\n  u64 pending, completed", "static u64 bss_clear_ms;").replace("u64 ", "uint64_t "),
            part((DRIVER / "src/nw_scan_policy.h").read_text(),
                 "static inline bool nw_scan_channel_usable", "/* WMI takes"),
            part(driver, "static unsigned published_domain;", "static void ready("),
            part(board, "struct apple80211req {", "// The scan request's type field"),
            part(board, "struct channel {", "struct scan_result {"),
            part(board, "void fill_channel(", "void fill_result("),
            part(board, "int copy_out(", "// A get that gives no buffer"),
            part(board, "int answer_channels_info(", "\n}") + "\n}",
            "static void visible_status(nw_wifi_status &st) { st = status; }",
            get, "return EOPNOTSUPP; }",
            "static int get(apple80211req &rq) { return apple80211(false, rq); }",
            part(net, "#define TB_SIOCSA80211", "static int (*volatile gWifiOutput)"),
            r"""
using IOReturn = int;
enum { kIOReturnSuccess, kIOReturnBadArgument, kIOReturnNotPrivileged, kIOReturnVMError,
       kIOReturnNoMemory, kKernelRequest };
constexpr unsigned long SIOCGA80211=TB_SIOCGA80211, SIOCSA80211=TB_SIOCSA80211;
static int if_ioctl(int, unsigned long op, apple80211req *rq) {
    assert(op==SIOCGA80211);
    return get(*rq);
}
struct IOMemoryDescriptor {
    uint8_t *p; unsigned size; bool fail;
    int prepare() { return 0; }
    void complete() {}
    unsigned getLength() { return size; }
    unsigned readBytes(unsigned, void *dst, unsigned n) { memcpy(dst,p,n); return n; }
    unsigned writeBytes(unsigned, const void *src, unsigned n) {
        assert(n<=size);
        if (fail) return 0;
        memcpy(p,src,n); return n;
    }
};
struct IOExternalMethodArguments {
    IOMemoryDescriptor *structureInputDescriptor, *structureOutputDescriptor;
    uint8_t *structureInput, *structureOutput;
    uint32_t structureInputSize, structureOutputSize, structureOutputDescriptorSize;
};
""",
            part(board, "int (*const kernelRequest)", "  gIf = named;"),
            "auto gWifiKernelRequest = kernelRequest;",
            part(net, "enum { kInputSize", "public:"),
            part(net, "IOReturn request(IOExternalMethodArguments", "    IOReturn externalMethod("),
            r"""
static void outer(bool descriptor, unsigned capacity, unsigned length, unsigned expected, bool fail=false) {
    static uint8_t input[kInputSize], output[kDataMax+1];
    memset(input,0,sizeof input);
    memset(output,0xa5,sizeof output);
    uint32_t cmd = TB_SIOCGA80211;
    memcpy(input,&cmd,4);
    apple80211req rq{};
    rq.req_type=207; rq.req_len=length;
    memcpy(input+kRequestAt,&rq,sizeof rq);
    IOMemoryDescriptor in{input,kInputSize,false}, out{output,capacity,fail};
    IOExternalMethodArguments args{};
    if (descriptor) {
        args.structureInputDescriptor=&in; args.structureOutputDescriptor=&out;
        args.structureOutputDescriptorSize=capacity;
    } else {
        args.structureInput=input; args.structureInputSize=kInputSize;
        args.structureOutput=output; args.structureOutputSize=capacity;
    }
    int rc=request(&args);
    if (fail) { assert(rc==kIOReturnVMError && output[0]==0xa5); return; }
    assert(!rc && (descriptor?args.structureOutputDescriptorSize:args.structureOutputSize)==expected);
    assert(output[expected]==0xa5 && output[12]==3 && output[13]==0);
}
int main() {
    static uint8_t data[0x3c00];
    ieee80211_channel ch[66] = {{0,0,2412},{1,4,5200},{1,8,5220},{1,2,5240},{1,1,5260}};
    ieee80211_supported_band band{5,ch};
    wiphy w{nullptr,{&band,nullptr}};
    update_channels(&w);
    assert(!boundary_lock && status.channels == 3);
    assert(published_domain == 0 && !memcmp(status.alpha2, "XX", 2));
    ieee80211_regdomain world{{'0','0'}}, local{{'C','N'}};
    scan_coverage.completed[1] = 10;
    w.regd = &world;
    assert(nw_mainline_refresh_channels(&w) == 0x3030 && !memcmp(status.alpha2, "XX", 2));
    assert(!scan_coverage.completed[1]);
    scan_coverage.completed[1] = 20;
    w.regd = &local;
    assert(nw_mainline_refresh_channels(&w) == 0x434e && !memcmp(status.alpha2, "CN", 2));
    assert(!scan_coverage.completed[1]);
    for (bool desc : {true,false}) {
        outer(desc,0x3c00,0x3c00,0x2720);
        outer(desc,0x2720,0,0x2720);
        outer(desc,0x2720,14,14);
        outer(desc,14,0x2720,14);
    }
    outer(true,0x2720,0x2720,0,true);
    for (unsigned kernel : {0u,1u}) {
        for (unsigned len : {1u,14u,0x2720u,0x3c00u}) {
            apple80211req rq{};
            rq.req_kernel=kernel; rq.req_type=207; rq.req_len=len; rq.req_data=data;
            memset(data,0xa5,sizeof data);
            assert(!get(rq));
            unsigned copied = len < 0x2720u ? len : 0x2720u;
            assert(data[copied] == 0xa5 && (!kernel || rq.req_len == copied));
            if (len >= 14) assert(data[12] == 3 && data[13] == 0);
            if (len < 0x2720u) continue;
            assert(data[0x32e]==1 && data[0x32f]==48 && data[0x330]==52);
            assert(!data[0x64e] && !data[0x64f] && data[0x650]==1);
            assert(!data[0x7de] && data[0x7df]==1 && data[0x7e0]==1);
            uint32_t flags[3]; memcpy(flags, data+0x12d0, sizeof flags);
            assert(flags[0]==0x8a && flags[1]==0x112 && flags[2]==0x112);
            assert(!data[0x331] && !data[0x271f]);
        }
    }
    apple80211req empty{}; empty.req_type=207;
    assert(get(empty)==EINVAL);
    for (auto &c:ch) c={0,0,2412};
    ch[63].flags=IEEE80211_CHAN_RADAR; band.n_channels=66; update_channels(&w);
    assert(status.channels==64 && status.channel_radar==(1ULL<<63));
    band.n_channels=0; update_channels(&w);
    assert(!status.channels && !status.channel_radar && !status.channel_passive);
}
"""])

    def test_cache_update(self):
        board = (BOARD / "Tb710fuWifiApple80211.cpp").read_text()
        self.assertIn("kEvScanCacheUpdated = 15", board)
        driver = (DRIVER / "src/nw_mainline.c").read_text()
        event = part(driver, "static void event(unsigned operation,",
                     "  lx_shared_spin_lock(&boundary_lock);\n  if (radio.transition")
        self.run_cpp([
            r"""
using thread_call_param_t = void *;
using u64 = uint64_t;
using u32 = uint32_t;
using u8 = uint8_t;
#include <cerrno>
static bool gPower=true, gParked, locked, boundary_lock, fail_post, pending;
static uint32_t gParked5GHz, preferredMHz, linkDowns;
static nw_wifi_status linkBefore{};
static int gLock=1, n, events[32], gDriverAvailableScans=3;
static bool radio_parked() { return gParked; }
static void lck_mtx_lock(int) { assert(!locked); locked = true; }
static void lck_mtx_unlock(int) { assert(locked); locked = false; }
static void lx_shared_spin_lock(bool *p) { assert(!*p); *p = true; }
static void lx_shared_spin_unlock(bool *p) { assert(*p); *p = false; }
static void post_driver_available(bool) { assert(false); }
static int post_event(unsigned code, void *payload, size_t length) {
    assert(!locked && !boundary_lock && !payload && !length);
    events[n++] = code;
    return fail_post;
}
int nw_wifi_scan_pending() { return pending; }
void nw_wifi_bss_rewind(int all) { assert(all && !locked && !boundary_lock); }
void nw_wifi_status_get(nw_wifi_status *st) { *st=linkBefore; }
""",
            part(board, "// events\nenum {", "// results of an association"),
            part(board, "enum MenuScanState", "bool gUserJoin;"),
            part(board, "void publish_scan_done(", "// A scan answered"),
            part(board, "bool cancel_scan_locked()", "void on_connect_done("),
            r"""
static bool gJoinPending, gUserJoin, gLinkSuppressed, gIf;
static unsigned gPowerReads, gAssocResult;
enum { kAssocFailed=2, kPower=19 };
static void post_link_down(bool local,int reason) {
    assert(!locked && !local && !reason && linkBefore.state>=NW_STA_AUTH);
    linkDowns++;
}
static void post_association_result() { assert(false); }
static void disconnect_user() { assert(false); }
static void sheng_wifi_wake() { assert(!locked); }
static void log(int, const char *, ...) {}
void nw_wifi_power(int enabled) { assert(locked && enabled==(gPower && !gParked)); }
void nw_wifi_prefer_resume_channel(uint32_t mhz) { assert(locked && gParked); preferredMHz=mhz; }
int nw_wifi_step() { assert(!locked); return 0; }
struct PowerReq { unsigned req_len=24; };
static int copy_in(PowerReq,void *p,size_t len) { memset(p,0,len); return 0; }
static int power_off() {
    PowerReq rq;
    switch(kPower) {
""",
            part(board, "    case kPower: {", "\n    case kScanReq:"),
            "} return -1; }",
            part(board, 'extern "C" void sheng_wifi_system_power(', "\n}") + "\n}",
            part(driver, "static struct {\n  u64 pending, completed", "static u64 bss_clear_ms;"),
            part(driver, "struct ui_request {", "static u64 join_deadline;"),
            r"""
static unsigned long jiffies=10;
static unsigned long time_after(unsigned long a, unsigned long b) { return (long)(b-a)<0; }
static bool stopping, join_waiting;
static unsigned bss_count=1, scan_ack_pending, tx_count;
static u64 bss_snapshot_ms=100;
static u64 lx_boottime_ns() { return bss_snapshot_ms * 1000000ULL; }
static u64 lx_now_ms() { return bss_snapshot_ms; }
#define memzero_explicit(p, n) memset(p, 0, n)
static nw_wifi_status status;
static nw_wifi_events nw_events;
struct nw_control_view { struct { u64 generation; } header; };
struct Channel { unsigned center_freq; } ch1{2412}, ch2{5180};
struct Ssid { unsigned ssid_len; } probe;
struct cfg80211_scan_request {
    unsigned n_ssids, n_channels;
    Ssid *ssids;
    Channel *channels[2];
};
struct Request { cfg80211_scan_request req; } operation{{1, 1, &probe, {&ch1, &ch2}}};
struct cfg80211_registered_device { Request *scan_req; } device{&operation};
struct Wdev { int wiphy; } wdev;
struct net_device { Wdev *ieee80211_ptr; } net{&wdev};
static cfg80211_registered_device *wiphy_to_rdev(int) { return &device; }
static net_device *nw_cfg80211_primary() { return &net; }
enum { NW_CONTROL_SCAN_STARTED=1, NW_CONTROL_SCAN_DONE, SCAN_ACK_CANCELLED,
       NW_CONTROL_SCAN_REQUEST, SCAN_ACK_DEFERRED };
static void lx_log(int,const char *,...) {}
static struct nw_wifi_stats stats;
#define nw_wifi_stats stats
struct Row { unsigned long ts; } row{11};
static bool scan_snapshot(net_device *) {
    bool refreshed=false;
    auto *entry=&row;
    if (bss_count) {
""",
            part(driver, "if (scan_refresh.active && time_after(", "    bss_count++;"),
            "} return refreshed; }",
            part(driver, "static u64 wildcard_channels(", "static bool scan_snapshot("),
            part(driver, "static int request_scan(", "int nw_wifi_scan("),
            # Only the omitted non-scan cases decode value and length.
            event.replace("  uint32_t value; size_t length;", ""), "}",
            r"""
static void check(int count) {
    assert(n==count && !locked && !boundary_lock);
    if (count) assert(events[0]==10);
    if (count==2) assert(events[1]==15);
    n=0;
}
int main() {
    radio.enabled = true;
    nw_events.scan_done=[] { on_scan_done(); };
    nw_events.scan_refreshed=[] { on_scan_done(true); };
    nw_control_view a{{1}}, b{{2}};
    auto begin=[&] { event(NW_CONTROL_SCAN_STARTED,0,&a); };
    auto done=[&] { event(NW_CONTROL_SCAN_DONE,0,&a); };
    begin(); done(); check(2); done(); check(1);
    begin(); event(NW_CONTROL_SCAN_DONE,1,&a); check(1); done(); check(1);
    begin(); event(NW_CONTROL_SCAN_DONE,0,&b); check(1); done(); check(2);
    bss_count=0; begin(); done(); check(1); bss_count=1;
    row.ts=9; begin(); done(); check(1); row.ts=11;
    scan_ack_pending=SCAN_ACK_CANCELLED; begin(); done(); check(0); scan_ack_pending=0;
    done(); check(1);
    gParked=true; begin(); done(); check(1); gParked=false;
    gPower=false; begin(); done(); check(1); gPower=true;
    fail_post=true; begin(); done(); check(1); fail_post=false;
    gScanning=ScanAdmitting;
    begin(); done(); check(0);
    auto early=commit_scan_locked(ScanRadio);
    assert(early==CacheUpdated && gScanning==ScanIdle);
    publish_scan_done(early==CacheUpdated); check(2);
    gScanning=ScanAdmitting; begin(); done(); pending=true;
    assert(commit_scan_locked(ScanRadio)==CacheUpdated && gScanning==ScanRadio);
    publish_scan_done(true); check(2); pending=false;
    on_scan_done(); check(1);
    gScanning=ScanAdmitting; begin(); done();
    assert(!commit_scan_locked(ScanCached) && gScanning==ScanCachedRefresh);
    auto ticket=reinterpret_cast<void *>(++gCacheTicket);
    cached_scan_done(nullptr,nullptr); check(0);
    cached_scan_done(nullptr,ticket); check(2);
    cached_scan_done(nullptr,ticket); check(0);
    gScanning=ScanCached; cached_scan_done(nullptr,ticket); check(1);
    gScanning=ScanCached; begin(); done(); check(0);
    assert(cancel_scan_locked()); publish_scan_done(); check(1);
    cached_scan_done(nullptr,ticket); check(0);
    gDriverAvailableScans=0; gScanning=ScanCachedRefresh;
    sheng_wifi_system_power(false); check(1);
    cached_scan_done(nullptr,ticket); check(0);
    sheng_wifi_system_power(true); assert(!preferredMHz && !gParked);
    linkBefore.state=NW_STA_UP; linkBefore.freq_mhz=5785;
    sheng_wifi_system_power(false); assert(gParked5GHz==5785 && linkDowns==1);
    sheng_wifi_system_power(true); assert(preferredMHz==5785 && !gParked5GHz);
    linkBefore.freq_mhz=2412;
    sheng_wifi_system_power(false); sheng_wifi_system_power(true);
    assert(!preferredMHz && linkDowns==2);
    linkBefore.freq_mhz=5785; linkBefore.state=NW_STA_IDLE;
    sheng_wifi_system_power(false); sheng_wifi_system_power(true);
    assert(!preferredMHz && linkDowns==2);
    linkBefore.state=NW_STA_UP;
    sheng_wifi_system_power(false); assert(gParked5GHz==5785 && linkDowns==3);
    linkBefore={}; gDriverAvailableScans=3; gScanning=ScanCached;
    assert(power_off()==0 && n==2 && events[0]==10 && events[1]==1); n=0;
    assert(gParked && !gParked5GHz && !gPower);
    sheng_wifi_system_power(true); assert(!preferredMHz && !gParked && !gPower);
    cached_scan_done(nullptr,ticket); check(0);
    gPower=true;
    status.state = NW_STA_UP;
    status.channels = 2; status.channel_mhz[0] = 2412; status.channel_mhz[1] = 5180;
    u32 low = 2412, high = 5180;
    auto ask = [&](const u32 *f) { return request_scan(nullptr,0,f,f ? 1 : 0,true,nullptr); };
    auto startScan = [&] { assert(scan_waiting); ui = {}; begin(); };
    assert(!ask(&low)); startScan(); done(); check(2);
    assert(ask(&low) == NW_MENU_CACHED && !menu_scan_covered(nullptr,0,bss_snapshot_ms));
    assert(!ask(&high)); operation.req.channels[0] = &ch2;
    startScan(); done(); check(2);
    assert(ask(nullptr) == NW_MENU_CACHED);
    nw_wifi_scan_names targets{};
    targets.count = NW_WIFI_SCAN_NAMES_MAX + 1;
    assert(request_scan(nullptr,0,nullptr,0,true,&targets) == -EINVAL);
    targets.count = 2; targets.records[1][0] = 33;
    assert(request_scan(nullptr,0,nullptr,0,true,&targets) == -EINVAL);
    targets.records[1][0] = 3; memcpy(targets.records[1]+1,"abc",3);
    assert(!request_scan(nullptr,0,nullptr,0,true,&targets));
    assert(ui.scan_names.count == 2 && !ui.scan_names.records[0][0]);
    assert(!ask(&low) && !ui.scan_frequency_count && ui.scan_names.count == 2);
    assert(!memcmp(ui.scan_names.records[1]+1, "abc", 3));
    auto named = [&] { return request_scan(nullptr,0,nullptr,0,true,&targets); };
    assert(named()==NW_MENU_BUSY);
    startScan(); done(); check(2);
    status.state=NW_STA_IDLE;
    assert(!ask(nullptr)); scan_dispatching=true;
    assert(named()==NW_MENU_BUSY && !ui.scan_names.count);
    scan_dispatching=false;
    assert(!named() && ui.scan_names.count==2);
    status.state=NW_STA_UP;
    startScan(); done(); check(2);
    bss_snapshot_ms += MENU_SCAN_INTERVAL_MS;
    assert(!ask(nullptr)); startScan(); event(NW_CONTROL_SCAN_DONE,1,&a); check(1);
    assert(!menu_scan_covered(&high,1,bss_snapshot_ms) && ask(&high) == NW_MENU_CACHED);
    bss_snapshot_ms += MENU_SCAN_INTERVAL_MS;
    probe.ssid_len = 3;
    assert(!request_scan((const u8 *)"abc",3,&high,1,true,nullptr)); startScan(); done(); check(2);
    assert(!menu_scan_covered(&high,1,bss_snapshot_ms));
    assert(!ask(&low));
    gScanning=ScanCached; begin(); done(); check(0);
    cached_scan_done(nullptr,ticket); check(2);
}
"""])

    def run_cpp(self, parts):
        with tempfile.TemporaryDirectory() as work:
            source = Path(work) / "channel.cpp"
            source.write_text('#include <cassert>\n#include <cstring>\n#include <initializer_list>\n'
                              '#include "nw_abi.h"\n' + "\n".join(parts))
            binary = source.with_suffix(".exe")
            subprocess.run([*shlex.split(os.environ.get("CXX", "c++")),
                            *shlex.split(os.environ.get("CXXFLAGS", "")), "-std=c++17",
                            "-I", str(DRIVER / "include"), str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
