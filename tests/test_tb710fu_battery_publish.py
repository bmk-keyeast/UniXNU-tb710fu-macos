"""Replay battery publication with the real PMIC snapshot and host IOKit stand-ins."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest


POWER = Path(__file__).resolve().parents[1] / "package/Tb710fuPower"


class BatteryPublication(unittest.TestCase):
    def test_cdc_detach_after_empty_notification(self):
        """Revoke on notify, re-read once at idle, and still await the actual ACK."""
        source = (POWER / "Tb710fuBattery.cpp").read_text(encoding="utf-8")
        model = Path(__file__).with_name("tb710fu_ucsi_test.cpp").read_text(encoding="utf-8")
        code = r"""
#include "QcomUcsi.h"
#include "CdcUsbPower.h"
#include <cassert>
#include <vector>
""" + model[model.index("struct Ppm {"):model.index("static void run(")] + r"""
struct Port {
    bool wasUp=true, ucsiEnabled=true, usbNotice=false;
    bool cdcStatusFresh=true, cdcInputOffline=true, cdcRechecked=false, hint=false;
    uint32_t cdcRechecks=0, ucsiPending=0;
""" + source[source.index("    enum CdcAckStage"):source.index("    unsigned usbMv =")] + r"""
    QcomUcsi ucsi{};
    Ppm ppm{};
    struct { bool usb_source=false, usb_detached=true; } bm;
    Port *ucsiTimer=this;
    int link=1, pumps=0;
    void (*tb710fu_otg_ucsi_update)(int,int,int,uint32_t)=nullptr;
    void setTimeoutMS(unsigned ms) { assert(ms==5000 || ms==ucsi_poll_delay(&ucsi)); }
    void cancelTimeout() {}
    void reportPd() {}
    void reportUcsi() { updateCdcHint(); }
    void tb710fu_battmgr_usb_changed(void *) {}
    void invalidateInput() { cdcInputOffline=false; }
    void pump() { ++pumps; }
    void tb710fu_cdc_detached_hint(int value) { hint=value; }
    int tb710fu_power_link_send(int,const uint8_t *p,uint32_t n) {
        assert(!ucsiPending && n>=12);
        if (ucsi_get32(p+8)==kUcsiOpWrite) ppm.write(ucsi_get32(p+12+kUcsiOffControl));
        return 0;
    }
""" + source[source.index("    void updateCdcHint()"):source.index("    void reportUcsi()")] + \
            source[source.index("    void sendUcsi("):source.index("    static void ucsiAction(")] + r"""
    void notify(unsigned type=1) {
        const uint32_t a[]={QCOM_UCSI_OWNER,type,kUcsiOpNotify};
        receiveUcsi(reinterpret_cast<const uint8_t *>(a),sizeof(a));
        assert(!hint);
    }
    void reply(bool rejected=false) {
        if (ucsiPending==kUcsiOpWrite) {
            const uint32_t a[]={QCOM_UCSI_OWNER,1,kUcsiOpWrite,rejected?1u:0u};
            receiveUcsi(reinterpret_cast<const uint8_t *>(a),sizeof(a));
        } else {
            assert(ucsiPending==kUcsiOpRead && !rejected);
            uint8_t data[QCOM_UCSI_MAX_MESSAGE];
            auto n=ppm.readAnswer(data);
            receiveUcsi(data,n);
        }
    }
    void start(unsigned bytes) {
        ppm.buffer=ucsi.buffer_bytes=bytes;
        ppm.rdo=0;
        ucsi.status_reads=16; ucsi.status_valid=1; ucsi.state=kUcsiReady;
        updateCdcHint(); assert(hint);
        notify(); reply();
        assert(!hint && !cdcStatusFresh && ucsi_idle_detached(&ucsi));
    }
    void beginAck(unsigned bytes) {
        start(bytes);
        ucsi.status_reads=23;
        recheckCdc(true,kCdcPollNeedProof);
        reply(); reply();
        assert(!hint && cdcStatusFresh && ucsi.status_reads==24);
        assert(ucsiPending==kUcsiOpWrite && ppm.last==kUcsiAckCommand);
    }
};
static void checkAckOrder(unsigned bytes) {
    Port p; p.beginAck(bytes);
    p.notify(2);
    assert(!p.cdcStatusFresh && p.cdcAckWriteNotices==1);
    p.reply(); assert(!p.hint && p.ucsiPending==kUcsiOpRead);
    p.reply();
    assert(p.hint && p.cdcStatusFresh && p.cdcAckRestores==1 && !p.pumps);
    assert(p.ucsi.status_reads==24 && p.cdcRechecks==1 && p.ppm.log.size()==2);
    p.notify(2); p.reply(); // A later, idle copy of that ACK grants no credit.
    assert(!p.hint && !p.cdcStatusFresh && p.cdcReadyNotices==1 && p.cdcAckRestores==1);

    Port late; late.beginAck(bytes);
    late.reply(); late.notify(2); late.reply(); // A read already issued can be stale.
    assert(!late.hint && !late.cdcStatusFresh && late.cdcAckReadNotices==1 && !late.cdcAckRestores);

    Port plug; plug.beginAck(bytes); plug.notify(2);
    plug.ppm.pending=2; plug.ppm.status=1u<<19;
    plug.reply(); plug.reply();
    assert(!plug.hint && !plug.cdcAckRestores && plug.ppm.last==kUcsiStatus);
    plug.reply(); plug.reply(); plug.reply(); plug.reply();
    assert(!plug.hint && plug.ucsi.connected && plug.pumps==1 && plug.ppm.last==kUcsiAckChange);

    Port rejected; rejected.beginAck(bytes); rejected.notify(2); rejected.reply(true);
    assert(!rejected.hint && !rejected.cdcAckRestores && rejected.ucsi.pdo_quarantined);
    enum Fault { WrongType, Duplicate, UsbEvent, InputOnline, Unknown, Quarantined, Empty,
                 Error, Command, Busy, OtherConnector, Payload, Width, Version, Connected,
                 Unmatched, SecondNotice, ReadRefused, FaultCount };
    for (unsigned fail=0; fail<FaultCount; ++fail) {
        Port q; q.beginAck(bytes); q.notify(fail==WrongType ? 1u : 2u);
        if (fail==Duplicate) q.notify(2);
        q.reply();
        switch (fail) {
        case UsbEvent: q.usbNotice=true; break;
        case InputOnline: q.cdcInputOffline=false; break;
        case Unknown: q.ucsi.status_valid=false; break;
        case Quarantined: q.ucsi.pdo_quarantined=true; break;
        case Empty: q.ppm.cci=0; break;
        case Error: q.ppm.cci|=kUcsiCciError; break;
        case Command: q.ppm.cci|=kUcsiCciCommandComplete; break;
        case Busy: q.ppm.cci|=kUcsiCciBusy; break;
        case OtherConnector: q.ppm.cci|=4u; break;
        case Payload: q.ppm.cci|=4u<<8; break;
        case Width: q.ppm.buffer=bytes==48 ? QCOM_UCSI_V2_BUFFER : 48; break;
        case Version: ++q.ucsi.version; break;
        case Connected: q.ucsi.connected=1; break;
        case Unmatched: {
            const uint32_t stale[]={QCOM_UCSI_OWNER,1,kUcsiOpWrite,0};
            q.receiveUcsi(reinterpret_cast<const uint8_t *>(stale),sizeof(stale));
            assert(q.ucsiPending==kUcsiOpRead);
            break;
        }
        case SecondNotice: q.notify(2); break;
        case ReadRefused: {
            uint8_t data[QCOM_UCSI_MAX_MESSAGE];
            const uint32_t n=q.ppm.readAnswer(data);
            ucsi_put32(data+n-4,1);
            q.receiveUcsi(data,n);
            assert(!q.hint && q.ucsi.pdo_quarantined && !q.cdcAckRestores);
            continue;
        }
        }
        q.reply();
        assert(!q.hint && !q.cdcAckRestores);
    }
}
int main() {
    for (unsigned mask = 0; mask < 64; ++mask) {
        Port gate;
        gate.ucsi.status_reads = 1;
        gate.ucsi.status_valid = 1;
        gate.ucsi.state = kUcsiReady;
        gate.wasUp = !(mask & 1);
        gate.ucsiEnabled = !(mask & 2);
        gate.ucsiPending = mask & 4;
        gate.usbNotice = mask & 8;
        gate.cdcStatusFresh = !(mask & 16);
        gate.cdcInputOffline = !(mask & 32);
        gate.updateCdcHint();
        assert(gate.hint == !mask);
    }
    for (auto bytes : {48u, unsigned(QCOM_UCSI_V2_BUFFER)}) {
        Port p; p.start(bytes);
        for (unsigned i=0; i<=kCdcPollNoPanel; ++i)
            if (i!=kCdcPollNeedProof) p.recheckCdc(true,i);
        p.recheckCdc(false,kCdcPollNeedProof);
        p.usbNotice=true; p.recheckCdc(true,kCdcPollNeedProof); p.usbNotice=false;
        p.ucsi.pdo_quarantined=true; p.recheckCdc(true,kCdcPollNeedProof); p.ucsi.pdo_quarantined=false;
        p.notify(); p.recheckCdc(true,kCdcPollNeedProof); p.reply();
        assert(!p.cdcRechecks && p.ppm.log.empty() && !p.hint);
        p.recheckCdc(true,kCdcPollNeedProof);
        assert(p.cdcRechecks==1 && p.ppm.last==kUcsiStatus && !p.hint);
        p.reply(); p.reply();
        assert(!p.hint && p.ppm.last==kUcsiAckCommand && p.ucsi.status_reads==17);
        p.reply(); p.reply();
        assert(!p.pumps && p.hint && p.ppm.log.size()==2);
        for (unsigned i=0; i<40; ++i) {
            p.notify(); p.reply(); p.recheckCdc(true,kCdcPollNeedProof);
        }
        assert(!p.hint && p.cdcRechecks==1 && p.ppm.log.size()==2);
        p.ppm.pending=2; p.notify(); p.reply(); p.reply(); p.reply(); p.reply(); p.reply();
        assert(p.pumps==1 && p.ppm.last==kUcsiAckChange && !p.cdcRechecked);
        Port reject; reject.start(bytes);
        reject.recheckCdc(true,kCdcPollNeedProof); reject.reply(true);
        reject.recheckCdc(true,kCdcPollNeedProof);
        assert(!reject.hint && reject.cdcRechecks==1 && !reject.ucsiPending);
        Port plugged; plugged.start(bytes); plugged.ppm.status=1u<<19;
        plugged.recheckCdc(true,kCdcPollNeedProof);
        plugged.reply(); plugged.reply(); plugged.reply(); plugged.reply();
        assert(!plugged.hint && plugged.ucsi.connected && plugged.pumps==1);
        checkAckOrder(bytes);
    }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "cdc_notice.cpp"
            cpp.write_text(code, encoding="utf-8")
            exe = cpp.with_suffix(".exe")
            cxx = shlex.split(os.getenv("CXX", "c++")) + shlex.split(os.getenv("CXXFLAGS", ""))
            subprocess.run([*cxx, "-std=c++17", "-UNDEBUG", "-I", str(POWER), "-I",
                            str(POWER.parent / "Tb710fuUsbCdc"), str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=10)

    def test_power_cycle_clock(self):
        """Replay the actual GET sequence, a sleep, queued refresh and stale USB fallback."""
        source = (POWER / "Tb710fuBattery.cpp").read_text(encoding="utf-8")

        def part(a, b):
            start = source.index(a)
            return source[start:source.index(b, start)]

        code = r"""
#include "Tb710fuBattmgr.h"
#include "QcomUcsi.h"
#include <cassert>
#include <cstring>
uint64_t wall = 10000000000ull, up = 9000000000ull;
uint64_t mach_continuous_time() { return wall; }
uint64_t mach_absolute_time() { return up; }
void absolutetime_to_nanoseconds(uint64_t ticks, uint64_t *ns) { *ns = ticks; }
""" + part("bool hasSampleFields(", "// One line per boot") + r"""
uint32_t tb710fu_cdc_usb_session() { return 0; }
constexpr unsigned kRequestMs = 2000;
uint32_t sent[6];
int tb710fu_power_link_send(int, const uint8_t *data, uint32_t n) {
    assert(n == sizeof(sent));
    memcpy(sent, data, n);
    return 0;
}
struct Mock {
    bool wasUp = true, autoSdp = false;
    QcomUcsi ucsi{};
    bool ucsiEnabled = true, usbNotice = false, cdcStatusFresh = true, cdcInputOffline = true;
    uint32_t ucsiPending = 0;
    bool detached = false;
    void tb710fu_cdc_detached_hint(int hint) { detached = hint != 0; }
    int link = 1;
    unsigned native_battery_stats[16]{};
    Tb710fuBattmgr bm{};
    PowerCycleClock cycleClock{};
    Mock *request = this;
    uint64_t seal = 0, pair = 0;
    void setTimeoutMS(unsigned n) { assert(n == kRequestMs); }
    void setProperty(const char *name, uint64_t value, unsigned width) {
        assert(width == 64);
        if (!strcmp(name, "Tb710fuPowerSampleContinuousMs")) seal = value;
        else { assert(!strcmp(name, "Tb710fuPowerSampleAwakeMs")); pair = value; }
    }
""" + part("    void pump()", "    void reportUcsi()") + part(
            "    void publish() {", "        const uint32_t cdcPhase =") + r"""
        (void)coherent;
""" + part("        uint64_t continuousNs = 0, awakeNs = 0;", "    void counters()") + r"""
    bool cycle(uint64_t sleep, unsigned missed = BmFields) {
        const auto count = bm.cycles_done;
        const auto begin = wall;
        while (bm.cycles_done == count) {
            pump();
            assert(bm.in_flight && cycleClock.continuous == begin);
            const unsigned id = bm.cursor;
            if (id == BmCharge) {
                tb710fu_battmgr_refresh(&bm, 0);
                wall += sleep;
                pump(); // queued cycle must not replace the phase start
                assert(cycleClock.continuous == begin);
            }
            if (id == missed) {
                wall += 2000000000ull; up += 2000000000ull;
                tb710fu_battmgr_timeout(&bm);
                continue;
            }
            wall += 1000000; up += 1000000;
            uint32_t value = id == BmStatus ? 2 : id == BmUsbOnline ? 0 :
                             id == BmCapacity ? 4200 : id == BmCharge ? 3400000 : 1;
            const uint32_t reply[] = {sent[0], sent[1], sent[2], sent[4], value, 0};
            const int result = tb710fu_battmgr_receive(&bm, (const uint8_t *)reply, sizeof(reply));
            assert(result == BmAnswer || result == BmCycleDone);
        }
        publish();
        assert(!cycleClock.continuous && pair == up / 1000000);
        return seal != 0;
    }
};
int main() {
    Mock m;
    m.updateCdcHint();
    assert(!m.detached);
    m.ucsi.status_reads = 83; // pl560 UCSI ready, unplugged on battery
    m.ucsi.status_valid = 1;
    m.ucsi.state = kUcsiReady;
    for (unsigned mask = 0; mask < 64; ++mask) {
        m.wasUp = !(mask & 1);
        m.ucsiEnabled = !(mask & 2);
        m.ucsiPending = mask & 4;
        m.usbNotice = mask & 8;
        m.cdcStatusFresh = !(mask & 16);
        m.cdcInputOffline = !(mask & 32);
        m.updateCdcHint();
        assert(m.detached == !mask);
    }
    m.wasUp = true;
    tb710fu_battmgr_init(&m.bm);
    tb710fu_battmgr_refresh(&m.bm, 1);
    assert(m.cycle(0));
    assert(!m.cycle(30000000000ull));
    assert(m.cycle(0));
    assert(m.cycle(2000000));
    assert(!m.cycle(2000001));
    assert(!m.cycle(0, BmUsbOnline));
    assert(!m.cycle(0, BmStatus));
    assert(!m.cycle(0, BmCapacity));
    assert(!m.cycle(0, BmPresent));
    assert(m.cycle(0));
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "clock.cpp"
            cpp.write_text(code, encoding="utf-8")
            exe = cpp.with_suffix(".exe")
            codec = cpp.with_suffix(".o")
            cc = shlex.split(os.getenv("CC", "cc")) + shlex.split(os.getenv("CFLAGS", ""))
            cxx = shlex.split(os.getenv("CXX", "c++")) + shlex.split(os.getenv("CXXFLAGS", ""))
            subprocess.run([*cc, "-std=c11", "-c", str(POWER / "Tb710fuBattmgr.c"), "-o", str(codec)], check=True)
            subprocess.run([*cxx, "-std=c++17", "-UNDEBUG", "-I", str(POWER), str(cpp), str(codec),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_battery_data_snapshot(self):
        source = (POWER / "Tb710fuBattery.cpp").read_text(encoding="utf-8")
        codec = (POWER / "Tb710fuBattmgr.c").read_text(encoding="utf-8")
        validity = codec.split("static int valid_capacity(", 1)[1].split("}", 1)[0]
        snapshot = "static int valid_capacity(" + validity + "}\n"
        snapshot += codec[codec.index("void tb710fu_battmgr_snapshot("):]
        publish = source.split("void publish() {", 1)[1].split("void counters()", 1)[0]
        helpers = source[source.index("    AppleSmartBatteryPack *pack ="):]
        helpers, reset = helpers.split("void resetBatteryLink() {", 1)
        reset = reset.split("tb710fu_battmgr_init(&bm);", 1)[0]
        # Exercise the capacity setters together, before adapter handling and updateStatus.
        start = publish.index("if (s.temperature_valid)")
        end = publish.index("OSDictionary *adapter", start)
        capacity = publish[publish.index("if (s.charge_known) {"):publish.index("if (s.charge_known ||")]
        self.assertLess(end, publish.index("updateStatus();"))
        replay = r"""
#include "Tb710fuBattmgr.h"
#include <cstdio>
#include <map>
#include <cassert>
#include <string>
@SNAPSHOT@
using Values = std::map<std::string, int>;
struct OSNumber {
    int value;
    static inline bool failOnce;
    static OSNumber *withNumber(unsigned long long n, int) {
        if (failOnce) { failOnce = false; return nullptr; }
        return new OSNumber{int(n)};
    }
    void release() { delete this; }
};
struct OSSymbol {
    const char *name;
    static const OSSymbol *withCString(const char *s) { return new OSSymbol{s}; }
    void release() const { delete this; }
};
#define OSSafeReleaseNULL(p) do { if (p) (p)->release(); (p) = nullptr; } while (0)
struct OSString {
    std::string value;
    static OSString *withCString(const char *s) { return new OSString{s}; }
    void release() { delete this; }
};
struct OSDictionary {
    Values fields;
    std::string label;
    static inline bool fail;
    static OSDictionary *withCapacity(unsigned) { return fail ? nullptr : new OSDictionary; }
    void setObject(const char *k, OSNumber *n) { fields[k] = n->value; }
    void setObject(const char *k, OSString *s) { assert(std::string(k) == "Serial"); label = s->value; }
    bool getObject(const std::string &k) { return k == "Serial" ? !label.empty() : fields.count(k); }
    void release() { delete this; }
};
constexpr int kIOServiceSynchronous = 1;
#define OSTypeAlloc(T) new T
struct Service {
    Values data, ids;
    void *parent = nullptr;
    unsigned registrations = 0;
    bool init() { return true; }
    bool setProperty(const char *k, uint64_t v, int bits) {
        assert(bits == 32); ids[k] = int(v); return true;
    }
    bool setProperty(const char *k, OSDictionary *d) {
        assert(std::string(k) == "BatteryData" && d->label == "TB710FU-BAT0");
        data = d->fields; return true;
    }
    void removeProperty(const char *) { data.clear(); }
    bool attach(void *p) { parent = p; return true; }
    void detach(void *p) { assert(parent == p); parent = nullptr; }
    void registerService(int) { assert(parent && !data.empty()); ++registrations; }
    void release() { delete this; }
};
struct AppleSmartBatteryPack : Service {};
struct AppleSmartBatteryBank : Service {};
struct Power {
    Tb710fuBattmgr bm{};
    Values data, staged, top;
    std::map<std::string, uint64_t> diagnostics;
    uint32_t waits = UINT32_MAX;
    uint32_t tb710fu_cdc_dark_waits() const { return waits; }
    bool setProperty(const char *key, uint64_t value, unsigned bits) {
        assert(bits == 32 && value <= UINT32_MAX);
        diagnostics[key] = value;
        return true;
    }
    unsigned percent = 101, maximum = 0, capacityUpdates = 0;
    int native_battery_stats[2] = {};
    void setCurrentCapacity(unsigned value) { percent = value; ++capacityUpdates; }
    void setMaxCapacity(unsigned value) { maximum = value; }
    bool hasData = false;
    Power *properties = this;
    void removeObject(const std::string &k) { if (k == "BatteryData") { staged.clear(); hasData = false; } }
    void removeProperty(const std::string &k) { if (k == "BatteryData") data.clear(); }
    void number(const char *k, int v) { top[k] = v; }
    void optionalReading(const char *k, int v) { if (v < 0) top.erase(k); else top[k] = v; }
    void setPSProperty(const OSSymbol *k, OSString *s) {
        assert(std::string(k->name) == "Serial" && s->value == "TB710FU-BAT0");
    }
    void setPSProperty(const OSSymbol *key, OSDictionary *dict) {
        if (std::string(key->name) == "BatteryData") { staged = dict->fields; hasData = true; }
    }
    @HELPERS@
    void loseLink() { @RESET@ }
    void publish() {
        Tb710fuBatterySnapshot s{};
        tb710fu_battmgr_snapshot(&bm, &s);
        @CAPACITY@
        @PUBLISH@
        if (hasData) data = staged;
    }
};
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "failed: %s\n", #x); return 1; } } while (0)
int main() {
    Power p;
    auto read = [&](unsigned field, int v) {
        p.bm.valid |= 1u << field;
        p.bm.value[field] = v;
    };
    read(BmDesign, 8860000); read(BmFull, 8860000); read(BmCycles, 106);
    read(BmCapacity, 7320); read(BmCharge, 6400123);
    p.bm.usb_session = 7;
    p.bm.limit_sets = 2;
    p.bm.limit_tries = 3;
    p.bm.limit_result = -1;
    p.publish();
    CHECK(p.diagnostics.at("Tb710fuCdcDarkWaits") == UINT32_MAX);
    CHECK(p.diagnostics.at("Tb710fuUsbSession") == 7);
    CHECK(p.diagnostics.at("Tb710fuUsbLimitSets") == 2);
    CHECK(p.diagnostics.at("Tb710fuUsbLimitTries") == 3);
    CHECK(p.diagnostics.at("Tb710fuUsbLimitResult") == UINT32_MAX);
    Values expected = {{"DesignCapacity", 8860}, {"FullChargeCapacity", 8860},
        {"MaxCapacity", 8860}, {"NominalChargeCapacity", 8860}, {"AppleRawMaxCapacity", 8860},
        {"RemainingCapacity", 6400}, {"AppleRawCurrentCapacity", 6400},
        {"StateOfCharge", 73}, {"CycleCount", 106}};
    CHECK(p.data == expected);
    CHECK(p.pack && p.bank && p.pack->parent == &p && p.bank->parent == p.pack);
    CHECK(p.pack->ids.at("BankCount") == 1 && !p.pack->ids.at("ID") && !p.bank->ids.at("ID"));
    CHECK(p.pack->data == expected && p.bank->data == expected);
    CHECK(p.top.at("AppleRawMaxCapacity") == 8860);
    CHECK(p.percent == 73 && p.maximum == 100);
    const unsigned before = p.capacityUpdates;
    p.bm.valid &= ~(1u << BmCapacity);
    p.bm.limit_result = 0;
    p.waits = 0;
    p.publish();
    CHECK(p.diagnostics.at("Tb710fuCdcDarkWaits") == 0);
    CHECK(p.diagnostics.at("Tb710fuUsbLimitResult") == 0);
    CHECK(p.capacityUpdates == before && p.percent == 73 && !p.data.count("StateOfCharge"));
    read(BmCapacity, 7320);
    OSNumber::failOnce = true;
    p.publish();
    CHECK(p.data.size() == 8 && !p.data.count("DesignCapacity"));
    CHECK(p.data.at("FullChargeCapacity") == 8860);
    read(BmFull, 8130000); read(BmCycles, 0); read(BmCharge, 0); read(BmCapacity, 0);
    p.publish();
    expected["FullChargeCapacity"] = expected["MaxCapacity"] = 8130;
    expected["NominalChargeCapacity"] = expected["AppleRawMaxCapacity"] = 8130;
    expected["RemainingCapacity"] = expected["AppleRawCurrentCapacity"] = 0;
    expected["StateOfCharge"] = expected["CycleCount"] = 0;
    CHECK(!p.percent && p.capacityUpdates == before + 2);
    CHECK(p.data == expected);
    read(BmCurrent, INT32_MIN); read(BmCharge, INT32_MAX);
    read(BmCapacity, 10001); read(BmCycles, INT32_MAX);
    p.publish();
    CHECK(!p.data.count("AverageCurrent") && !p.data.count("RemainingCapacity"));
    CHECK(!p.data.count("StateOfCharge") && !p.data.count("CycleCount"));
    read(BmCurrent, 340000); read(BmTemperature, 2789);
    p.publish();
    CHECK(p.data.at("AverageCurrent") == -340 && p.data.at("InstantAmperage") == -340);
    CHECK(p.data.at("Temperature") == 2789 && p.data.at("VirtualTemperature") == 2789);
    CHECK(p.pack->data == p.data && p.bank->data == p.data);
    p.bm.valid = 1u << BmDesign;
    p.publish();
    CHECK((p.data == Values{{"DesignCapacity", 8860}}));
    read(BmDesign, 0); read(BmFull, -1000); read(BmCharge, -1); read(BmCycles, -1);
    read(BmCapacity, -1);
    p.publish();
    CHECK(p.data.empty());
    read(BmCapacity, 9999);
    p.publish();
    CHECK((p.data == Values{{"StateOfCharge", 100}}));
    p.bm.valid = 0;
    p.publish();
    CHECK(p.data.empty());
    read(BmPresent, 1); read(BmFull, 8100000);
    p.publish();
    CHECK(p.data.at("FullChargeCapacity") == 8100);
    read(BmPresent, 0);
    p.publish();
    CHECK(p.data.empty() && p.pack->data.empty() && p.bank->data.empty());
    read(BmPresent, 1);
    p.publish();
    CHECK(!p.data.empty());
    OSDictionary::fail = true;
    p.publish();
    CHECK(p.data.empty() && p.staged.empty());
    OSDictionary::fail = false;
    p.publish();
    CHECK(p.data.at("MaxCapacity") == 8100);
    p.loseLink();
    CHECK(!p.hasData && p.data.empty() && p.staged.empty());
    CHECK(p.pack->data.empty() && p.bank->data.empty());
    CHECK(p.pack->registrations == 1 && p.bank->registrations == 1);
    p.pack->release(); p.bank->release(); p.packLabel->release();
}
""".replace("@SNAPSHOT@", snapshot).replace("@HELPERS@", helpers)
        replay = replay.replace("@CAPACITY@", capacity)
        replay = replay.replace("@PUBLISH@", publish[start:end]).replace("@RESET@", reset)
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "battery.cpp"
            cpp.write_text(replay, encoding="utf-8")
            exe = cpp.with_suffix(".exe")
            cmd = shlex.split(os.getenv("CXX", "c++")) + shlex.split(os.getenv("CXXFLAGS", ""))
            subprocess.run([*cmd, "-std=c++17", "-I", str(POWER), str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
