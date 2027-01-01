"""Failed Start has no matching Stop. Exercise the real service and timer decision."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

AUDIO = Path(__file__).resolve().parents[1] / "package" / "Tb710fuAudio"


def part(file, first, last):
    src = (AUDIO / file).read_text(encoding="utf-8")
    pos = src.index(first)
    return src[pos:src.index(last, pos)]


class StartFailure(unittest.TestCase):
    def test_rejected_start_does_not_pin_active_tick(self):
        driver = "Tb710fuAudio.cpp"
        code = "\n".join([
            r"""
#include <cassert>
#include "Tb710fuAudioEngine.h"
static bool stateHeld, ringHeld, dark;
static void IOLockLock(bool *p) { assert(!*p && !ringHeld); *p = true; }
static void IOLockUnlock(bool *p) { assert(*p && !ringHeld); *p = false; }
static void IOSimpleLockLock(bool *p) { assert(stateHeld && !*p); *p = true; }
static void IOSimpleLockUnlock(bool *p) { assert(stateHeld && *p); *p = false; }
static bool tb710fu_backlight_is_off() { return dark; }
struct Timer {
    uint32_t delay = 0;
    volatile uint32_t *drop = nullptr;
    void setTimeoutMS(unsigned ms) {
        assert(stateHeld && !ringHeld);
        if (drop) { ++*drop; drop = nullptr; }
        delay = ms;
    }
};
""",
            part("Tb710fuAudioService.h", "static constexpr uint32_t kTickMs", "static constexpr uint32_t kRing"),
            part("Tb710fuAudioEngine.c", "void tb710fu_graph_retire_reads(", "/* ARM Device mappings"),
            r"""
using IOTimerEventSource = Timer;
uint32_t audioIdleArms;
struct Tb710fuAudioDevice {
    bool idleArmed = false, inbox = false;
    unsigned stage = Tb710fuAudioStreaming;
    void startActiveTick();
    void scheduleTick(IOTimerEventSource *);
    Tb710fuAudioGraph graph{};
    Tb710fuAudioSharedHeader header{}, *sharedHeader = &header;
    bool *stateLock = &stateHeld, *ringLock = &ringHeld, link = true;
    unsigned streamMask = 0, ringCount = 0, ampEnableAttempts = 5;
    unsigned ampEnableAfterUs = 1, micHwOk = 0, micHwInitDone = 1;
    volatile uint32_t linkEpoch = 1, linkUp = 1;
    uint32_t graphLinkEpoch = 1;
    Timer timer, *tick = &timer;
    bool linkReady();
    int startStop(uint32_t, uint32_t);
    void rearm() {
        IOLockLock(stateLock);
        scheduleTick(tick);
        IOLockUnlock(stateLock);
    }
};
""",
            part(driver, "void Tb710fuAudioDevice::scheduleTick(", "void Tb710fuAudioDevice::tickOnce("),
            part(driver, "bool Tb710fuAudioDevice::linkReady(", "int Tb710fuAudioDevice::pushPacket("),
            part("Tb710fuAudioService.cpp", "int Tb710fuAudioDevice::startStop(", "int Tb710fuAudioDevice::commitPlayback("),
            r"""
int main() {
    for (unsigned mask = 1; mask <= 3; ++mask) {
        Tb710fuAudioDevice d;
        d.header.captured = 7;
        d.header.fetched = 2;
        d.graph.step = Tb710fuGraphSpfProbe;
        assert(d.startStop(mask, 1) != 0 && !stateHeld);
        assert(!d.streamMask && !d.timer.delay);
        assert(d.ampEnableAttempts == 5 && d.header.fetched == 2 && d.micHwInitDone);
        d.graph.step = Tb710fuGraphRunning;
        for (int off = 0; off < 2; ++off) {
            dark = off;
            d.rearm();
            assert(!stateHeld && d.timer.delay == (dark ? 500u : 100u));
        }
        d.ringCount = 1;
        d.rearm();
        assert(d.timer.delay == kTickMs);
        d.ringCount = 0;
        assert(!d.startStop(mask, 1) && d.streamMask == mask && d.timer.delay == kTickMs);
        d.linkUp = 0;
        assert(d.startStop(mask, 0) && !d.streamMask && !stateHeld);
    }
    Tb710fuAudioDevice d;
    d.graph.step = Tb710fuGraphRunning;
    assert(!d.startStop(1, 1));
    d.timer.drop = &d.linkEpoch;
    assert(d.startStop(2, 1) && !d.timer.drop && d.streamMask == 1);
    assert(d.startStop(1, 0) && !d.streamMask && !stateHeld);
}
"""])
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp) / "audio-start.cpp"
            file.write_text(code, encoding="utf-8")
            out = file.with_suffix(".exe")
            subprocess.run([*shlex.split(os.environ.get("CXX", "c++")),
                            *shlex.split(os.environ.get("CXXFLAGS", "")),
                            "-std=c++17", "-I", str(AUDIO), str(file), "-o", str(out)], check=True)
            subprocess.run([str(out)], check=True)


if __name__ == "__main__":
    unittest.main()
