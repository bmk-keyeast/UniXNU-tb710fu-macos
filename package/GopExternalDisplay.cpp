// SPDX-License-Identifier: BSD-2-Clause-Patent
// The monitor on the USB-C port as a second macOS display.
// Origin: breezeczz/UniXNU-caihong drivers/PadDp/PadExternalDisplay.cpp (same SoC). Changed for this tablet:
// the class is bound to the live IOMobileFramebufferLegacy like the panel's (GopDisplayStart.cpp), refresh
// times come from the interface's line counter instead of an interrupt, and only 8-bit SDR is offered.
//
// Tb710fuDp.cpp trains the link and owns the display pipeline (DMA0/1, LM4/5, INTF_0). This class lists the
// monitor's modes, checks swaps and flips surfaces through display SMMU slots 8..11.
#include "NativeLegacyRequest.h"
#include "OriginalLegacyFramebufferABI.h"
#include "NativeHalfCodes.h"
#include "GopDisplayLayout.h"
#include "Tb710fuDp.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMpowerState.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>

extern "C" {
void clean_dcache64(addr64_t addr, unsigned count, int phys);
void flush_dcache64(addr64_t addr, unsigned count, int phys);
uint64_t mach_continuous_time(void);

__attribute__((noreturn)) void native_legacy_backend_guard(unsigned, void *, void *);
IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);
uint64_t native_legacy_surface_width(OSObject *);
uint64_t native_legacy_surface_height(OSObject *);
uint64_t native_legacy_surface_stride(OSObject *);
uint64_t native_legacy_surface_base_offset(OSObject *);
uint32_t native_legacy_surface_format(OSObject *);
uint32_t native_legacy_surface_planes(OSObject *);
void native_legacy_vsync_notify(void *display, uint64_t timestamp, uint64_t continuousTime, uint64_t interval);
bool native_legacy_set_refresh_properties(void *display);
void native_legacy_swap_info_dispatch(void *display, void *blob);
void native_legacy_hotplug_notify(void *display, uint64_t state);
void native_legacy_hotplug_send(void *display, uint64_t state);
OSObject *native_legacy_ioav_timing(const void *data, uint32_t standardType, uint32_t timingStandard);
void native_legacy_ioav_timing_colors(OSObject *timing, OSArray *colors);
OSObject *native_legacy_ioav_color(uint32_t standardType, uint32_t depth, uint32_t encoding, uint32_t range,
                                   uint32_t eotf, uint32_t colorimetry, bool, const OSDictionary *,
                                   const OSDictionary *, const OSDictionary *, const OSSet *);

uint32_t native_ufs_dpu_map(unsigned slot, const uint64_t *pages, unsigned count);
extern volatile uint32_t native_ufs_dpu_state;
bool native_adreno_fences(uint32_t *submitted, uint32_t *retired) __attribute__((weak_import));

IOService *tb710fu_ext_display_allocate(void);
void native_tb710fu_gop_adopt_external(void *);
void tb710fu_ext_display_stats(uint32_t out[12]);
}

IOReturn extSendAsyncResult(io_user_reference_t *reference, IOReturn result, io_user_reference_t *args,
                            UInt32 count, IOOptionBits options)
    __asm("__ZN12IOUserClient28sendAsyncResult64WithOptionsEPyiS0_jj");

namespace {

constexpr unsigned kIOAVElementID    = 16;
constexpr unsigned kIOAVElementScore = 24;
constexpr uint32_t kExtColorID       = 200;  // the panel uses colour 100 and timing 1000
constexpr uint32_t kExtTimingBase    = 2000;
constexpr size_t   kRelbufClientsOffset = 0x2098;
constexpr unsigned kRequestTransform    = 0x268; // layer 0: bits for flips and rotation

// Display SMMU slots of 32 MiB; the panel owns 0..7.
constexpr unsigned kExtSmmuSlotBase = 8;
constexpr unsigned kExtDirectSlots  = 3;
constexpr unsigned kExtScratchSlot  = 11; // black frames and converted half-float frames
constexpr unsigned kExtMaxModes     = 16;
constexpr unsigned kExtMaxPages     = 8192;

// connected, width, height, Hz, timing ID, swaps accepted, rejected, last reject reason, flips, retired, vsyncs, plugs
uint32_t gExtStats[12];
void setStat(unsigned index, uint32_t value) { __atomic_store_n(&gExtStats[index], value, __ATOMIC_RELAXED); }
void addStat(unsigned index) { __atomic_fetch_add(&gExtStats[index], 1u, __ATOMIC_RELAXED); }

inline bool extIsBgra(uint32_t format, uint32_t planes) {
    return (format == 0x42475241u && planes == 0u) || (format == 0x26424741u && planes <= 1u); // BGRA, &BGA
}

inline bool extIsHalf(uint32_t format, uint32_t planes) {
    return format == 0x52476841u && planes == 0u; // RGhA
}

uint64_t elapsedNs(uint64_t since) {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - since, &ns);
    return ns;
}

bool dpuMapReady() { return (native_ufs_dpu_state >> 31) != 0; }

uint8_t *extHalfTable() {
    static uint8_t *table = nullptr;
    if (table) return table;
    uint8_t *made = static_cast<uint8_t *>(IOMallocData(32768));
    if (!made) return nullptr;
    unsigned mode = 1;
    PE_parse_boot_argn("fb-half", &mode, sizeof(mode));
    const uint16_t *thresholds = (mode == 2) ? native_half::kEncoded : native_half::kLinear;
    unsigned code = 0;
    for (unsigned bits = 0; bits < 32768; ++bits) {
        while (code < 255 && bits >= thresholds[code]) ++code;
        made[bits] = (bits >= 0x7c00) ? (bits == 0x7c00 ? 255 : 0) : static_cast<uint8_t>(code);
    }
    if (!__sync_bool_compare_and_swap(&table, static_cast<uint8_t *>(nullptr), made)) {
        IOFreeData(made, 32768);
    }
    return table;
}

bool extConvertHalfToBgra(void *dst, uint64_t dstLen, uint64_t dstStride,
                                 const void *src, uint64_t srcLen, uint64_t srcStride,
                                 uint32_t w, uint32_t h) {
    const uint8_t *tbl = extHalfTable();
    if (!tbl || !w || !h) return false;
    if (dstStride < static_cast<uint64_t>(w) * 4u || srcStride < static_cast<uint64_t>(w) * 8u) return false;
    if (dstStride * (h - 1u) + static_cast<uint64_t>(w) * 4u > dstLen) return false;
    if (srcStride * (h - 1u) + static_cast<uint64_t>(w) * 8u > srcLen) return false;
    for (uint32_t y = 0; y < h; ++y) {
        const uint64_t *in = reinterpret_cast<const uint64_t *>(static_cast<const uint8_t *>(src) + srcStride * y);
        uint32_t *out = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(dst) + dstStride * y);
        for (uint32_t x = 0; x < w; ++x) {
            const uint64_t p = in[x];
            const uint32_t r = static_cast<uint32_t>(p) & 0xffffu;
            const uint32_t g = static_cast<uint32_t>(p >> 16) & 0xffffu;
            const uint32_t b = static_cast<uint32_t>(p >> 32) & 0xffffu;
            const uint32_t rv = (r & 0x8000u) ? 0u : tbl[r];
            const uint32_t gv = (g & 0x8000u) ? 0u : tbl[g];
            const uint32_t bv = (b & 0x8000u) ? 0u : tbl[b];
            out[x] = 0xff000000u | (rv << 16) | (gv << 8) | bv;
        }
    }
    return true;
}

} // namespace

