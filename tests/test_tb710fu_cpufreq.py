# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the EPSS governor and perfcontrol callbacks with a model of the hardware slots."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


PACKAGE = Path(__file__).resolve().parents[1] / "package"
SOURCE = (PACKAGE / "Tb710fuCpuFreq.cpp").read_text(encoding="utf-8")


def section(start, end):
    i = SOURCE.index(start)
    return SOURCE[i:SOURCE.index(end, i)]


PREAMBLE = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include "Tb710fuPowerPolicy.h"
struct IOMemoryMap;
struct IOLock { bool held; };
IOLock governor{};
IOLock *gLock = &governor;
void IOLockLock(IOLock *m) { assert(!m->held); m->held = true; }
void IOLockUnlock(IOLock *m) { assert(m->held); m->held = false; }
struct IOSimpleLock { bool held; };
using IOInterruptState = bool;
using perfcontrol_class_t = int;
enum perfcontrol_event { CONTEXT_SWITCH, IDLE };
enum { PERFCONTROL_CLASS_IDLE, PERFCONTROL_CLASS_BACKGROUND, PERFCONTROL_CLASS_UTILITY,
       PERFCONTROL_CLASS_NONUI, PERFCONTROL_CLASS_USER_INITIATED, PERFCONTROL_CLASS_UI,
       PERFCONTROL_CLASS_ABOVEUI, PERFCONTROL_CLASS_REALTIME, PERFCONTROL_CLASS_KERNEL };
struct perfcontrol_thread_data {
    perfcontrol_class_t perfctl_class;
};
struct perfcontrol_cpu_counters {};
""" + section("constexpr unsigned kDomains", "constexpr uint64_t kDomainBase") + section(
    "constexpr unsigned kDomainHwSlots", "// Runtime-populated"
) + section("constexpr uint32_t kRegPerfState", "constexpr uint32_t kXoKHz") + section(
    "int gPowerMode =", "struct sysctl_oid gPowerModeOid"
) + section(
    'extern "C" int tb710fu_power_mode(void) {', 'extern "C" void tb710fu_cpu_sleep_prepare('
) + section(
    "uint32_t gSleepCycle =", "struct sysctl_oid gSleepCpuOid"
) + section(
    "struct Window {", "struct LlccCpussState {"
) + section("unsigned gPerfCtlEnabled", "inline uint32_t rd32") + r"""
unsigned gCpuDomain[kCpus] = {0, 3, 3, 1, 1, 2};
uint32_t gPeerRise[kDomains], gCurBusyPm[kDomains];
Window gDomain[kDomains];
Levels gLevels[kDomains];
IOSimpleLock locks[kDomains];
unsigned slots[kDomains][3], writes, attempts;
bool irqEnabled = true;
void (*beforeTry)();
void (*insideWrite)();
bool IOSimpleLockTryLock(IOSimpleLock *lock) {
    ++attempts;
    assert(lock);
    if (beforeTry) { auto f = beforeTry; beforeTry = nullptr; f(); }
    if (lock->held) return false;
    lock->held = true;
    return true;
}
void IOSimpleLockUnlock(IOSimpleLock *lock) { assert(lock->held); lock->held = false; }
IOInterruptState IOSimpleLockLockDisableInterrupt(IOSimpleLock *lock) {
    const bool saved = irqEnabled;
    irqEnabled = false;
    assert(!lock->held);
    lock->held = true;
    return saved;
}
void IOSimpleLockUnlockEnableInterrupt(IOSimpleLock *lock, IOInterruptState saved) {
    assert(!irqEnabled);
    IOSimpleLockUnlock(lock);
    irqEnabled = saved;
}
void wr32Relaxed(uintptr_t d, unsigned reg, unsigned value) {
    assert(d < kDomains && (!gPerfVoteLock[d] || gPerfVoteLock[d]->held));
    const unsigned slot = (reg - kRegPerfState) / 4;
    assert(slot < kDomainHwSlots[d]);
    slots[d][slot] = value;
    ++writes;
    if (insideWrite) { auto f = insideWrite; insideWrite = nullptr; f(); }
}
void initPerfLevels(unsigned d);
void setup(unsigned d, bool ready = true) {
    gDomain[d].va = d;
    gDomain[d].dcvsCtrl = 1;
    gLevels[d].count = 9;
    for (unsigned i = 0; i < 9; ++i) {
        // EPSS LUT filtering leaves gaps in the hardware indices.
        gLevels[d].index[i] = 2 * i + 1;
        gLevels[d].khz[i] = (i + 2) * 200000;
    }
    gPerfVoteLock[d] = &locks[d];
    gPerfCapLevel[d] = 8;
    if (ready) {
        initPerfLevels(d);
        gPerfDomainReady[d] = 1;
    }
}
void checkVote(unsigned d, unsigned i) {
    assert(!locks[d].held && irqEnabled);
    assert(gCurLevelIdx[d] == i);
    assert(gDomain[d].voted == gLevels[d].index[i]);
    assert(gDomain[d].votedKHz == gLevels[d].khz[i]);
    for (unsigned j = 0; j < kDomainHwSlots[d]; ++j)
        assert(slots[d][j] == gLevels[d].index[i]);
}
""" + section("unsigned levelForKHz(", "void updateWiActiveEnd(").replace(
    '__asm__ volatile("dsb sy" ::: "memory");', '__atomic_thread_fence(__ATOMIC_SEQ_CST);'
) + section("void perfctlCsw(", "void registerPerfControl(")


class CpuFreqTests(unittest.TestCase):
    def run_cpp(self, test):
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "epss.cpp"
            cpp.write_text(PREAMBLE + test, encoding="utf-8")
            exe = cpp.with_suffix(".exe")
            compiler = shlex.split(os.environ.get("CXX", "c++"))
            flags = shlex.split(os.environ.get("CXXFLAGS", ""))
            subprocess.run([*compiler, *flags, "-UNDEBUG", "-std=c++17", "-I", str(PACKAGE),
                            str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_domain_vote_arbitration(self):
        self.run_cpp(r"""
