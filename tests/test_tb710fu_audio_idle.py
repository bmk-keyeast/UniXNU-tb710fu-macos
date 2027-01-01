"""Exercise the audio driver's scheduling and GLINK callbacks without IOKit or DMA."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

AUDIO = Path(__file__).resolve().parents[1] / "package" / "Tb710fuAudio"


def part(file, start, end):
    code = (AUDIO / file).read_text(encoding="utf-8")
    i = code.index(start)
    return code[i:code.index(end, i)]


class AudioIdleTests(unittest.TestCase):
    def test_idle_inbox_and_stream_deadlines(self):
        driver = "Tb710fuAudio.cpp"
        service = "Tb710fuAudioService.cpp"
        # Keep the service's reservation/submit control flow, omit only the
        # hardware-specific copy/cache operations on the reserved period.
        code = "\n".join([
            r"""
#include <cassert>
#include <cstring>
#include "Tb710fuAudioEngine.h"
struct OSObject {};
using IOSimpleLock = bool;
bool ringHeld, stateHeld, dark, refuse;
unsigned signals, timers;
void (*atArm)();
void IOSimpleLockLock(bool *lock) { assert(!*lock); *lock = true; }
void IOSimpleLockUnlock(bool *lock) { assert(*lock); *lock = false; }
void IOLockLock(bool *lock) { assert(!ringHeld && !*lock); *lock = true; }
void IOLockUnlock(bool *lock) { assert(*lock); *lock = false; }
struct IOTimerEventSource {
    unsigned delay;
    void setTimeoutMS(unsigned ms) {
        assert(stateHeld && !ringHeld);
        if (atArm) { auto f = atArm; atArm = nullptr; f(); }
        ++timers;
        delay = ms;
    }
} timerSource;
struct IOInterruptEventSource {
    void interruptOccurred(void *, void *, int) { assert(!ringHeld); ++signals; }
} event;
uint32_t audioIdleArms, audioInboxWakes;
extern "C" bool tb710fu_backlight_is_off() { return dark; }
void tb710fu_graph_retire_reads(Tb710fuAudioGraph *) {}
int tb710fu_graph_period(const Tb710fuAudioGraph *, int, uint32_t *offset) {
    *offset = 0; return 0;
}
int tb710fu_graph_write(Tb710fuAudioGraph *g, uint64_t, uint32_t, uint64_t) {
    if (refuse) return -1;
    ++g->data_count;
    return 0;
}
""", part("Tb710fuAudioService.h", "static constexpr uint32_t kTickMs", "struct Tb710fuAudioBootOptions"),
            r"""
struct Tb710fuAudioDevice : OSObject {
    Tb710fuAudioGraph graph{};
    Tb710fuAudioSharedHeader header{}, *sharedHeader = &header;
    unsigned streamMask = 0, stage = Tb710fuAudioStreaming, ampEnableAttempts = 0;
    unsigned micHwOk = 0, micHwInitDone = 0;
    uint64_t ampEnableAfterUs = 0;
    bool link = true, playbackMap = true;
    bool *ringLock = &ringHeld, *stateLock = &stateHeld;
    unsigned linkUp = 1, linkEpoch = 0, graphLinkEpoch = 0;
    unsigned ringHead = 0, ringCount = 0;
    struct { uint32_t length; uint8_t data[kMessage]; } ring[kRing]{};
    bool idleArmed = false;
    IOTimerEventSource *tick = &timerSource;
    IOInterruptEventSource *inbox = &event;
    bool linkReady();
    uint64_t nowUs() { return 1; }
    static void linkState(void *, int);
    static void linkReceive(void *, const uint8_t *, uint32_t);
    static void onInbox(OSObject *, IOInterruptEventSource *, int);
    void scheduleTick(IOTimerEventSource *);
    void startActiveTick();
    int startStop(uint32_t, uint32_t);
    int commitPlayback(uint32_t);
    void tickOnce(IOTimerEventSource *sender) {
        IOLockLock(stateLock);
        // Simulate processing the queued packets/epoch on the workloop.
        if (graphLinkEpoch != linkEpoch) graph.step = Tb710fuGraphFailed;
        ringCount = 0;
        scheduleTick(sender);
        IOLockUnlock(stateLock);
    }
} device;
""", part(driver, "void Tb710fuAudioDevice::linkState(", "void Tb710fuAudioDevice::onTick("),
            part(driver, "bool Tb710fuAudioDevice::linkReady(", "int Tb710fuAudioDevice::pushPacket("),
            part(driver, "void Tb710fuAudioDevice::scheduleTick(", "void Tb710fuAudioDevice::tickOnce("),
            part(service, "int Tb710fuAudioDevice::startStop(", "    const uint32_t stagingOffset"),
            part(service, "    const int rc = tb710fu_graph_write(", "int Tb710fuAudioDevice::fetchCapture("),
            r"""