class Tb710fuExternalDisplay : public IOMobileFramebufferLegacy {
    OSDeclareDefaultStructors(Tb710fuExternalDisplay)

    struct DirectSlot {
        OSObject *surface;
        IOMemoryDescriptor *memory;
        uint32_t iova;
        uint64_t used;
        bool uncached;
    };
    struct SwapInfo {
        uint32_t swapID;
        uint32_t pad;
        uint64_t words[5];
    };
    static_assert(sizeof(SwapInfo) == 48, "IOMobileFramebufferLegacy::SwapInfoBlob");

    // IOKit allocates objects zeroed: no member initialisers.
    bool logicalPM;
    bool hardwareUp;
    bool connected;
    bool transferred; // one swap is waiting for the GPU or on its way to the monitor
    bool kicking;
    bool rekick;
    bool childRequested;

    Tb710fuDpTiming modes[kExtMaxModes];
    unsigned modeCount;
    unsigned activeModeIdx;
    Tb710fuDpTiming activeMode;
    uint32_t activeWidth;
    uint32_t activeHeight;
    uint32_t vsyncHz;
    uint64_t vsyncInterval;
    uint32_t colorRemapMode;

    IOTimerEventSource *vsyncTimer;
    IOTimerEventSource *fenceTimer;
    IOTimerEventSource *latchTimer;
    bool vsyncArmed;
    uint64_t lastVsync;

    DirectSlot directSlots[kExtDirectSlots];
    uint64_t *pageList;
    uint64_t directClock;
    int shownSlot;   // -1: the scratch frame
    int pendingSlot;

    IOBufferMemoryDescriptor *scratchBuf;
    uint32_t scratchIova;
    uint32_t scratchBytes;
    uint32_t scratchStride;
    uint32_t scratchW;
    uint32_t scratchH;

    const OriginalLegacySwapRequest *validated[8];
    const OriginalLegacySwapRequest *fenceFor;
    uint32_t fenceTarget;
    uint64_t fenceSince;
    bool fenceCaptured;

    const OriginalLegacySwapRequest *latchRequest;
    uint64_t latchStart;
    uint32_t latchFrameCount;

    static constexpr unsigned kSwapInfoRing = 6;
    SwapInfo swapInfo[kSwapInfoRing];
    unsigned swapInfoRead;
    unsigned swapInfoWrite;

    IOService *childDisplay;

    static bool putNumber(OSDictionary *d, const char *key, uint64_t value, unsigned bits = 32) {
        OSNumber *n = OSNumber::withNumber(value, bits);
        const bool ok = n && d->setObject(key, n);
        OSSafeReleaseNULL(n);
        return ok;
    }
    static bool putString(OSDictionary *d, const char *key, const char *value) {
        OSString *s = OSString::withCString(value);
        const bool ok = s && d->setObject(key, s);
        OSSafeReleaseNULL(s);
        return ok;
    }
    static OSDictionary *makePoint(uint32_t x, uint32_t y) {
        OSDictionary *d = OSDictionary::withCapacity(3);
        if (d && (!putNumber(d, "X", x) || !putNumber(d, "Y", y))) OSSafeReleaseNULL(d);
        return d;
    }
    static bool putPoint(OSDictionary *d, const char *key, uint32_t x, uint32_t y) {
        OSDictionary *v = makePoint(x, y);
        const bool ok = v && d->setObject(key, v);
        OSSafeReleaseNULL(v);
        return ok;
    }

