// SPDX-License-Identifier: BSD-2-Clause-Patent
// Deep system sleep: what Linux does on SM8650 around its deepest cluster state, for the ArmCpu platform sleep.
//   - power key as an interrupt (PMK8550 PON through the SPMI arbiter, INTID 513), so no timer has to poll it;
//   - the shared rails and buses APPS voted for go to 0 while the cluster is off, and back before it runs again
//     (rpmh-rsc.c rpmh_flush: SLEEP TCS 3-4, WAKE TCS 5-6, this board's qcom,tcs-config);
//   - PSCI CPU_SUSPEND with the board's llcc-off state (idle-states/cluster-e3 0x4100c344) instead of WFI.
// Origin of the arrangement: breezeczz/UniXNU-caihong package/PadSleep.cpp and PadRpmhVote.cpp (same SoC).
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>
#include <stdint.h>
#include "ArmCpuSleep.h"
#include "../Tb710fuA750/QcomRpmh.h"

extern "C" volatile struct armcpu_sleep_stats armcpu_sleep_stats;
extern "C" int armcpu_sleep_psci_control(int set, uint32_t value);
extern "C" volatile uint32_t armcpu_sleep_deep[ARMCPU_SLEEP_DEEP_SLOTS];
extern "C" IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                                      uint32_t *readback, uint64_t *router);
extern "C" int tb710fu_aoss_qmp_send(const char *text, uint32_t timeout_ms) __attribute__((weak_import));
extern "C" void tb710fu_a750_sleep(void);
extern "C" void tb710fu_a750_wake(void);
extern "C" const char *tb710fu_a750_sleep_report(void);
extern "C" int tb710fu_smem_words(uint16_t remote, uint16_t item, uint32_t *out, unsigned words) __attribute__((weak_import));