unsigned cur, down;
int main() {
    setup(3);
    setup(2);
    // A governor cap lands just before the scheduler acquires the lock.
    beforeTry = [] { assert(commitDomainVote(3, 1, 3, 3, false, 0, cur, down)); };
    perfctlRaise(3, 7, TbPower::Balanced);
    checkVote(3, 3);
    assert(gPerfFastUps[3] == 1 && writes == 6);
    // A competing boost during the first of three EPSS writes must never
    // split a vote. A different domain can still raise its own request.
    insideWrite = [] {
        assert(!irqEnabled && gCurLevelIdx[3] == 3);
        perfctlRaise(3, 8, TbPower::Balanced);
        perfctlRaise(2, 7, TbPower::Balanced);
    };
    assert(commitDomainVote(3, 5, 8, 3, false, 0, cur, down));
    checkVote(3, 5);
    checkVote(2, 7);
    assert(writes == 10 && gPerfFastUps[3] == 1);
    // Already satisfied boosts stay off the lock.
    const unsigned before = attempts;
    assert(!perfctlRaise(3, 5, TbPower::Balanced) && attempts == before);
    // A second fast writer cannot interleave either.
    insideWrite = [] {
        assert(gCurLevelIdx[3] == 5 && gDomain[3].voted == gLevels[3].index[5]);
        assert(!perfctlRaise(3, 8, TbPower::Balanced));
    };
    perfctlRaise(3, 7, TbPower::Balanced);
    checkVote(3, 7);
    assert(writes == 13 && gPerfFastUps[3] == 2);
    assert(!commitDomainVote(3, 1, 8, 2, true, 0, cur, down));
    assert(cur == 7 && down == 1);
    assert(commitDomainVote(3, 1, 8, 2, true, 0, cur, down));
    checkVote(3, 5);
    // A cap overrides both smoothing and the peer floor immediately.
    assert(commitDomainVote(3, 8, 1, 12, true, 2000000, cur, down));
    checkVote(3, 1);
    assert(down == 0);
    assert(commitDomainVote(3, 1, 5, 12, false, 1250000, cur, down));
    checkVote(3, 5);
    assert(cur == 1 && gPeerRise[3] == 1);
    gPerfCapLevel[3] = 8;
    beforeTry = [] { gScreenOffCached = 1; };
    perfctlRaise(3, 8, TbPower::Balanced);
    checkVote(3, 5);
    gScreenOffCached = 0;
    // No perfcontrol registration or allocation failure.
    gPerfVoteLock[3] = nullptr;
    gPerfDomainReady[3] = 0;
    assert(commitDomainVote(3, 0, 0, 1, false, 0, cur, down));
    perfcontrol_thread_data ui{PERFCONTROL_CLASS_UI};
    perfctlCsw(CONTEXT_SWITCH, 1, 100, 0, nullptr, &ui, nullptr, nullptr);
    checkVote(3, 0);
}
""")

    def test_governor_publishes_the_first_capped_vote(self):
        self.run_cpp(r"""