    static void makeExternalUuid(uint8_t uuid[16]) {
        uint64_t seed = 0;
        if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
            OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
            if (id && id->getLength() >= sizeof(seed)) memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
            chosen->release();
        }
        static const char label[] = "external-dp-display-0";
        uint64_t h = 0xcbf29ce484222325ull;
        for (unsigned i = 0; i < 8; ++i) h = (h ^ ((seed >> (8 * i)) & 0xff)) * 0x100000001b3ull;
        for (unsigned half = 0; half < 2; ++half) {
            for (const char *c = label; *c; ++c) h = (h ^ static_cast<uint8_t>(*c)) * 0x100000001b3ull;
            h = (h ^ half) * 0x100000001b3ull;
            for (unsigned i = 0; i < 8; ++i) uuid[half * 8 + i] = static_cast<uint8_t>(h >> (8 * i));
        }
        uuid[6] = static_cast<uint8_t>((uuid[6] & 0x0f) | 0x50);
        uuid[8] = static_cast<uint8_t>((uuid[8] & 0x3f) | 0x80);
    }

    bool isValidated(const OriginalLegacySwapRequest *request) const {
        if (!request) return false;
        for (auto entry : validated) if (entry == request) return true;
        return false;
    }
    void addValidated(const OriginalLegacySwapRequest *request) {
        if (isValidated(request)) return;
        for (auto &entry : validated) {
            if (!entry) { entry = request; return; }
        }
        validated[0] = request;
    }
    void removeValidated(const OriginalLegacySwapRequest *request) {
        for (auto &entry : validated) if (entry == request) entry = nullptr;
    }

    bool vsyncWanted() const {
        const void *head = nullptr;
        memcpy(&head, reinterpret_cast<const unsigned char *>(this) + kLegacyVsyncClients, sizeof(head));
        return head != nullptr;
    }

    // Runs on the family's work loop; the gate is recursive.
    template <typename Body>
    IOReturn onGate(Body body) {
        IOWorkLoop *loop = getWorkLoop();
        if (!loop) return kIOReturnNotReady;
        return loop->runAction([](OSObject *, void *arg, void *, void *, void *) -> IOReturn {
            return (*static_cast<Body *>(arg))();
        }, this, &body);
    }

    bool ensureScratch(uint32_t w, uint32_t h) {
        if (!w || !h || !pageList || !dpuMapReady()) return false;
        if (scratchIova && scratchW == w && scratchH == h) return true;
        const uint32_t stride = (w * 4u + 63u) & ~63u;
        const uint32_t bytes = (stride * h + 16383u) & ~16383u;
        if (bytes > kExtMaxPages * 4096u) return false;
        if (scratchIova && !native_ufs_dpu_map(kExtScratchSlot, nullptr, 0)) return false;
        scratchIova = 0;
        OSSafeReleaseNULL(scratchBuf);
        IOBufferMemoryDescriptor *buffer = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task, static_cast<IOOptionBits>(kIODirectionInOut), bytes, 16384);
        if (!buffer) return false;
        void *va = buffer->getBytesNoCopy();
        if (va) {
            bzero(va, bytes);
            clean_dcache64(reinterpret_cast<addr64_t>(va), bytes, 0);
            const unsigned count = collectPages(buffer, bytes);
            scratchIova = count ? native_ufs_dpu_map(kExtScratchSlot, pageList, count) : 0u;
        }
        if (!scratchIova) {
            buffer->release();
            return false;
        }
        scratchBuf = buffer;
        scratchBytes = bytes;
        scratchStride = stride;
        scratchW = w;
        scratchH = h;
        return true;
    }

    // The 4 KiB pages of a prepared descriptor into pageList; 0 when the display SMMU cannot take them.
    unsigned collectPages(IOMemoryDescriptor *memory, IOByteCount length) {
        unsigned count = 0;
        for (IOByteCount off = 0; off < length;) {
            IOByteCount segLen = 0;
            const addr64_t pa = memory->getPhysicalSegment(off, &segLen, kIOMemoryMapperNone);
            if (!pa || (pa & 0xfffu) || !segLen || pa + segLen > (1ULL << 36) ||
                (segLen < length - off && (segLen & 0xfffu))) return 0;
            for (IOByteCount at = 0; at < segLen && off + at < length; at += 4096u) {
                if (count >= kExtMaxPages) return 0;
                pageList[count++] = pa + at;
            }
            off += segLen;
        }
        return count;
    }

    bool dropDirectSlot(unsigned k) {
        DirectSlot &slot = directSlots[k];
        if (!slot.surface) return true;
        // On failure the pages stay mapped, so they must stay retained.
        if (!native_ufs_dpu_map(kExtSmmuSlotBase + k, nullptr, 0)) return false;
        slot.memory->complete();
        slot.memory->release();
        slot.surface->release();
        slot = {};
        return true;
    }

    void releaseDirectSlots() {
        for (unsigned k = 0; k < kExtDirectSlots; ++k) (void)dropDirectSlot(k);
        shownSlot = -1;
        pendingSlot = -1;
    }

    int mapDirectSlot(OSObject *surface, IOMemoryDescriptor *memory) {
        if (!pageList || !dpuMapReady()) return -1;
        ++directClock;
        for (unsigned k = 0; k < kExtDirectSlots; ++k) {
            if (directSlots[k].surface == surface && directSlots[k].memory == memory) {
                directSlots[k].used = directClock;
                return static_cast<int>(k);
            }
        }
        int pick = -1;
        for (unsigned k = 0; k < kExtDirectSlots; ++k) {
            if (static_cast<int>(k) == shownSlot || static_cast<int>(k) == pendingSlot) continue;
            if (pick < 0 || directSlots[k].used < directSlots[pick].used) pick = static_cast<int>(k);
        }
        const IOByteCount length = memory->getLength();
        if (pick < 0 || !length || length > static_cast<IOByteCount>(kExtMaxPages) * 4096u) return -1;
        if (!dropDirectSlot(static_cast<unsigned>(pick))) return -1;
        if (memory->prepare() != kIOReturnSuccess) return -1;
        const unsigned count = collectPages(memory, length);
        const uint32_t iova = count
            ? native_ufs_dpu_map(kExtSmmuSlotBase + static_cast<unsigned>(pick), pageList, count) : 0u;
        if (!iova) {
            memory->complete();
            return -1;
        }
        surface->retain();
        memory->retain();
        directSlots[pick] = {surface, memory, iova, directClock, native_legacy_pages_uncached(pageList, count)};
        return pick;
    }

    void selectMode(unsigned index) {
        activeModeIdx = index;
        activeMode = modes[index];
        activeWidth = activeMode.hActive;
        activeHeight = activeMode.vActive;
        vsyncHz = activeMode.refreshHz ? activeMode.refreshHz : 60u;
        nanoseconds_to_absolutetime(1000000000ull / vsyncHz, &vsyncInterval);
        installBootDimensions(activeWidth, activeHeight);
        setProperty("DisplayWidth", activeWidth, 32);
        setProperty("DisplayHeight", activeHeight, 32);
        setProperty("DPTimingModeId", kExtTimingBase + index, 32);
        setProperty("DPColorModeId", kExtColorID, 32);
        native_legacy_set_refresh_properties(this);
        setStat(1, activeWidth);
        setStat(2, activeHeight);
        setStat(3, vsyncHz);
        setStat(4, kExtTimingBase + index);
    }

    // The timing and colour elements, attributes and EDID that CoreDisplay and WindowServer read.
    bool publishMonitor() {
        Tb710fuDpTiming raw[kExtMaxModes];
        const unsigned rawCount = tb710fu_dp_get_modes(raw, kExtMaxModes);
        const uint32_t maxPclk = tb710fu_dp_max_pclk_khz();

        modeCount = 0;
        for (unsigned i = 0; i < rawCount && modeCount < kExtMaxModes; ++i) {
            const auto &m = raw[i];
            if (!m.hActive || !m.vActive || (m.hActive & 1u) || m.hActive > 3840 || m.vActive > 2160) continue;
            const uint64_t stride = (static_cast<uint64_t>(m.hActive) * 4u + 63u) & ~63ull;
            if (stride * m.vActive > static_cast<uint64_t>(kExtMaxPages) * 4096u) continue;
            if (maxPclk && m.pixelClockKhz > maxPclk) continue;
            modes[modeCount++] = m;
        }
        if (modeCount == 0) {
            Tb710fuDpTiming cur{};
            if (tb710fu_dp_get_active_mode(&cur) && cur.hActive && cur.vActive) {
                modes[modeCount++] = cur;
            } else {
                modes[modeCount++] = Tb710fuDpTiming{148500, 1920, 280, 88, 44, 1080, 45, 4, 5, 60, 0, 0, 1};
            }
        }

        // Pick preferred mode index
        unsigned best = 0;
        for (unsigned i = 0; i < modeCount; ++i) {
            if (modes[i].preferred) { best = i; break; }
        }
        selectMode(best);

        char mfg[4] = {};
        char name[16] = {};
        uint16_t prodId = 0;
        uint8_t wCm = 0, hCm = 0;
        tb710fu_dp_get_identity(mfg, &prodId, &wCm, &hCm, name);
        if (!mfg[0]) { mfg[0] = 'D'; mfg[1] = 'P'; mfg[2] = 'X'; mfg[3] = 0; }
        if (!name[0]) strlcpy(name, "USB-C Display", sizeof(name));

        OSObject *color = native_legacy_ioav_color(2, 8, 0, 0, 0, 16, false, nullptr, nullptr, nullptr, nullptr);
        OSArray *colors = OSArray::withCapacity(1);
        OSArray *timingColors = OSArray::withCapacity(1);
        OSArray *timings = OSArray::withCapacity(modeCount);
        OSDictionary *attributes = OSDictionary::withCapacity(16);
        OSDictionary *product = OSDictionary::withCapacity(8);
        OSDictionary *chromaticity = OSDictionary::withCapacity(3);
        OSDictionary *white = makePoint(20493, 21561);
        OSDictionary *transport = OSDictionary::withCapacity(2);
        OSDictionary *source = OSDictionary::withCapacity(8);
        OSDictionary *scaling = OSDictionary::withCapacity(2);

        bool done = false;
        do {
            if (!color || !colors || !timingColors || !timings || !attributes ||
                !product || !chromaticity || !white || !transport || !source || !scaling) break;

            auto setElemId = [](OSObject *elem, uint64_t id, uint32_t score) {
                uint8_t *base = reinterpret_cast<uint8_t *>(elem);
                memcpy(base + kIOAVElementID, &id, 8);
                memcpy(base + kIOAVElementScore, &score, 4);
            };
            setElemId(color, kExtColorID, kExtColorID);
            if (!colors->setObject(color) || !timingColors->setObject(color)) break;

            bool timingsOk = true;
            for (unsigned i = 0; i < modeCount; ++i) {
                const auto &m = modes[i];
                uint8_t td[80] = {};
                auto putW = [&](unsigned off, uint32_t val) { memcpy(td + off, &val, 4); };
                const uint32_t hTotal = static_cast<uint32_t>(m.hActive) + m.hBlank;
                const uint32_t vTotal = static_cast<uint32_t>(m.vActive) + m.vBlank;
                const uint32_t hBp = (m.hBlank > m.hFrontPorch + m.hSyncWidth)
                    ? static_cast<uint32_t>(m.hBlank - m.hFrontPorch - m.hSyncWidth) : 16u;
                const uint32_t vBp = (m.vBlank > m.vFrontPorch + m.vSyncWidth)
                    ? static_cast<uint32_t>(m.vBlank - m.vFrontPorch - m.vSyncWidth) : 4u;
                const uint32_t hz = m.refreshHz ? m.refreshHz : 60u;

                putW(4,  hTotal);
                putW(8,  m.hActive);
                putW(12, m.hSyncWidth);
                putW(16, hBp);
                putW(20, m.hFrontPorch);
                putW(28, m.hSyncNeg ? 0u : 1u);
                putW(36, vTotal);
                putW(40, m.vActive);
                putW(44, m.vSyncWidth);
                putW(48, vBp);
                putW(52, m.vFrontPorch);
                putW(56, hz << 16);
                putW(68, m.pixelClockKhz * 1000u);

                OSObject *te = native_legacy_ioav_timing(td, 2, 4);
                if (!te) { timingsOk = false; break; }
                const uint64_t tid = kExtTimingBase + i;
                const uint32_t score = (i == activeModeIdx) ? 200000u : (100000u - i);
                setElemId(te, tid, score);
                native_legacy_ioav_timing_colors(te, timingColors);
                if (!timings->setObject(te)) { te->release(); timingsOk = false; break; }
                te->release();
            }
            if (!timingsOk) break;

            if (!putString(product, "ManufacturerID", mfg) ||
                !putNumber(product, "ProductID", prodId) ||
                !putNumber(product, "SerialNumber", 0) ||
                !putString(product, "ProductName", name)) break;

            if (!putPoint(chromaticity, "Red", 41943, 21627) ||
                !putPoint(chromaticity, "Green", 19661, 39322) ||
                !putPoint(chromaticity, "Blue", 9830, 3932) ||
                !putNumber(white, "Gamma", 144179)) break;

            if (!attributes->setObject("SupportsPQEOTF", kOSBooleanFalse) ||
                !attributes->setObject("ProductAttributes", product) ||
                !attributes->setObject("Chromaticity", chromaticity) ||
                !attributes->setObject("DefaultColorSpaceIsSRGB", kOSBooleanTrue) ||
                !attributes->setObject("DefaultWhitePoint", white) ||
                !attributes->setObject("SupportsStandby", kOSBooleanTrue) ||
                !putNumber(attributes, "ContinuousFrequencySupport", 3) ||
                !putNumber(attributes, "NativeFormatHorizontalPixels", activeWidth) ||
                !putNumber(attributes, "NativeFormatVerticalPixels", activeHeight) ||
                !putNumber(attributes, "PreciseAspectRatio", (static_cast<uint64_t>(activeWidth) << 16) / activeHeight)) break;

            if (wCm && hCm) {
                putNumber(attributes, "MaxHorizontalImageSize", wCm);
                putNumber(attributes, "MaxVerticalImageSize", hCm);
            }
            if (!putString(transport, "Upstream", "DisplayPort") ||
                !putString(transport, "Downstream", "DisplayPort")) break;
            if (!putNumber(source, "MaxSrcBufferWidth", 16384) ||
                !putNumber(source, "MaxSrcBufferHeight", 16384) ||
                !putNumber(source, "MaxSrcRectWidth", 8192) ||
                !putNumber(source, "MaxSrcRectTotal", 0) ||
                !putNumber(source, "IOMFBMaxCompressedSizeInBytes", 0) ||
                !putNumber(source, "IOMFBCompressionSupport", 0) ||
                !putNumber(source, "IOMFBAsyncRGBCompressionSupport", 0)) break;
            if (!putNumber(scaling, "RGBLayer_MinScaleFraction", 1) ||
                !putNumber(scaling, "RGBLayer_MaxScale", 1)) break;

            done = setProperty("DisplayAttributes", attributes) &&
                   setProperty("Transport", transport) &&
                   setProperty("ColorElements", colors) &&
                   setProperty("TimingElements", timings) &&
                   setProperty("IOMFBMaxSrcPixels", source) &&
                   setProperty("IOMFBScalingLimits", scaling);
        } while (false);

        OSSafeReleaseNULL(attributes);
        OSSafeReleaseNULL(product);
        OSSafeReleaseNULL(chromaticity);
        OSSafeReleaseNULL(white);
        OSSafeReleaseNULL(transport);
        OSSafeReleaseNULL(source);
        OSSafeReleaseNULL(scaling);
        OSSafeReleaseNULL(colors);
        OSSafeReleaseNULL(timings);
        OSSafeReleaseNULL(timingColors);
        OSSafeReleaseNULL(color);

        // CoreDisplay reads the EDID from an IODisplay below the framebuffer.
        uint8_t edid[512] = {};
        const unsigned edidLen = tb710fu_dp_get_edid(edid, sizeof(edid));
        if (edidLen >= 128) {
            OSData *edidData = OSData::withBytes(edid, edidLen);
            if (edidData) {
                setProperty("NativeDisplayEDID", edidData);
                if (childDisplay) {
                    childDisplay->setProperty("IODisplayEDID", edidData);
                    childDisplay->setProperty("DisplayVendorID", static_cast<unsigned long long>((edid[8] << 8) | edid[9]), 32);
                    childDisplay->setProperty("DisplayProductID", static_cast<unsigned long long>(edid[10] | (edid[11] << 8)), 32);
                } else if (!childRequested) {
                    childRequested = true;
                    retain();
                    thread_t th = nullptr;
                    if (kernel_thread_start(attachChildDisplayThread, this, &th) == KERN_SUCCESS && th) {
                        thread_deallocate(th);
                    } else {
                        childRequested = false;
                        release();
                    }
                }
                edidData->release();
            }
        }
        return done;
    }

    static void attachChildDisplayThread(void *ctx, wait_result_t) {
        auto *self = static_cast<Tb710fuExternalDisplay *>(ctx);
        const OSReturn loaded = OSKextLoadKextWithIdentifier("com.apple.iokit.IOGraphicsFamily");
        OSObject *obj = (loaded == kOSReturnSuccess || loaded == kOSKextReturnStartStopError)
                            ? OSMetaClass::allocClassWithName("IODisplayConnect") // IODisplay itself is abstract
                            : nullptr;
        IOService *disp = OSDynamicCast(IOService, obj);
        OSData *edid = OSDynamicCast(OSData, self->getProperty("NativeDisplayEDID"));
        bool attached = false;
        if (disp && edid && edid->getLength() >= 128 && disp->init()) {
            const uint8_t *b = static_cast<const uint8_t *>(edid->getBytesNoCopy());
            disp->setProperty("IODisplayEDID", edid);
            disp->setProperty("DisplayVendorID", static_cast<unsigned long long>((b[8] << 8) | b[9]), 32);
            disp->setProperty("DisplayProductID", static_cast<unsigned long long>(b[10] | (b[11] << 8)), 32);
            disp->setName("ExternalDisplay");
            attached = disp->attach(self);
            if (attached) {
                disp->retain();
                self->childDisplay = disp;
            }
        }
        IOLog("TB710FU external display: IODisplay child %s (kext %d)\n", attached ? "attached" : "failed", (int)loaded);
        OSSafeReleaseNULL(obj);
        self->release();
        thread_terminate(current_thread());
    }

    void armVsync() {
        if (vsyncArmed || !vsyncTimer || !connected || !vsyncWanted()) return;
        vsyncArmed = true;
        vsyncTimer->setTimeoutUS(1);
    }

    static void vsyncFired(OSObject *owner, IOTimerEventSource *) {
        static_cast<Tb710fuExternalDisplay *>(owner)->vsyncTick();
    }

    // The interface counts lines from the start of its vertical sync, which dates the last one and tells how
    // long the next one takes. Without a readable counter the tick runs freely at the mode's rate.
    void vsyncTick() {
        vsyncArmed = false;
        if (!connected || !vsyncWanted()) return;
        const uint64_t now = mach_absolute_time();
        const uint32_t total = static_cast<uint32_t>(activeMode.vActive) + activeMode.vBlank;
        const uint32_t line = tb710fu_dp_dpu_line();
        uint64_t started = now;
        if (total && line < total) started = now - vsyncInterval * line / total;
        uint64_t margin = 0;
        nanoseconds_to_absolutetime(50000, &margin);
        if (!lastVsync || started - lastVsync > vsyncInterval / 2) {
            lastVsync = started;
            native_legacy_vsync_notify(this, started, started + (mach_continuous_time() - now), vsyncInterval);
            addStat(10);
        }
        checkLatchComplete();
        // A swap that could not be retired earlier gets another chance.
        if (!transferred && pendingSwapRequest()) kickSwapQueue();
        if (vsyncArmed) return;
        uint64_t next = started + vsyncInterval + margin;
        if (next <= mach_absolute_time()) next = mach_absolute_time() + vsyncInterval;
        vsyncArmed = true;
        vsyncTimer->wakeAtTime(next);
    }

    // The frame's GPU work must be finished before the display reads it.
    bool gpuWrote(const OriginalLegacySwapRequest *request) {
        if (fenceFor != request) {
            fenceFor = request;
            fenceSince = mach_absolute_time();
            fenceCaptured = false;
        }
        uint32_t submitted = 0, retired = 0;
        const bool known = &native_adreno_fences && native_adreno_fences(&submitted, &retired);
        if (known && !fenceCaptured) {
            fenceTarget = submitted;
            fenceCaptured = true;
        }
        const uint64_t waited = elapsedNs(fenceSince);
        // No GPU driver: nothing to wait for. A GPU that hangs for a second is reset by its own driver.
        if (!&native_adreno_fences || (known && static_cast<int32_t>(retired - fenceTarget) >= 0) ||
            waited >= 1000000000ull || !fenceTimer) {
            fenceFor = nullptr;
            return true;
        }
        fenceTimer->setTimeoutUS(waited >= 20000000ull ? 4000 : 250);
        return false;
    }

    static void fenceFired(OSObject *owner, IOTimerEventSource *) {
        auto *self = static_cast<Tb710fuExternalDisplay *>(owner);
        if (self->latchRequest) return;
        self->transferred = false;
        self->kickSwapQueue();
    }

    static void latchFired(OSObject *owner, IOTimerEventSource *) {
        static_cast<Tb710fuExternalDisplay *>(owner)->checkLatchComplete();
    }

    // Hands a frame to the pipeline; the swap retires once the display reads it.
    void present(const OriginalLegacySwapRequest *request, uint32_t iova, uint32_t stride, bool black, int slot) {
        const uint32_t frame = tb710fu_dp_dpu_frame_count();
        transferred = true;
        if (!tb710fu_dp_dpu_flip(iova, stride, black)) {
            finishTransfer(request);
            return;
        }
        addStat(8);
        pendingSlot = slot;
        latchRequest = request;
        latchStart = mach_absolute_time();
        latchFrameCount = frame;
        if (latchTimer) latchTimer->setTimeoutUS(2000);
    }

    void checkLatchComplete() {
        if (!latchRequest) return;
        const uint64_t waited = elapsedNs(latchStart);
        if (waited < 200000000ull &&
            (tb710fu_dp_dpu_flush_pending() || tb710fu_dp_dpu_frame_count() == latchFrameCount)) {
            if (latchTimer) latchTimer->setTimeoutUS(1000);
            return;
        }
        if (latchTimer) latchTimer->cancelTimeout();
        shownSlot = pendingSlot;
        pendingSlot = -1;
        const OriginalLegacySwapRequest *request = latchRequest;
        latchRequest = nullptr;
        finishTransfer(request);
    }

    void finishTransfer(const OriginalLegacySwapRequest *request) {
        // transferred stays set while the family's completion can call kickSwapQueue again.
        transferred = true;
        const bool retired = activateOnlyPendingSwap(request);
        if (retired) {
            removeValidated(request);
            native_legacy_parent_complete_current_swap(this);
            addStat(9);
        }
        transferred = false;
        if (retired) kickSwapQueue();
    }

    // Forgets the swap in flight. The slot it was flipped to may be on screen, so it stays mapped.
    const OriginalLegacySwapRequest *dropInFlight() {
        if (fenceTimer) fenceTimer->cancelTimeout();
        if (latchTimer) latchTimer->cancelTimeout();
        fenceFor = nullptr;
        fenceCaptured = false;
        const OriginalLegacySwapRequest *request = latchRequest;
        if (request) shownSlot = pendingSlot;
        latchRequest = nullptr;
        pendingSlot = -1;
        transferred = false;
        return request;
    }

    void kickOnce() {
        if (transferred) return;
        const OriginalLegacySwapRequest *request = pendingSwapRequest();
        if (!request || !isValidated(request)) return;
        if (!connected) { // unplugged with swaps queued: let them go
            finishTransfer(request);
            return;
        }
        OSObject *surface = nullptr;
        memcpy(&surface, reinterpret_cast<const uint8_t *>(request) + kRequestSurfaces, sizeof(surface));
        if (!surface) {
            present(request, scratchIova, scratchStride ? scratchStride : activeWidth * 4u, true, -1);
            return;
        }
        if (!gpuWrote(request)) {
            transferred = true;
            return;
        }

        IOMemoryDescriptor *memory = native_legacy_surface_descriptor(surface);
        const uint32_t format = native_legacy_surface_format(surface);
        const bool half = extIsHalf(format, native_legacy_surface_planes(surface));
        const uint64_t stride = native_legacy_surface_stride(surface);
        const uint64_t base = native_legacy_surface_base_offset(surface);
        // The mode may have changed since the swap was validated.
        if (!memory || native_legacy_surface_width(surface) < activeWidth ||
            native_legacy_surface_height(surface) < activeHeight ||
            stride < static_cast<uint64_t>(activeWidth) * (half ? 8u : 4u) ||
            !tb710fu_gop_plane_span(base, stride, activeHeight, memory->getLength(), nullptr, nullptr)) {
            finishTransfer(request);
            return;
        }

        if (!half && tb710fu_gop_direct_layout(stride, memory->getLength())) {
            const int slot = mapDirectSlot(surface, memory);
            uint32_t iova = 0;
            if (slot >= 0 && tb710fu_gop_plane_iova(directSlots[slot].iova, base, memory->getLength(), &iova)) {
                if (!directSlots[slot].uncached)
                    native_legacy_clean_direct_descriptor(memory, base, stride * activeHeight);
                present(request, iova, static_cast<uint32_t>(stride), false, slot);
                return;
            }
        }

        // Half-float frames, and surfaces the display SMMU cannot take, are copied.
        bool copied = false;
        if (ensureScratch(activeWidth, activeHeight)) {
            IOMemoryMap *view = memory->map(kIOMapAnywhere | kIOMapReadOnly | kIOMapCopybackCache);
            if (view && view->getVirtualAddress() &&
                tb710fu_gop_plane_span(base, stride, activeHeight, view->getLength(), nullptr, nullptr)) {
                const auto *in = reinterpret_cast<const uint8_t *>(view->getVirtualAddress()) + base;
                auto *out = static_cast<uint8_t *>(scratchBuf->getBytesNoCopy());
                const uint64_t bytes = stride * activeHeight;
                flush_dcache64(reinterpret_cast<addr64_t>(in), static_cast<unsigned>(bytes), 0);
                if (half) {
                    copied = extConvertHalfToBgra(out, scratchBytes, scratchStride, in, bytes, stride,
                                                  activeWidth, activeHeight);
                } else {
                    for (uint32_t y = 0; y < activeHeight; ++y)
                        memcpy(out + static_cast<uint64_t>(y) * scratchStride, in + y * stride, activeWidth * 4u);
                    copied = true;
                }
                if (copied) clean_dcache64(reinterpret_cast<addr64_t>(out), scratchBytes, 0);
            }
            OSSafeReleaseNULL(view);
        }
        if (copied) present(request, scratchIova, scratchStride, false, -1);
        else finishTransfer(request);
    }

    // Called by the link worker without its lock.
    static void dpHotplug(bool plug, void *context) {
        auto *self = static_cast<Tb710fuExternalDisplay *>(context);
        (void)self->onGate([self, plug]() -> IOReturn {
            self->setConnected(plug);
            return kIOReturnSuccess;
        });
    }

    bool startScanout() {
        const bool scratch = ensureScratch(activeWidth, activeHeight);
        return tb710fu_dp_dpu_start(&activeMode, scratch ? scratchIova : 0u,
                                    scratch ? scratchStride : activeWidth * 4u);
    }

    void setConnected(bool plug) {
        if (plug == connected) return;
        addStat(11);
        if (plug) {
            if (!publishMonitor()) {
                IOLog("TB710FU external display: monitor properties failed\n");
                return;
            }
            if (!startScanout()) {
                IOLog("TB710FU external display: %ux%u@%u did not start\n", activeWidth, activeHeight, vsyncHz);
                return;
            }
            connected = true;
            setStat(0, 1);
            lastVsync = 0;
            announcePower(true);
            native_legacy_hotplug_send(this, 1);
            armVsync();
            IOLog("TB710FU external display: %ux%u@%u, %u modes\n", activeWidth, activeHeight, vsyncHz, modeCount);
            return;
        }
        connected = false;
        setStat(0, 0);
        if (vsyncTimer) vsyncTimer->cancelTimeout();
        vsyncArmed = false;
        (void)dropInFlight();
        tb710fu_dp_dpu_stop();
        releaseDirectSlots();
        native_legacy_hotplug_send(this, 0);
        kickSwapQueue(); // retires what was queued
        IOLog("TB710FU external display: unplugged\n");
    }

    void announcePower(bool on) {
        OriginalLegacyStateRequest request = {1, 0, 0, on ? 1u : 0u, 1, {}};
        applyStateRequest(&request, false);
    }

    void publishOneLayer() {
        OSDictionary *layers = OSDictionary::withCapacity(1);
        OSNumber *count = OSNumber::withNumber(1ULL, 32);
        if (layers && count && layers->setObject("MaxNumLayers", count)) {
            setProperty("IOMFBNumLayers", layers);
        }
        OSSafeReleaseNULL(count);
        OSSafeReleaseNULL(layers);
    }

    IOTimerEventSource *addTimer(IOTimerEventSource::Action action) {
        IOWorkLoop *loop = getWorkLoop();
        IOTimerEventSource *timer = loop ? IOTimerEventSource::timerEventSource(this, action) : nullptr;
        if (timer && loop->addEventSource(timer) != kIOReturnSuccess) OSSafeReleaseNULL(timer);
        return timer;
    }

    void removeTimer(IOTimerEventSource *&timer) {
        if (!timer) return;
        timer->cancelTimeout();
        if (IOWorkLoop *loop = getWorkLoop()) loop->removeEventSource(timer);
        OSSafeReleaseNULL(timer);
    }

    void stopPower() {
        if (logicalPM) PMstop();
        logicalPM = false;
    }