void receive() {
    const uint8_t packet[] = {1, 2};
    device.linkReceive(&device, packet, sizeof(packet));
}
int main() {
    auto &d = device;
    auto schedule = [&](unsigned expected) {
        IOLockLock(d.stateLock);
        d.scheduleTick(d.tick);
        IOLockUnlock(d.stateLock);
        assert(timerSource.delay == expected && !ringHeld);
    };
    d.graph.step = Tb710fuGraphSpfProbe;
    schedule(4);
    d.graph.step = Tb710fuGraphRunning;
    d.graph.handle = 1;
    d.graph.waiting = 1; schedule(4);
    d.graph.waiting = 0;
    d.graph.data_count = 1; schedule(4);
    d.graph.data_count = 0;
    receive(); // after drain but before publishing the idle decision
    schedule(4);
    assert(!signals && !d.idleArmed);
    d.ringCount = 0;
    atArm = receive; // callback while the workloop still owns stateLock
    schedule(2000);
    receive(); receive();
    assert(signals == 1 && d.ringCount == 3 && !d.idleArmed);
    assert(!d.startStop(1, 1) && timerSource.delay == 4);
    d.onInbox(&d, d.inbox, 1); // delayed notification must respect the new stream
    assert(timerSource.delay == 4 && !d.idleArmed && audioInboxWakes == 1);
    receive();
    assert(signals == 1);
    d.ringCount = 0;
    assert(!d.startStop(1, 0));
    dark = true;
    schedule(5000);
    d.linkState(&d, 1);
    assert(signals == 1 && d.idleArmed);
    assert(!d.startStop(2, 1) && timerSource.delay == 4 && !d.idleArmed);
    assert(!d.startStop(2, 0));
    schedule(5000);
    refuse = true;
    assert(d.commitPlayback(0) && d.idleArmed && timerSource.delay == 5000);
    refuse = false;
    assert(!d.commitPlayback(0) && !d.idleArmed && timerSource.delay == 4);
    unsigned before = timers;
    assert(!d.commitPlayback(1) && timers == before);
    schedule(4);
    d.graph.data_count = 0;
    d.graph.write_done = 2;
    d.ampEnableAttempts = 599; schedule(50);
    d.ampEnableAttempts = 600; schedule(5000);
    assert(d.idleArmed && audioIdleArms == 4);
    d.linkState(&d, 0);
    d.linkState(&d, 1);
    assert(d.linkEpoch == 1 && signals == 2);
    schedule(4); // epoch changed before the queued workloop action
    d.onInbox(&d, d.inbox, 1);
    assert(d.graph.step == Tb710fuGraphFailed && timerSource.delay == 500);
    d.graph.step = Tb710fuGraphRunning;
    d.graphLinkEpoch = d.linkEpoch;
    d.inbox = nullptr;
    schedule(500);
    dark = false; schedule(100);
    receive();
    assert(!d.idleArmed && signals == 2);

    // A rejected Start before ADSP readiness may be followed by client
    // death without a Stop. It must not leave capture or the fast tick on.
    d.inbox = &event;
    d.ringCount = 0;
    d.graph = {};
    d.graph.step = Tb710fuGraphSpfProbe;
    d.ampEnableAttempts = 17;
    d.micHwInitDone = 1;
    d.header.captured = 7;
    d.header.fetched = 2;
    const unsigned armed = timers;
    assert(d.startStop(3, 1) && !d.streamMask && !stateHeld);
    assert(timers == armed && d.ampEnableAttempts == 17 && d.micHwInitDone);
    assert(d.header.fetched == 2);
    d.graph.step = Tb710fuGraphRunning;
    dark = true;
    schedule(5000);
    assert(!d.startStop(3, 1) && d.streamMask == 3 && timerSource.delay == 4);
    assert(!d.startStop(2, 0) && d.streamMask == 1);
    d.link = false;
    assert(d.startStop(2, 1) && d.streamMask == 1);
    d.link = true;
    atArm = [] { device.linkState(&device, 0); };
    assert(d.startStop(2, 1) && !atArm && d.streamMask == 1);
    assert(d.startStop(1, 0) && !d.streamMask && !stateHeld);
}
"""])
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "audio.cpp"
            cpp.write_text(code, encoding="utf-8")
            exe = cpp.with_suffix(".exe")
            compiler = shlex.split(os.environ.get("CXX", "c++"))
            flags = shlex.split(os.environ.get("CXXFLAGS", ""))
            subprocess.run([*compiler, *flags, "-UNDEBUG", "-std=c++17", "-I", str(AUDIO),
                            str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