constexpr unsigned kRegEnable = 0, kRegDomainState = 0x20, kRegDcvsCtrl = 0xb0, kXoKHz = 19200;
uint32_t rd32(uintptr_t, unsigned reg) { assert(reg == kRegEnable); return 1; }
bool filterTurboForDomain(unsigned) { return false; }
void buildLevels(Window &, Levels &, bool) { assert(false); }
unsigned cur[kDomains], down[kDomains], changes[kDomains], deferred;
uint64_t mhzNs[kDomains], busyNs[kDomains];
bool ready[kDomains];
TbPower::CpuDomainActivity activity[kDomains];
bool sample(uint32_t cycle, unsigned thermalTaperPm, bool screenOff) {
    constexpr int mode = TbPower::Balanced, cpuTemp = 660;
    const auto &framePolicy = TbPower::policies[mode];
    constexpr bool fastPoll = false, framing = false, highFps = false, peerReady = false;
    constexpr unsigned ns = 1000, gFramePct = 42;
    const uint32_t kHotCapKHz[kDomains] = {0, 0, 0, 900000};
    uint64_t maxPBusy = 0, busy[kDomains] = {0, 0, 0, 1000};
    do {
""" + section("        unsigned newlyReady = 0;", "        // Keep the two-sample") + r"""
        assert(!newlyReady && maxPBusy == 1000);
        IOLockUnlock(gLock);
        return true;
    } while (false);
    return false;
}
int main() {
    setup(3, false);
    gDomain[3].usableRows = gLevels[3].count;
    gDomain[3].voted = -1;
    insideWrite = [] { assert(!gPerfDomainReady[3] && gPerfCapLevel[3] == 2); };
    assert(sample(0, 1000, false));
    checkVote(3, 2);  // 800 MHz, no transient maximum
    assert(writes == 3 && gPerfDomainReady[3] && !governor.held);
    assert(gPerfLevels[3][TbPower::Balanced].initiated == 4);
    assert(gPerfLevels[3][TbPower::Saver].initiated == 3);
    assert(gPerfLevels[3][TbPower::Performance].initiated == 6);
    assert(sample(0, 0, false));
    checkVote(3, 8);
    assert(sample(0, 0, true));
    checkVote(3, 3);  // 1000 MHz, under the 1152 MHz screen-off cap
    gSleepCycle = 2;
    assert(!sample(0, 0, false) && !governor.held);
    assert(writes == 9);
    checkVote(3, 3);
}
""")

    def test_live_mode_across_wait_registration_and_dispatch(self):
        self.run_cpp(r"""