public:
    void free() override {
        // A slot that could not be unmapped keeps its memory.
        if (!scratchIova || native_ufs_dpu_map(kExtScratchSlot, nullptr, 0)) OSSafeReleaseNULL(scratchBuf);
        if (pageList) IOFreeData(pageList, kExtMaxPages * sizeof(uint64_t));
        pageList = nullptr;
        OSSafeReleaseNULL(childDisplay);
        stopPower();
        native_legacy_parent_free(this);
    }

    void stop(IOService *provider) override {
        tb710fu_dp_set_hotplug_cb(nullptr, nullptr);
        (void)onGate([this]() -> IOReturn {
            setConnected(false);
            return kIOReturnSuccess;
        });
        removeTimer(vsyncTimer);
        removeTimer(fenceTimer);
        removeTimer(latchTimer);
        stopPower();
        native_legacy_parent_stop(this, provider);
    }

    // The family's start() may or may not call this, so start() makes sure and it runs once.
    bool startHardware() override {
        if (hardwareUp) return true;
        pageList = static_cast<uint64_t *>(IOMallocData(kExtMaxPages * sizeof(uint64_t)));
        if (!pageList) return false;
        hardwareUp = true;
        colorRemapMode = 6;
        shownSlot = pendingSlot = -1;
        modes[0] = Tb710fuDpTiming{148500, 1920, 280, 88, 44, 1080, 45, 4, 5, 60, 0, 0, 1};
        modeCount = 1;
        selectMode(0);

        uint8_t u[16];
        char text[37];
        makeExternalUuid(u);
        snprintf(text, sizeof(text), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
                 u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
        setProperty("IOMFBUUID", text); // not the panel's: the touch screen follows that one
        setProperty("external", kOSBooleanTrue);
        setProperty("SupportRelbufInfoCb", 1ULL, 32);
        native_legacy_hotplug_notify(this, 0); // no clients yet, so the state word is enough
        return true;
    }

    bool start(IOService *provider) override {
        if (!native_legacy_parent_start(this, provider)) return false;
        vsyncTimer = addTimer(&Tb710fuExternalDisplay::vsyncFired);
        fenceTimer = addTimer(&Tb710fuExternalDisplay::fenceFired);
        latchTimer = addTimer(&Tb710fuExternalDisplay::latchFired);

        static IOPMPowerState states[2] = {};
        states[0].version = states[1].version = 1;
        states[1].capabilityFlags = kIOPMDeviceUsable;
        bool ok = startHardware() && vsyncTimer && fenceTimer && latchTimer;
        if (ok) {
            publishOneLayer();
            announcePower(true);
            PMinit();
            logicalPM = initialized;
            if (logicalPM) provider->joinPMtree(this);
            ok = logicalPM && registerPowerDriver(this, states, 2) == kIOReturnSuccess &&
                 changePowerStateToPriv(1) == kIOReturnSuccess;
        }
        if (!ok) {
            IOLog("TB710FU external display: start failed\n");
            removeTimer(vsyncTimer);
            removeTimer(fenceTimer);
            removeTimer(latchTimer);
            stopPower();
            native_legacy_parent_stop(this, provider);
            return false;
        }
        return true;
    }

    // The monitor may be there already: its properties are published before clients look for the display.
    void registerService(IOOptionBits options = 0) override {
        tb710fu_dp_set_hotplug_cb(&Tb710fuExternalDisplay::dpHotplug, this);
        if (tb710fu_dp_is_ready()) dpHotplug(true, this);
        IOService::registerService(options);
    }

    IOReturn setPowerState(unsigned long ordinal, IOService *device) override {
        if (ordinal > 1) return kIOReturnUnsupported;
        return native_legacy_parent_set_power_state(this, ordinal, device);
    }

    IOReturn newUserClient(task_t task, void *security, UInt32 type, IOUserClient **client) override {
        return native_legacy_parent_new_user_client(this, task, security, type, client);
    }

    IOReturn swap_submit(IOMFBSwapRec *record, IOUserClient *client, uint32_t *result) override {
        return native_legacy_parent_swap_submit(this, record, client, result);
    }
    void getDisplayDimensions(uint32_t *width, uint32_t *height) override {
        native_legacy_parent_display_dimensions(this, width, height);
    }
    void completeCurrentSwap() override { native_legacy_parent_complete_current_swap(this); }
    void create_default_fb_surface() override { native_legacy_parent_create_default_surface(this); }

    int applyStateRequest(OriginalLegacyStateRequest *request, bool powered) override {
        const int rc = native_legacy_parent_apply_state_request(this, request, powered);
        if (rc != 0 || !request || request->skipPowered || !connected) return rc;
        const bool on = request->powered != 0;
        (void)onGate([this, on]() -> IOReturn {
            if (!connected) return kIOReturnSuccess;
            if (on) {
                (void)tb710fu_dp_set_sink_power(true);
                armVsync();
                kickSwapQueue();
            } else {
                (void)dropInFlight();
                (void)tb710fu_dp_dpu_flip(scratchIova, scratchStride ? scratchStride : activeWidth * 4u, true);
                (void)tb710fu_dp_set_sink_power(false);
            }
            return kIOReturnSuccess;
        });
        return rc;
    }

    bool isMainDisplay() override { return false; }

    bool getRefreshAttributes(uint64_t *words, bool fixed) override {
        if (!native_legacy_parent_refresh_attributes(this, words, fixed) || !words) return false;
        const uint32_t hz = vsyncHz ? vsyncHz : 60u;
        const uint64_t interval = (1ull << 32) / hz;
        uint64_t machTime = 0;
        nanoseconds_to_absolutetime((interval * 1000000000ull) >> 32, &machTime);
        words[0] = interval;
        words[1] = machTime;
        if (fixed) {
            words[2] = interval;
            words[3] = machTime;
        }
        return true;
    }

    IOReturn getDigitalModeBlock(task_t, uint32_t block, uint32_t offset, const uint64_t *,
                                 uint32_t parameterCount, uint8_t *output, size_t length) const override {
        if (block != 65) return kIOReturnUnsupported;
        if (offset != 0 || parameterCount != 0 || !output || length != 44) return kIOReturnBadArgument;
        if (!connected) return kIOReturnNotReady;
        const uint32_t mode[11] = {0, kExtColorID, kExtTimingBase + activeModeIdx};
        memcpy(output, mode, sizeof(mode));
        return kIOReturnSuccess;
    }

    IOReturn setDigitalOutMode(uint32_t colorID, uint32_t timingID) override {
        return onGate([this, colorID, timingID]() -> IOReturn {
            if (colorID != kExtColorID || timingID < kExtTimingBase || timingID - kExtTimingBase >= modeCount)
                return kIOReturnBadArgument;
            const unsigned index = timingID - kExtTimingBase;
            if (index == activeModeIdx) return kIOReturnSuccess;
            if (!connected) {
                selectMode(index);
                return kIOReturnSuccess;
            }
            const unsigned previous = activeModeIdx;
            const OriginalLegacySwapRequest *request = dropInFlight();
            tb710fu_dp_dpu_stop();
            releaseDirectSlots();
            selectMode(index);
            bool ok = startScanout();
            if (!ok) {
                selectMode(previous);
                (void)startScanout();
            }
            lastVsync = 0;
            IOLog("TB710FU external display: mode %ux%u@%u %s\n", modes[index].hActive, modes[index].vActive,
                  modes[index].refreshHz, ok ? "set" : "failed");
            if (request) finishTransfer(request);
            armVsync();
            return ok ? kIOReturnSuccess : kIOReturnIOError;
        });
    }

    bool validateSwap(const OriginalLegacySwapRequest *request) override {
        auto bytes = reinterpret_cast<const unsigned char *>(request);
        auto word = [&](unsigned off) {
            uint32_t v = 0;
            memcpy(&v, bytes + off, 4);
            return v;
        };
        OSObject *surface = nullptr;
        unsigned reason = 1;
        bool accepted = false;

        if (logicalPM && connected && request) {
            reason = 2;
            OSObject *surfaces[4] = {};
            memcpy(surfaces, bytes + kRequestSurfaces, sizeof(surfaces));
            surface = surfaces[0];
            uint32_t width = 0, height = 0;
            getDisplayDimensions(&width, &height);

            if (surface && surface->metaCast("IOSurface") &&
                !surfaces[1] && !surfaces[2] && !surfaces[3] &&
                native_legacy_single_layer_state(word(kRequestMasks), word(kRequestMasks + 4), word(kRequestMasks + 8))) {
                reason = 3;
                bool rectsOk = true;
                const unsigned rectOffsets[] = {kRequestRect0, kRequestRect1};
                for (unsigned off : rectOffsets) {
                    uint32_t rect[4] = {};
                    memcpy(rect, bytes + off, sizeof(rect));
                    rectsOk = rectsOk && rect[0] == 0 && rect[1] == 0 && rect[2] == width && rect[3] == height;
                }
                bool optsOk = true;
                for (unsigned off = kRequestOptions; off <= kRequestOptions + 8; off += 4) {
                    optsOk = optsOk && word(off) == 0;
                }
                if (width && height && rectsOk && optsOk &&
                    word(kRequestTransform) == 0 &&
                    word(kRequestDims) == width && word(kRequestDims + 4) == height) {
                    reason = 4;
                    IOMemoryDescriptor *memory = native_legacy_surface_descriptor(surface);
                    const uint32_t fmt = native_legacy_surface_format(surface);
                    const uint32_t planes = native_legacy_surface_planes(surface);
                    const uint64_t stride = native_legacy_surface_stride(surface);
                    if (native_legacy_surface_width(surface) >= width &&
                        native_legacy_surface_height(surface) >= height &&
                        (extIsBgra(fmt, planes) || extIsHalf(fmt, planes)) &&
                        memory && memory->metaCast("IOMemoryDescriptor") &&
                        stride >= static_cast<uint64_t>(width) * (extIsHalf(fmt, planes) ? 8u : 4u) &&
                        tb710fu_gop_plane_span(native_legacy_surface_base_offset(surface), stride, height,
                                               memory->getLength(), nullptr, nullptr)) {
                        reason = 0;
                        accepted = true;
                    }
                }
            } else if (!surface) {
                // Blank screen swap
                bool optsOk = true;
                for (unsigned off = kRequestOptions; off <= kRequestOptions + 8; off += 4) {
                    optsOk = optsOk && word(off) == 0;
                }
                if (!surfaces[1] && !surfaces[2] && !surfaces[3] && width && height && optsOk &&
                    word(kRequestDims) == width && word(kRequestDims + 4) == height &&
                    native_legacy_blank_state(word(kRequestMasks), word(kRequestMasks + 4), word(kRequestMasks + 8))) {
                    reason = 0;
                    accepted = true;
                }
            }
        }

        if (accepted) {
            addValidated(request);
            addStat(5);
        } else {
            removeValidated(request);
            addStat(6);
            setStat(7, reason);
        }
        return accepted;
    }

    void kickSwapQueue() override {
        armVsync();
        if (kicking) { rekick = true; return; }
        kicking = true;
        do {
            rekick = false;
            kickOnce();
        } while (rekick && !transferred);
        kicking = false;
    }

    // Slot 470: the family gave up on a swap and cancels its queue. False: no timings to reprogram.
    bool cancelSwapsAfterTimeout() override {
        (void)dropInFlight();
        for (auto &entry : validated) entry = nullptr;
        return false;
    }

    IOReturn collectCompletionReports(uint32_t swapID, void *, uint32_t *, uint32_t) override {
        auto self = reinterpret_cast<unsigned char *>(this);
        const unsigned char *swap = nullptr;
        memcpy(&swap, self + kLegacyCurrentSwap, sizeof(swap));
        uint32_t dropped = 0;
        if (swap) memcpy(&dropped, swap + kRequestDropReasons, 4);
        if (!swap || dropped) return kIOReturnUnsupported;
        const uint64_t nowTs = mach_absolute_time();
        const uint64_t shownTs = (lastVsync && lastVsync <= nowTs && nowTs - lastVsync < vsyncInterval * 2ULL)
                                     ? lastVsync : nowTs;
        memcpy(self + kLegacySwapInfoTime, &shownTs, sizeof(shownTs));
        SwapInfo &info = swapInfo[swapInfoWrite];
        info = {};
        info.swapID = swapID;
        memcpy(&info.words[0], self + kLegacySwapInfoTime, 8);
        memcpy(&info.words[2], swap + kRequestSwapInfoA, 8);
        uint32_t second = 0;
        memcpy(&second, swap + kRequestSwapInfoB, 4);
        info.words[3] = second;
        void *relbufHead = nullptr;
        memcpy(&relbufHead, self + kRelbufClientsOffset, sizeof(relbufHead));
        if (relbufHead && swapID) {
            (void)native_legacy_relbufinfo_notify_dispatch(this, swapID, shownTs, shownTs);
        }
        uint16_t held = 0;
        memcpy(&held, self + kLegacySwapInfoHeld, 2);
        if (held) {
            swapInfoWrite = (swapInfoWrite + 1) % kSwapInfoRing;
            return kIOReturnSuccess;
        }
        for (; swapInfoRead != swapInfoWrite; swapInfoRead = (swapInfoRead + 1) % kSwapInfoRing) {
            native_legacy_swap_info_dispatch(this, &swapInfo[swapInfoRead]);
        }
        native_legacy_swap_info_dispatch(this, &info);
        return kIOReturnSuccess;
    }

    IOReturn doSwapInfoNotify(void *request, const void *blob) override {
        auto r = static_cast<unsigned char *>(request);
        auto info = static_cast<const SwapInfo *>(blob);
        uint32_t mask = 0;
        memcpy(&mask, r + kNotifyMask, 4);
        uint64_t last = 0;
        memcpy(&last, r + kNotifyLastTime, 8);
        io_user_reference_t args[12] = {mask, info->swapID};
        unsigned count = 2;
        for (unsigned word = 0; word < 5; ++word) {
            if (!((mask >> word) & 1u)) continue;
            const uint64_t value = (word == 1) ? (info->words[0] - last) : info->words[word];
            const unsigned need = (mask >> 31) ? 2u : 1u;
            if (count + need > 12) continue;
            if (need == 2) {
                args[count++] = static_cast<uint32_t>(value);
                args[count++] = value >> 32;
            } else {
                args[count++] = value;
            }
        }
        memcpy(r + kNotifyLastTime, &info->words[0], 8);
        return extSendAsyncResult(reinterpret_cast<io_user_reference_t *>(r + kNotifyAsyncReference),
                                  kIOReturnSuccess, args, count, kIOUserNotifyOptionCanDrop);
    }

    IOReturn setNotifyTagMaskGated(uint32_t type, void *request, uint32_t mask) override {
        if (type != 3) return kIOReturnBadArgument;
        memcpy(static_cast<unsigned char *>(request) + kNotifyMask, &mask, 4);
        return kIOReturnSuccess;
    }

    IOReturn getDotPitch(uint32_t *pitch) override {
        if (!pitch) return kIOReturnBadArgument;
        uint8_t wCm = 0, hCm = 0;
        tb710fu_dp_get_identity(nullptr, nullptr, &wCm, &hCm, nullptr);
        if (wCm && activeWidth) {
            *pitch = (activeWidth * 254u + wCm * 50u) / (wCm * 100u);
            return kIOReturnSuccess;
        }
        *pitch = 96;
        return kIOReturnSuccess;
    }

    IOReturn supportedFrameInfo(uint32_t, uint32_t *count, char *key, uint32_t *mask) override {
        if (!count || !key || !mask) return kIOReturnBadArgument;
        *count = 0;
        *mask = 0;
        bzero(key, 64);
        return kIOReturnUnsupported;
    }

    bool finfoSupportIOSharedQueue() override { return false; }
    IOReturn factoryPortal(void *, task_t) override { return kIOReturnUnsupported; }
    IOReturn executeFactoryConfigurations() override { return kIOReturnUnsupported; }
    IOReturn setFrameInfoNotificationState(void *, bool) override { return kIOReturnSuccess; }
    IOReturn notifyCrcReady(uint32_t) override { return kIOReturnSuccess; }
    IOReturn setDisplayDevice(uint32_t) override { return kIOReturnSuccess; }
    // This pipeline has no colour blocks: refuse, so the compositor applies its own.
    IOReturn setGammaTable(void *) override { return kIOReturnUnsupported; }
    IOReturn setColorRemapMode(uint32_t mode) override { colorRemapMode = mode; return kIOReturnSuccess; }
    IOReturn getColorRemapMode(uint32_t *mode) override {
        if (!mode) return kIOReturnBadArgument;
        *mode = colorRemapMode;
        return kIOReturnSuccess;
    }
    IOReturn swapSetColorMatrix(void *m, uint32_t, uint32_t) override {
        return m ? kIOReturnUnsupported : kIOReturnSuccess;
    }

#define LEAF(n) __attribute__((noreturn, noinline)) void opaque##n() override { \
        native_legacy_backend_guard(n, this, __builtin_return_address(0)); }
    NATIVE_LEGACY_LEAVES(LEAF)