namespace {

constexpr uint32_t kPmicIrq = 32u + 481u;     // sm8650.dtsi spmi@c400000: pdc 1
constexpr uint32_t kFrameTimerIrq = 32u + 6u; // timer@17420000 frame@17421000, virtual timer
constexpr uint32_t kPonKey = 1u << 7;         // PON_GEN3 KPDPWR
constexpr uint32_t kTcs = 0xd00u, kSleepTcs = 3u, kWakeTcs = 5u, kCommands = 16u;

uintptr_t gChannel, gRsc, gFrame, gStats;
bool gReady;
int gVotesMask = -1;   // bit i: entry i of qcom_rpmh_votes goes to 0 while asleep; -1 kDefaultVotes
constexpr uint32_t kMxc = 0x300a0u;
constexpr uint32_t kDefaultVotes[] = {kMxc, 0x50004u, 0x50000u, 0x30000u, 0x30010u}; // mxc, SH0, MC0, cx, mx
uint32_t gWakeAfter;   // seconds, for one sleep; 0 none
uint32_t gLastProgrammed, gKeyErrors, gLastWake;

// Cover sensor as a wake interrupt (live FDT /soc/hall_switch: GPIO 66, high = open; TLMM summary INTID 240).
constexpr uint32_t kTlmmIrq = 32u + 208u, kPins = 210u, kHall = 66u;
constexpr uint32_t kPinCfg = 8u, kPinStatus = 0xcu;
constexpr uint32_t kRisingToApps = 1u | (1u << 1) | (1u << 2) | (1u << 4) | (3u << 5); // pinctrl-msm.c IRQ_TYPE_EDGE_RISING
uintptr_t gTlmm;
uint32_t gPinCfg[kPins];
bool gPinsSaved;

// kern.tb710fu_sleep_parts: what else stops while the cluster is off.
enum : int { kPartAoss = 1, kPartUsb = 2, kPartUfs = 4, kPartDisplay = 8, kPartBootVotes = 16, kPartGpu = 32 };
int gParts;
int gAossRc[2] = {-1, -1};
uintptr_t gGcc, gDispCc, gGpuCc, gMdp;
bool gDisplayStopped;
uint32_t gIntfOn, gClockErrors;

struct Clocks { const uint32_t *offsets; unsigned count; uint32_t stopped; };
// gcc-sm8650.c / dispcc-sm8550.c CBCRs, in the order they stop; they start again in reverse.
constexpr uint32_t kUsbClocks[] = {0x39028u, 0x39024u, 0x39018u, 0x3908cu, 0x39088u};
constexpr uint32_t kUfsClocks[] = {0x77028u, 0x7702cu, 0x770ccu, 0x770b0u, 0x77074u, 0x77068u, 0x77018u, 0x770e4u, 0x77024u};
constexpr uint32_t kPanelClocks[] = {0x8004u, 0x8008u, 0x802cu, 0x8034u, 0x8028u, 0x8030u, 0x8038u, 0x803cu, 0x8024u, 0x8018u, 0x800cu};
constexpr uint32_t kDispAxiClock[] = {0x2700cu};
Clocks gUsb = {kUsbClocks, 5, 0}, gUfs = {kUfsClocks, 9, 0}, gPanel = {kPanelClocks, 11, 0}, gDispAxi = {kDispAxiClock, 1, 0};
// Buses the bootloader voted for and no driver here does (bcm-voter.c keepalive: 1,1 awake, nothing asleep).
// QUP0-2 stay up: the Pogo keyboard is on QUP1 and was mute after a sleep that dropped them.
constexpr uint32_t kBootBuses[] = {0x50030u}; // CN0
constexpr uint32_t kBusKeepalive = (1u << 30) | (1u << 29) | (1u << 14) | 1u;

// Power domains read right before the cluster goes off (GDSCR bit 31 = on, bit 1 = hardware control).
struct Domain { const char *name; uintptr_t *base; uint32_t offset; };
const Domain kDomains[] = {{"pcie0", &gGcc, 0x6b004u}, {"pcie0phy", &gGcc, 0x6c000u}, {"pcie1", &gGcc, 0x8d004u},
    {"pcie1phy", &gGcc, 0x8e000u}, {"usb", &gGcc, 0x39004u}, {"usbphy", &gGcc, 0x50018u}, {"ufs", &gGcc, 0x77004u},
    {"ufsphy", &gGcc, 0x9e000u}, {"mdss", &gDispCc, 0x9000u}, {"gpucx", &gGpuCc, 0x9108u}, {"gpugx", &gGpuCc, 0x905cu}};
constexpr unsigned kDomainCount = sizeof kDomains / sizeof kDomains[0];
uint32_t gDomainState[kDomainCount];

uint32_t rd(uintptr_t at) { return *reinterpret_cast<volatile uint32_t *>(at); }
void wr(uintptr_t at, uint32_t v)
{
    *reinterpret_cast<volatile uint32_t *>(at) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

uintptr_t mapRegisters(uint64_t base, size_t bytes)
{
    IODeviceMemory *memory = IODeviceMemory::withRange(base, bytes);
    IOMemoryMap *map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (memory) memory->release();
    return map ? static_cast<uintptr_t>(map->getVirtualAddress()) : 0; // kept for the life of the kernel
}

// spmi-pmic-arb.c pmic_arb_write_cmd v5/v7: WDATA0, then the command; one byte.
void ponWrite(uint8_t reg, uint8_t value)
{
    wr(gChannel + 0x10u, value);
    wr(gChannel, static_cast<uint32_t>(reg) << 4);
    for (unsigned poll = 0; poll < 100000u; ++poll) {
        const uint32_t status = rd(gChannel + 8u);
        if (!(status & 1u)) continue;
        if (status & 0xeu) ++gKeyErrors;
        return;
    }
    ++gKeyErrors;
}

void keyIrqAck()
{
    wr(gChannel + 0x108u, kPonKey);  // arbiter IRQ clear
    ponWrite(0x14u, kPonKey);        // INT_LATCHED_CLR
}

void keyIrqArm(bool on)
{
    if (!on) {
        ponWrite(0x16u, kPonKey);    // INT_EN_CLR
        wr(gChannel + 0x100u, 0u);
        keyIrqAck();
        return;
    }
    ponWrite(0x11u, kPonKey);        // INT_SET_TYPE edge; the key that started the sleep may still be down
    ponWrite(0x12u, kPonKey);        // rising: a new press
    ponWrite(0x13u, 0u);
    keyIrqAck();
    wr(gChannel + 0x100u, 1u);       // arbiter accumulator enable
    ponWrite(0x15u, kPonKey);        // INT_EN_SET
}

void frameTimer(uint32_t seconds)
{
    if (!seconds) { wr(gFrame + 0x3cu, 2u); return; }
    uint64_t hz = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    uint32_t hi, lo;
    do { hi = rd(gFrame + 0xcu); lo = rd(gFrame + 8u); } while (hi != rd(gFrame + 0xcu));
    const uint64_t at = ((static_cast<uint64_t>(hi) << 32) | lo) + seconds * hz;
    wr(gFrame + 0x30u, static_cast<uint32_t>(at));
    wr(gFrame + 0x34u, static_cast<uint32_t>(at >> 32));
    wr(gFrame + 0x3cu, 1u);
}

void unusedIrq(void *)  // armed only while asleep; one that lands afterwards is just cleared
{
    keyIrqAck();
    frameTimer(0);
}

bool pinReserved(unsigned pin)  // qcom,gpios-reserved: owned by the secure world, reading them faults
{
    return (pin >= 36u && pin <= 39u) || pin == 74u;
}

// After a power-down every interrupt is a full wake, so only an opening cover may raise the summary line.
void pinsForSleep(bool coverClosed)
{
    for (unsigned i = 0; i < kPins; ++i) {
        if (pinReserved(i)) continue;
        const uintptr_t pin = gTlmm + 0x1000u * i;
        gPinCfg[i] = rd(pin + kPinCfg);
        if (gPinCfg[i] & 1u) wr(pin + kPinCfg, gPinCfg[i] & ~1u);
    }
    gPinsSaved = true;
    if (!coverClosed) return;
    wr(gTlmm + 0x1000u * kHall + kPinCfg, kRisingToApps);
    wr(gTlmm + 0x1000u * kHall + kPinStatus, 0u);
}

void pinsBack()
{
    if (!gPinsSaved) return;
    gPinsSaved = false;
    wr(gTlmm + 0x1000u * kHall + kPinCfg, gPinCfg[kHall]);
    wr(gTlmm + 0x1000u * kHall + kPinStatus, 0u);
    for (unsigned i = 0; i < kPins; ++i)
        if (!pinReserved(i) && (gPinCfg[i] & 1u)) wr(gTlmm + 0x1000u * i + kPinCfg, gPinCfg[i]);
}

void clocksStop(uintptr_t base, Clocks &c)
{
    for (unsigned i = 0; i < c.count; ++i) {
        const uint32_t v = rd(base + c.offsets[i]);
        if (!(v & 1u)) continue;
        wr(base + c.offsets[i], v & ~1u);
        c.stopped |= 1u << i;
    }
}

void clocksStart(uintptr_t base, Clocks &c)
{
    for (unsigned i = c.count; i-- > 0;) {
        if (!(c.stopped & (1u << i))) continue;
        const uintptr_t at = base + c.offsets[i];
        wr(at, rd(at) | 1u);
        unsigned us = 0;
        while ((rd(at) & (1u << 31)) && us < 500u) { IODelay(1); ++us; }
        if (us == 500u) ++gClockErrors;
    }
    c.stopped = 0;
}

// The two DSI timing engines, then the clocks. The domain keeps its power, so every register keeps its value.
// The panel is asleep by now (hw.tb710fu_panel_dark bit 1) and starts again from its own sleep-out.
void displayStop()
{
    if (rd(gMdp + 0x34000u) & 1u) return; // INTF_0: an external display is running
    gIntfOn = 0;
    for (unsigned i = 1; i <= 2u; ++i) {
        const uintptr_t intf = gMdp + 0x34000u + 0x1000u * i;
        if (!(rd(intf) & 1u)) continue;
        gIntfOn |= 1u << i;
        wr(intf, 0u);
    }
    for (unsigned i = 1; i <= 2u; ++i)
        for (unsigned us = 0; us < 20000u && (rd(gMdp + 0x34000u + 0x1000u * i + 0x26cu) & 1u); us += 10u) IODelay(10);
    clocksStop(gDispCc, gPanel);
    clocksStop(gGcc, gDispAxi);
    gDisplayStopped = true;
}

void displayStart()
{
    if (!gDisplayStopped) return;
    clocksStart(gGcc, gDispAxi);
    clocksStart(gDispCc, gPanel);
    for (unsigned i = 1; i <= 2u; ++i)
        if (gIntfOn & (1u << i)) wr(gMdp + 0x34000u + 0x1000u * i, 1u);
    wr(gMdp + 0x15110u, gIntfOn);  // CTL_INTF_FLUSH
    wr(gMdp + 0x15018u, 1u << 31); // CTL_FLUSH, as in dsiApplyHfpDfps
    gDisplayStopped = false;
}

// The buses go down only together with mxc; without it the tablet resets.
bool defaultVote(uint32_t address)
{
    bool listed = false, mxc = false;
    for (const uint32_t a : kDefaultVotes) listed |= a == address;
    for (unsigned i = 0; i < QCOM_RPMH_VOTES; ++i) mxc |= qcom_rpmh_votes[i].address == kMxc;
    return listed && mxc;
}

bool voteSelected(unsigned i, uint32_t address)
{
    // The display's own bus and rail only while its clocks are stopped; dropping them under it resets the tablet.
    if ((address == 0x50028u || address == 0x5002cu || address == 0x30080u) && !gDisplayStopped) return false;
    const uint32_t slave = (address >> 16) & 7u; // 3 rails (ARC), 5 buses (BCM); regulators (VRM) stay
    if (gVotesMask < 0) return defaultVote(address);
    return (slave == 3u || slave == 5u) && i < 31u && ((gVotesMask >> i) & 1);
}

void programSleepVotes(bool on)
{
    const QcomRscLayout l = qcom_rsc_layout(rd(gRsc));
    for (unsigned t = kSleepTcs; t < kWakeTcs + 2u; ++t) {
        const uintptr_t base = gRsc + kTcs + t * l.tcs_stride;
        wr(base + l.control, 0u);
        wr(base + l.cmd_enable, 0u);
        wr(base + l.wait_for_cmpl, 0u);
    }
    unsigned n = 0;
    auto put = [&](uint32_t address, uint32_t sleep, uint32_t wake) {
        const uint32_t at = (n % kCommands) * l.cmd_stride;
        const uintptr_t s = gRsc + kTcs + (kSleepTcs + n / kCommands) * l.tcs_stride + at;
        const uintptr_t w = gRsc + kTcs + (kWakeTcs + n / kCommands) * l.tcs_stride + at;
        wr(s + l.cmd_msgid, 8u | (1u << 16));
        wr(s + l.cmd_addr, address);
        wr(s + l.cmd_data, sleep);
        wr(w + l.cmd_msgid, 8u | (1u << 8) | (1u << 16));
        wr(w + l.cmd_addr, address);
        wr(w + l.cmd_data, wake);
        ++n;
    };
    for (unsigned i = 0; on && i < QCOM_RPMH_VOTES && n < 2u * kCommands; ++i) {
        const uint32_t address = __atomic_load_n(&qcom_rpmh_votes[i].address, __ATOMIC_ACQUIRE);
        if (!address || !voteSelected(i, address)) continue;
        const uint32_t wake = qcom_rpmh_votes[i].value;
        // Buses: bcm-voter.c, no bandwidth, commit. The display domain stays powered, so its rail keeps the lowest level.
        put(address, ((address >> 16) & 7u) == 5u ? 1u << 30 : address == 0x30080u ? 1u : 0u, wake);
    }
    for (unsigned i = 0; on && (gParts & kPartBootVotes) && i < sizeof kBootBuses / sizeof kBootBuses[0] && n < 2u * kCommands; ++i)
        put(kBootBuses[i], 1u << 30, kBusKeepalive);
    for (unsigned t = 0; t < 2u; ++t) {
        const unsigned count = n > t * kCommands ? (n - t * kCommands > kCommands ? kCommands : n - t * kCommands) : 0u;
        const uint32_t mask = (1u << count) - 1u;
        wr(gRsc + kTcs + (kWakeTcs + t) * l.tcs_stride + l.wait_for_cmpl, mask);
        wr(gRsc + kTcs + (kWakeTcs + t) * l.tcs_stride + l.cmd_enable, mask);
        wr(gRsc + kTcs + (kSleepTcs + t) * l.tcs_stride + l.cmd_enable, mask);
    }
    if (on) gLastProgrammed = n;
}

int intSysctl(struct sysctl_oid *oid, void *value, int, struct sysctl_req *req)
{
    int v = *static_cast<int *>(value);
    const int err = sysctl_handle_int(oid, &v, 0, req);
    if (err || !req->newptr) return err;
    if (v < (value == &gVotesMask ? -1 : 0)) return EINVAL;
    *static_cast<int *>(value) = v;
    return 0;
}

// Of the board's idle states (live FDT /idle-states) only cluster-e3: it also empties the L3, and the reset vector reads
// cpu_data with the caches off (0x40000004 came back with an old cpu_reset_handler and reset the tablet).
int stateSysctl(struct sysctl_oid *oid, void *, int, struct sysctl_req *req)
{
    int v = armcpu_sleep_psci_control(0, 0);
    const int err = sysctl_handle_int(oid, &v, 0, req);
    if (err || !req->newptr) return err;
    if (v != 0 && v != 0x4100c344) return EINVAL;
    return gReady && armcpu_sleep_psci_control(1, static_cast<uint32_t>(v)) == 0 ? 0 : ENXIO;
}

// The bootloader's own holds on the rails and the DDR; Linux gcc-sm8650.c clears the GDSC sleep votes.
void aossRelease()
{
    if (gAossRc[1] == 0 || !tb710fu_aoss_qmp_send) return;
    gAossRc[0] = tb710fu_aoss_qmp_send("{class: cx_mol, res: cx, val: off}", 1000u);
    gAossRc[1] = tb710fu_aoss_qmp_send("{class: ddr_mol, res: ddr, val: off}", 1000u);
    wr(gGcc + 0x52150u, 0u);
}

int partsSysctl(struct sysctl_oid *oid, void *, int, struct sysctl_req *req)
{
    int v = gParts;
    const int err = sysctl_handle_int(oid, &v, 0, req);
    if (err || !req->newptr) return err;
    if (v < 0 || v > 63) return EINVAL;
    if (v && (!gGcc || !gDispCc || !gGpuCc || !gMdp)) return ENXIO;
    gParts = v; // the AOSS message goes out in tb710fu_deep_will_sleep
    return 0;
}

int statusSysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
    constexpr size_t kBytes = 3072;
    char *text = static_cast<char *>(IOMallocZeroData(kBytes));
    if (!text) return ENOMEM;
    size_t n = 0;
    auto add = [&](const char *format, auto... values) {
        if (n >= kBytes) return;
        if constexpr (sizeof...(values) == 0) n += strlcpy(text + n, format, kBytes - n);
        else n += static_cast<size_t>(snprintf(text + n, kBytes - n, format, values...));
    };
    const auto &st = armcpu_sleep_stats;
    add("deep: ready=%d state=%#x tries=%u off=%u inline=%u errors=%u rc=%d source=%u | entries=%u reason=%u intid=%u ticks=%u spurious=%u wake=%u key_errors=%u votes=%u\n",
        gReady, armcpu_sleep_deep[0], armcpu_sleep_deep[1], armcpu_sleep_deep[2], armcpu_sleep_deep[3], armcpu_sleep_deep[4],
        static_cast<int>(armcpu_sleep_deep[5]), armcpu_sleep_deep[7], st.entries, st.last_reason, st.last_intid, st.ticks,
        st.spurious, gLastWake, gKeyErrors, gLastProgrammed);
    add("parts=%d aoss=%d/%d clock_errors=%u at sleep:", gParts, gAossRc[0], gAossRc[1], gClockErrors);
    for (unsigned i = 0; i < kDomainCount; ++i) add(" %s=%u%s", kDomains[i].name, gDomainState[i] >> 31, gDomainState[i] & 2u ? "h" : "");
    add("\ngpu %s\n", tb710fu_a750_sleep_report());
    if (gStats) {
        // qcom_stats.c rpmh_data: three 32-byte records at 0x48, the DDR table at 0xb8.
        for (unsigned i = 0; i < 3u; ++i) {
            const uintptr_t r = gStats + 0x48u + 32u * i;
            const uint32_t name = rd(r);
            const uint64_t ticks = rd(r + 24u) | (static_cast<uint64_t>(rd(r + 28u)) << 32);
            add("%c%c%c%c: count=%u ms=%llu\n", name & 0x7f ?: 32, (name >> 8) & 0x7f ?: 32, (name >> 16) & 0x7f ?: 32,
                (name >> 24) & 0x7f ?: 32, rd(r + 4u), ticks / 19200u);
        }
        const uint32_t modes = rd(gStats + 0xbcu);
        add("ddr key=%#x:", rd(gStats + 0xb8u));
        for (unsigned i = 0; modes <= 20u && i < modes; ++i) {
            const uintptr_t r = gStats + 0xc0u + 16u * i;
            const uint32_t name = rd(r);
            if (name >> 8) add(" %uMHz=%u", name >> 16, rd(r + 4u));
            else add(" lpm%x=%u", name, rd(r + 4u));
        }
        add("\n");
    }
    static const struct { const char *name; uint16_t remote, item; } kParts[] = {
        {"adsp", 2, 606}, {"adsp_island", 2, 613}, {"cdsp", 5, 607}, {"gpu", 0, 609}, {"display", 0, 610}, {"apss", 0xfffe, 631}};
    for (const auto &p : kParts) {
        uint32_t w[8] = {};
        const int rc = tb710fu_smem_words ? tb710fu_smem_words(p.remote, p.item, w, 8) : -1;
        if (rc) add("%s: rc=%d\n", p.name, rc);
        else add("%s: count=%u ms=%llu in=%llu out=%llu\n", p.name, w[1], (w[6] | (static_cast<uint64_t>(w[7]) << 32)) / 19200u,
                 (w[2] | (static_cast<uint64_t>(w[3]) << 32)) / 19200u, (w[4] | (static_cast<uint64_t>(w[5]) << 32)) / 19200u);
    }
    add("votes mask=%#x:", gVotesMask);
    for (unsigned i = 0; i < QCOM_RPMH_VOTES; ++i)
        if (qcom_rpmh_votes[i].address) add(" %u:%x=%x", i, qcom_rpmh_votes[i].address, qcom_rpmh_votes[i].value);
    add("\n");
    const int err = SYSCTL_OUT(req, text, (n < kBytes ? n : kBytes - 1) + 1);
    IOFreeData(text, kBytes);
    return err;
}

} // namespace