#include <cerrno>
using event_t = void *;
enum { THREAD_WAITING, THREAD_UNINT, NSEC_PER_MSEC, THREAD_AWAKENED, THREAD_CONTINUE_NULL };
struct sysctl_oid {};
struct sysctl_req { const void *newptr; int old = -1; int error = 0; };
int sysctl_handle_int(sysctl_oid *, int *mode, int, sysctl_req *r) {
    r->old = *mode;
    if (r->newptr) *mode = *static_cast<const int *>(r->newptr);
    return r->error;
}
constexpr uint64_t ms = 1000000ull;
uint64_t stamp = ms;
unsigned idleWakes, activeWakes, blocks, clears, timeout;
bool dark = true;
void (*duringEnqueue)();
void (*beforePublish)();
uint64_t mach_absolute_time() { return stamp; }
bool tb710fu_backlight_is_off() { return dark; }
void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *t) { *t = ns; }
void thread_wakeup(event_t e) {
    if (e == &gInteractionStart) ++idleWakes;
    else { assert(e == &gPolicyChanged); ++activeWakes; }
}
int current_thread() { return 1; }
void thread_block(int) { ++blocks; stamp += timeout * ms; }
void clear_wait(int, int) { ++clears; }
int assert_wait_timeout(event_t e, int, unsigned n, int) {
    assert(e == (n > 6 ? &gInteractionStart : &gPolicyChanged));
    timeout = n;
    if (duringEnqueue) { auto f = duringEnqueue; duringEnqueue = nullptr; f(); }
    return THREAD_WAITING;
}
""" + section("static void signalGovernor(", "void detectCpuDomains()") + section(
    "int powerModeControl(", "void registerPowerMode()"
) + r"""
int switchTo(int mode, int error = 0) {
    sysctl_req req{&mode, -1, error};
    return powerModeControl(nullptr, nullptr, 0, &req);
}
struct Governor {
    bool deepIdle = true, fastPoll = false;
    uint32_t gDarkLongWaits = 0, gDarkShortWaits = 0;
    int mode = -1;
    uint64_t lastT = stamp, highFpsEnd = 1, frameEnd = 1, interactionAbs = 0;
    TbPower::SubmitWindow submitWindow{};
    void sample() {
        do {
""" + section("        const bool darkPanel =", "            __atomic_store_n(&gPerfModeCached,") + r"""
            if (beforePublish) { auto f = beforePublish; beforePublish = nullptr; f(); }
""" + section("            __atomic_store_n(&gPerfModeCached,", "        uint64_t ns = 0;") + r"""
        } while (false);
    }
};
int main() {
    using namespace TbPower;
    setup(2);
    Governor cpu;
    sysctl_req read{};
    assert(!powerModeControl(nullptr, nullptr, 0, &read) && read.old == Balanced);
    assert(switchTo(3) == EINVAL && switchTo(Saver, EIO) == EIO);
    assert(!switchTo(Balanced) && !idleWakes && !activeWakes);
    // Switch during a one-second dark wait. The same tick must use the
    // new policy, including the live domain's frequency table.
    duringEnqueue = [] { stamp += ms; assert(!switchTo(Saver)); };
    cpu.sample();
    assert(timeout == 1000 && !blocks && clears == 1);
    assert(cpu.mode == Saver && cpu.interactionAbs == policies[Saver].interactionMs * ms);
    assert(!cpu.frameEnd && !cpu.highFpsEnd && gPerfLevels[2][gPerfModeCached].initiated == 3);
    assert(idleWakes == 1 && activeWakes == 1 && !gInteractionStart);
    // A second worker registering after the wake observes the same edge.
    tb710fu_governor_wait(32, stamp - ms);
    assert(clears == 2 && !blocks);
    dark = false;
    cpu.fastPoll = true;
    duringEnqueue = [] { stamp += ms; assert(!switchTo(Performance)); };
    cpu.sample();
    assert(cpu.mode == Performance && gPerfLevels[2][gPerfModeCached].initiated == 6);
    assert(timeout == 6 && clears == 3 && activeWakes == 2 && !gInteractionStart);
    // A fast vote based on the old Performance table loses to a mode change.
    gTouchActiveCached = 1;
    beforeTry = [] { stamp += ms; assert(!switchTo(Balanced)); };
    perfcontrol_thread_data task{PERFCONTROL_CLASS_USER_INITIATED};
    perfctlCsw(CONTEXT_SWITCH, 5, stamp, 0, nullptr, &task, nullptr, nullptr);
    assert(!beforeTry && !writes);
    cpu.fastPoll = false;
    cpu.sample();
    assert(cpu.mode == Balanced && gPerfLevels[2][gPerfModeCached].initiated == 4 && clears == 4);
    perfctlCsw(CONTEXT_SWITCH, 5, stamp, 0, nullptr, &task, nullptr, nullptr);
    checkVote(2, 4);
    // A same-clock-tick change cannot disappear. Ordinary touch events
    // still interrupt idle waits only, and delayed hints cannot rewind time.
    tb710fu_governor_wait(24, stamp);
    assert(clears == 5);
    stamp += 2 * ms;
    tb710fu_interaction_started(stamp);
    tb710fu_interaction_started(stamp - ms);
    assert(gInteractionStart == stamp && activeWakes == 3 && idleWakes == 4);
    tb710fu_governor_wait(24, stamp - ms);
    assert(clears == 6 && !blocks);
    tb710fu_governor_wait(6, stamp - ms);
    assert(blocks == 1);
    // Preempt a Saver -> Performance update just before the governor
    // publishes the new mode. Another writer switches back to Saver.
    assert(!switchTo(Saver));
    cpu.sample();
    assert(cpu.mode == Saver);
    unsigned cur = 4, down = 0;
    assert(commitDomainVote(2, 0, 8, 1, false, 0, cur, down));
    duringEnqueue = [] { stamp += ms; assert(!switchTo(Performance)); };
    beforePublish = [] {
        stamp += ms;
        assert(!switchTo(Saver));
        assert(gPerfModeCached == Saver && tb710fu_power_mode() == Saver);
        perfcontrol_thread_data user{PERFCONTROL_CLASS_USER_INITIATED};
        perfctlCsw(CONTEXT_SWITCH, 5, stamp, 0, nullptr, &user, nullptr, nullptr);
        checkVote(2, 3);  // Saver 1 GHz, never Performance 1.6 GHz
    };
    cpu.sample();
    assert(!beforePublish && cpu.mode == Performance && tb710fu_power_mode() == Saver);
    // The stale governor publication cannot raise until the next sample.
    assert(commitDomainVote(2, 0, 8, 1, false, 0, cur, down));
    perfctlCsw(CONTEXT_SWITCH, 5, stamp, 0, nullptr, &task, nullptr, nullptr);
    checkVote(2, 0);
    cpu.sample();
    assert(cpu.mode == Saver);
    perfctlCsw(CONTEXT_SWITCH, 5, stamp, 0, nullptr, &task, nullptr, nullptr);
    checkVote(2, 3);
}
""")

    def test_sleep_drains_raises_and_invalidates_old_samples(self):
        self.run_cpp(r"""