#undef LEAF
};

// Bound to the live IOMobileFramebufferLegacy class at boot, as NativeLegacyDisplay is.
Tb710fuExternalDisplay::MetaClass Tb710fuExternalDisplay::gMetaClass;
const OSMetaClass * const Tb710fuExternalDisplay::metaClass = &Tb710fuExternalDisplay::gMetaClass;
const OSMetaClass * const Tb710fuExternalDisplay::superClass = &IOService::gMetaClass;
Tb710fuExternalDisplay::Tb710fuExternalDisplay(const OSMetaClass *meta) : IOMobileFramebufferLegacy(meta) {}
Tb710fuExternalDisplay::~Tb710fuExternalDisplay() {}
const OSMetaClass *Tb710fuExternalDisplay::getMetaClass() const { return &gMetaClass; }
extern "C" const OSMetaClass *native_tb710fu_legacy_parent(void);
Tb710fuExternalDisplay::MetaClass::MetaClass()
    : OSMetaClass("Tb710fuExternalDisplay", native_tb710fu_legacy_parent(), sizeof(Tb710fuExternalDisplay)) {}
OSDefineBasicStructors(Tb710fuExternalDisplay, IOMobileFramebufferLegacy)
OSDefineOperatorMethods(Tb710fuExternalDisplay)

extern "C" {
IOService *tb710fu_ext_display_allocate(void) {
    Tb710fuExternalDisplay *display = new Tb710fuExternalDisplay;
    if (display) native_tb710fu_gop_adopt_external(display);
    return display;
}

void tb710fu_ext_display_stats(uint32_t out[12]) {
    for (unsigned i = 0; i < 12; ++i) out[i] = __atomic_load_n(&gExtStats[i], __ATOMIC_RELAXED);
}
}