SYSCTL_PROC(_kern, OID_AUTO, tb710fu_sleep_state, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, stateSysctl, "I",
            "TB710FU PSCI state while asleep (0 = shallow WFI)");
SYSCTL_PROC(_kern, OID_AUTO, tb710fu_sleep_votes, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, &gVotesMask, 0, intSysctl, "I",
            "TB710FU votes dropped while asleep (bit = index in tb710fu_sleep_status, -1 = the tested set)");
SYSCTL_PROC(_kern, OID_AUTO, tb710fu_sleep_parts, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, partsSysctl, "I",
            "TB710FU stopped while asleep: 1 AOSS holds, 2 USB clocks, 4 UFS clocks, 8 display, 16 bootloader buses, 32 GPU");
SYSCTL_PROC(_kern, OID_AUTO, tb710fu_sleep_after, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, &gWakeAfter, 0, intSysctl, "I",
            "TB710FU wake the next sleep after this many seconds");
SYSCTL_PROC(_kern, OID_AUTO, tb710fu_sleep_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, statusSysctl, "A",
            "TB710FU sleep counters");

extern "C" const uint32_t tb710fu_deep_wake_irqs[3] = {kPmicIrq, kFrameTimerIrq, kTlmmIrq};

extern "C" void tb710fu_deep_start(int ponApid)
{
    if (gReady || ponApid < 0) return;
    gChannel = mapRegisters(0x0c500000ull + 0x1000ull * static_cast<uint32_t>(ponApid), 0x1000);
    gRsc = mapRegisters(0x17a20000ull, 0x10000);
    gFrame = mapRegisters(0x17421000ull, 0x1000);
    gStats = mapRegisters(0x0c3f0000ull, 0x1000);
    gTlmm = mapRegisters(0x0f100000ull, 0x1000ull * kPins);
    gGcc = mapRegisters(0x00100000ull, 0xb0000);
    gDispCc = mapRegisters(0x0af00000ull, 0x10000);
    gGpuCc = mapRegisters(0x03d90000ull, 0xa000);
    gMdp = mapRegisters(0x0ae01000ull, 0x40000);
    if (!gChannel || !gRsc || !gFrame || !gTlmm) {
        printf("TB710FU sleep: deep sleep not available (channel=%d rsc=%d frame=%d tlmm=%d)\n", gChannel != 0,
               gRsc != 0, gFrame != 0, gTlmm != 0);
        return;
    }
    keyIrqArm(false);
    frameTimer(0);
    uint32_t key = 0, timer = 0;
    const IOReturn k = armcpu_spi_attach(kPmicIrq, false, unusedIrq, nullptr, &key, nullptr);
    const IOReturn t = armcpu_spi_attach(kFrameTimerIrq, false, unusedIrq, nullptr, &timer, nullptr);
    gReady = k == kIOReturnSuccess && t == kIOReturnSuccess && gKeyErrors == 0;
    // The set that slept 16 h at 1.1 W. kern.tb710fu_sleep_state=0 goes back to the shallow sleep.
    if (gReady && gGcc && gDispCc && gGpuCc && gMdp && armcpu_sleep_psci_control(1, 0x4100c344u) == 0)
        gParts = kPartAoss | kPartDisplay | kPartGpu;
    printf("TB710FU sleep: deep sleep ready=%d key=%x/%x timer=%x/%x key_errors=%u\n", gReady, k, key, t, timer, gKeyErrors);
}

