// SPDX-License-Identifier: BSD-2-Clause-Patent
// What this board stops around Tb710fuSleepLpm.cpp's deep sleep (PSCI state, power key, UFS, RPMh votes are there):
//   - the GPU off altogether, and the display's timing engines and clocks;
//   - the cover as the only pin that can raise the TLMM wake interrupt;
//   - the bootloader's and the debug clock's holds at the AOSS, let go.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/libkern.h>
#include <sys/sysctl.h>
#include <stdint.h>

extern "C" int tb710fu_aoss_qmp_send(const char *text, uint32_t timeout_ms) __attribute__((weak_import));
extern "C" void tb710fu_a750_sleep(void);
extern "C" void tb710fu_a750_wake(void);
extern "C" const char *tb710fu_a750_sleep_report(void);
extern "C" bool tb710fu_a750_asleep(void);
extern "C" int tb710fu_smem_words(uint16_t remote, uint16_t item, uint32_t *out, unsigned words) __attribute__((weak_import));
extern "C" int tb710fu_adsp_line(char *out, size_t bytes) __attribute__((weak_import));

namespace {

bool gReady;

// Cover sensor as a wake interrupt (live FDT /soc/hall_switch: GPIO 66, high = open; TLMM summary INTID 240).
constexpr uint32_t kPins = 210u, kHall = 66u;
constexpr uint32_t kPinCfg = 8u, kPinStatus = 0xcu;
constexpr uint32_t kRisingToApps = 1u | (1u << 1) | (1u << 2) | (1u << 4) | (3u << 5); // pinctrl-msm.c IRQ_TYPE_EDGE_RISING
uintptr_t gTlmm;
uint32_t gPinCfg[kPins];
bool gPinsSaved;

// kern.tb710fu_sleep_parts: what else stops while the cluster is off.
enum : int { kPartAoss = 1, kPartDisplay = 8, kPartGpu = 32, kPartSound = 64 };
int gParts;
int gAossRc[4] = {-1, -1, -1, -1};
uintptr_t gGcc, gDispCc, gGpuCc, gMdp;
bool gDisplayStopped;
uint32_t gIntfOn, gClockErrors;

struct Clocks { const uint32_t *offsets; unsigned count; uint32_t stopped; };
// gcc-sm8650.c / dispcc-sm8550.c CBCRs, in the order they stop; they start again in reverse.
constexpr uint32_t kPanelClocks[] = {0x8004u, 0x8008u, 0x802cu, 0x8034u, 0x8028u, 0x8030u, 0x8038u, 0x803cu, 0x8024u, 0x8018u, 0x800cu};
constexpr uint32_t kDispAxiClock[] = {0x2700cu};
Clocks gPanel = {kPanelClocks, 11, 0}, gDispAxi = {kDispAxiClock, 1, 0};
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
    if (gIntfOn) { // otherwise tb710fu_gop_sleep_suspend stopped them and starts them again
        wr(gMdp + 0x15110u, gIntfOn);  // CTL_INTF_FLUSH
        wr(gMdp + 0x15018u, 1u << 31); // CTL_FLUSH, as in dsiApplyHfpDfps
    }
    gDisplayStopped = false;
}

// The bootloader's own holds on the rails and the DDR; Linux gcc-sm8650.c clears the GDSC sleep votes.
void aossRelease()
{
    if (!tb710fu_aoss_qmp_send) return;
    // The bootloader leaves the trace clock half on. Until somebody asks for it once and lets go, the system network
    // never returns from a sleep in which the DDR rested (PolCPP/unixnu-y700-gen3 docs/llm/sleep.md, same SoC).
    if (gAossRc[3] != 0) {
        gAossRc[2] = tb710fu_aoss_qmp_send("{class: clock, res: qdss, val: 1}", 1000u);
        gAossRc[3] = tb710fu_aoss_qmp_send("{class: clock, res: qdss, val: 0}", 1000u);
    }
    if (gAossRc[1] == 0) return;
    gAossRc[0] = tb710fu_aoss_qmp_send("{class: cx_mol, res: cx, val: off}", 1000u);
    gAossRc[1] = tb710fu_aoss_qmp_send("{class: ddr_mol, res: ddr, val: off}", 1000u);
    wr(gGcc + 0x52150u, 0u);
}