Window gL3{};
Levels gL3Levels{};
struct { bool ready; unsigned curLevel; } gDdr{true, 5};
unsigned resumes;
void setL3Level(unsigned level) {
    assert(governor.held && irqEnabled && (sleepCycle() & 1u));
    gL3.voted = level;
}
bool sendCpuDdrVote(unsigned level) {
    assert(governor.held && irqEnabled && (sleepCycle() & 1u));
    gDdr.curLevel = level;
    return true;
}
uint64_t mach_absolute_time() { return 10; }
extern "C" void tb710fu_interaction_started(uint64_t) {
    assert(!governor.held && !(sleepCycle() & 1u));
    ++resumes;
}
""" + section('extern "C" void tb710fu_cpu_sleep_prepare(', '// The touch and display workloops') + r"""
unsigned cur, down;
int main() {
    setup(3);
    setup(2);
    gL3.va = 1;
    gL3.voted = 4;
    gL3Levels.count = 6;
    assert(perfctlRaise(3, 6, TbPower::Balanced));
    assert(perfctlRaise(2, 7, TbPower::Balanced));
    const uint32_t old = sleepCycle();
    assert(lockAwakeSample(old));
    IOLockUnlock(gLock);
    // Attempt a boost on another, not-yet-parked domain during the first
    // PM write. Duplicate notifications must not overwrite the saved votes.
    insideWrite = [] {
        assert(governor.held && !irqEnabled && !perfctlRaise(3, 8, TbPower::Balanced));
    };
    tb710fu_cpu_sleep_prepare();
    assert(!insideWrite && gL3.voted == 0 && gDdr.curLevel == 0);
    const auto parked = sleepCycle();
    const auto count = writes;
    tb710fu_cpu_sleep_prepare();
    assert(writes == count && sleepCycle() == parked);
    assert(!lockAwakeSample(old) && !lockAwakeSample(parked) && !governor.held);
    assert(!perfctlRaise(3, 8, TbPower::Balanced) && !gPerfCapLevel[2] && !gPerfCapLevel[3]);
    checkVote(3, 0);
    checkVote(2, 0);
    tb710fu_cpu_sleep_resume();
    tb710fu_cpu_sleep_resume();
    assert(resumes == 1 && gL3.voted == 4 && gDdr.curLevel == 5);
    assert(!lockAwakeSample(old) && !lockAwakeSample(parked));
    assert(!perfctlRaise(3, 8, TbPower::Balanced)); // no new cap yet
    assert(lockAwakeSample(sleepCycle()));
    assert(commitDomainVote(3, 1, 4, 3, false, 0, cur, down));
    IOLockUnlock(gLock);
    assert(perfctlRaise(3, 8, TbPower::Balanced));
    checkVote(3, 4);
    // A scheduler request stalled before acquiring its lock cannot cross
    // a complete sleep/resume cycle even after a new cap was installed.
    beforeTry = [] {
        tb710fu_cpu_sleep_prepare();
        tb710fu_cpu_sleep_resume();
        assert(lockAwakeSample(sleepCycle()));
        assert(commitDomainVote(3, 2, 8, 1, false, 0, cur, down));
        IOLockUnlock(gLock);
    };
    assert(commitDomainVote(3, 1, 8, 1, false, 0, cur, down));
    assert(!perfctlRaise(3, 8, TbPower::Balanced) && !beforeTry);
    checkVote(3, 2);
    assert(perfctlRaise(3, 8, TbPower::Balanced));
    checkVote(3, 8);
}
""")


if __name__ == "__main__":
    unittest.main()