// In the blocking sleep notice, where a message to the AOSS can still wait for its answer.
extern "C" void tb710fu_deep_will_sleep(void)
{
    if (gReady && (gParts & kPartAoss)) aossRelease();
}

// The three below run on the boot core alone with interrupts masked.
extern "C" void tb710fu_deep_prepare(bool coverClosed)
{
    if (!gReady) return;
    gLastWake = 0;
    pinsForSleep(coverClosed);
    keyIrqArm(true);
    if (gWakeAfter) frameTimer(gWakeAfter);
    if (armcpu_sleep_psci_control(0, 0) <= 0) return;
    if (gParts & kPartGpu) tb710fu_a750_sleep();
    if (gParts & kPartDisplay) displayStop();
    if (gParts & kPartUsb) clocksStop(gGcc, gUsb);
    if (gParts & kPartUfs) clocksStop(gGcc, gUfs);
    if (gParts)
        for (unsigned i = 0; i < kDomainCount; ++i) gDomainState[i] = rd(*kDomains[i].base + kDomains[i].offset);
    // With an external display running the display engine still reads the DDR: the buses and rails stay up.
    const bool scanning = (gParts & kPartDisplay) && !gDisplayStopped;
    if (!scanning && (gVotesMask || (gParts & kPartBootVotes))) programSleepVotes(true);
}

// 1 power key, 2 timer, 3 cover opened, 0 none of them.
extern "C" int tb710fu_deep_wake_source(uint32_t intid)
{
    if (!gReady) return 0;
    if (intid == kFrameTimerIrq) {
        frameTimer(0);
        gLastWake = 2;
    } else if (intid == kTlmmIrq) {
        const uintptr_t hall = gTlmm + 0x1000u * kHall;
        if (rd(hall + kPinStatus) & 1u) gLastWake = 3;
        wr(hall + kPinStatus, 0u);
    } else if (intid == kPmicIrq && (rd(gChannel + 0x104u) & kPonKey)) {
        gLastWake = 1;
    } else if (intid == kPmicIrq) {
        keyIrqAck();
    }
    return static_cast<int>(gLastWake);
}

extern "C" void tb710fu_deep_restore(void)
{
    if (!gReady) return;
    programSleepVotes(false);
    clocksStart(gGcc, gUfs);
    clocksStart(gGcc, gUsb);
    displayStart();
    tb710fu_a750_wake();
    frameTimer(0);
    keyIrqArm(false);
    pinsBack();
    gWakeAfter = 0;
}