int partsSysctl(struct sysctl_oid *oid, void *, int, struct sysctl_req *req)
{
    int v = gParts;
    const int err = sysctl_handle_int(oid, &v, 0, req);
    if (err || !req->newptr) return err;
    if (v < 0 || (v & ~(kPartAoss | kPartDisplay | kPartGpu | kPartSound))) return EINVAL;
    if (v && !gReady) return ENXIO;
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
    add("parts=%d cx_mol=%d ddr_mol=%d qdss=%d/%d clock_errors=%u at sleep:", gParts, gAossRc[0], gAossRc[1], gAossRc[2],
        gAossRc[3], gClockErrors);
    for (unsigned i = 0; i < kDomainCount; ++i) add(" %s=%u%s", kDomains[i].name, gDomainState[i] >> 31, gDomainState[i] & 2u ? "h" : "");
    add("\ngpu %s\n", tb710fu_a750_sleep_report());
    static const struct { const char *name; uint16_t remote, item; } kParts[] = {
        {"adsp", 2, 606}, {"adsp_island", 2, 613}, {"cdsp", 5, 607}, {"gpu", 0, 609}, {"display", 0, 610}, {"apss", 0xfffe, 631}};
    for (const auto &p : kParts) {
        uint32_t w[8] = {};
        const int rc = tb710fu_smem_words ? tb710fu_smem_words(p.remote, p.item, w, 8) : -1;
        if (rc) add("%s: rc=%d\n", p.name, rc);
        else add("%s: count=%u ms=%llu in=%llu out=%llu\n", p.name, w[1], (w[6] | (static_cast<uint64_t>(w[7]) << 32)) / 19200u,
                 (w[2] | (static_cast<uint64_t>(w[3]) << 32)) / 19200u, (w[4] | (static_cast<uint64_t>(w[5]) << 32)) / 19200u);
    }
    if (tb710fu_adsp_line && n < kBytes) {
        add("dsp: ");
        n += static_cast<size_t>(tb710fu_adsp_line(text + n, kBytes - n));
        add("\n");
    }
    const int err = SYSCTL_OUT(req, text, (n < kBytes ? n : kBytes - 1) + 1);
    IOFreeData(text, kBytes);
    return err;
}

} // namespace

SYSCTL_PROC(_kern, OID_AUTO, tb710fu_sleep_parts, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, partsSysctl, "I",
            "TB710FU stopped while asleep: 1 AOSS holds, 8 display, 32 GPU, 64 sound graph");
SYSCTL_PROC(_kern, OID_AUTO, tb710fu_sleep_status, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, statusSysctl, "A",
            "TB710FU sleep counters");

extern "C" void tb710fu_deep_start(void)
{
    if (gReady) return;
    gTlmm = mapRegisters(0x0f100000ull, 0x1000ull * kPins);
    gGcc = mapRegisters(0x00100000ull, 0xb0000);
    gDispCc = mapRegisters(0x0af00000ull, 0x10000);
    gGpuCc = mapRegisters(0x03d90000ull, 0xa000);
    gMdp = mapRegisters(0x0ae01000ull, 0x40000);
    gReady = gTlmm && gGcc && gDispCc && gGpuCc && gMdp;
    if (gReady) gParts = kPartAoss | kPartDisplay | kPartGpu;
    else printf("TB710FU sleep: registers not mapped, GPU and display stay on in sleep\n");
}

// In the blocking sleep notice, where a message to the AOSS can still wait for its answer.
// Off by default: with the graph closed the ADSP slept 202 times in 20 s and then never answered again, so the battery
// readings stopped until the next start (2027-01-01, merge1, AOSS holds released). Open, it stays awake.
extern "C" bool tb710fu_deep_sound_off(void)
{
    return gReady && (gParts & kPartSound);
}

extern "C" void tb710fu_deep_will_sleep(void)
{
    if (gReady && (gParts & kPartAoss)) aossRelease();
}

// The ones below run on the boot core alone with interrupts masked.
extern "C" void tb710fu_deep_prepare(bool coverClosed)
{
    if (!gReady) return;
    pinsForSleep(coverClosed);
    if (gParts & kPartGpu) tb710fu_a750_sleep();
    if (gParts & kPartDisplay) displayStop();
    for (unsigned i = 0; i < kDomainCount; ++i) gDomainState[i] = rd(*kDomains[i].base + kDomains[i].offset);
}

// The DDR may rest only when neither the GPU nor the display can still read it (an external monitor keeps scanning).
extern "C" bool tb710fu_deep_ddr_idle(void)
{
    return gReady && gDisplayStopped && tb710fu_a750_asleep();
}

extern "C" bool tb710fu_deep_cover_opened(void)
{
    if (!gReady) return false;
    const uintptr_t status = gTlmm + 0x1000u * kHall + kPinStatus;
    const bool opened = rd(status) & 1u;
    wr(status, 0u);
    return opened;
}

extern "C" void tb710fu_deep_restore(void)
{
    if (!gReady) return;
    displayStart();
    tb710fu_a750_wake();
    pinsBack();
}
