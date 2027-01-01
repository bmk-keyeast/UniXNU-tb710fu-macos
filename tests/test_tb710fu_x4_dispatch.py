# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run the board's scheduler callback against a synthetic X4 EPSS table."""
import os
from pathlib import Path
import runpy
import shlex
import subprocess
import tempfile
import unittest


PACKAGE = Path(__file__).resolve().parents[1] / "package"


def harness():
    # Reuse the domain lock and MMIO model, including the actual EPSS writers.
    fixture = Path(__file__).with_name("test_tb710fu_cpufreq.py")
    return runpy.run_path(str(fixture))["PREAMBLE"] + r"""
constexpr unsigned d = TbPower::sm8650DomainForMpidr(0x700);
auto &slot = slots[d][0];
int main() {
    // Deliberately avoid the fallback logical X4 ID. Use different indices
    // for the sorted table and the hardware slots.
    constexpr unsigned cpu = 1;
    gCpuDomain[cpu] = d;
    auto &w = gDomain[d];
    auto &l = gLevels[d];
    w.va = d;
    w.dcvsCtrl = 1;
    l.count = 21;
    for (unsigned i = 0; i < l.count; ++i) {
        l.index[i] = i + 3;
        l.khz[i] = 480000 + i * 100000;
    }
    int mode = TbPower::Performance;
    gPowerMode = mode;
    gPerfModeCached = static_cast<uint32_t>(mode);
    gPerfVoteLock[d] = &locks[d];
    initPerfLevels(d);
    gPerfDomainReady[d] = 1;
    gPerfCapLevel[d] = l.count - 1;
    constexpr uint64_t now = 100000;
    auto dispatch = [&](int cls, unsigned expected, unsigned start = 0) {
        gCurLevelIdx[d] = start;
        slot = w.voted = l.index[start];
        w.votedKHz = l.khz[start];
        writes = 0;
        const auto before = gPerfFastUps[d];
        perfcontrol_thread_data idle{}, next{};
        idle.perfctl_class = PERFCONTROL_CLASS_IDLE;
        next.perfctl_class = cls;
        perfctlCsw(IDLE, cpu, now - 20000, 0, &next, &idle, nullptr, nullptr);
        perfctlCsw(CONTEXT_SWITCH, cpu, now, 0, &idle, &next, nullptr, nullptr);
        assert(gCurLevelIdx[d] == expected && slot == l.index[expected]);
        assert(w.voted == l.index[expected] && w.votedKHz == l.khz[expected]);
        assert(writes == unsigned(expected > start) && gPerfFastUps[d] == before + writes);
    };
    // An isolated user-initiated wake gets the ordinary idle knee. Other
    // low-priority classes must not acquire the same vote.
    constexpr int user = PERFCONTROL_CLASS_USER_INITIATED;
    dispatch(user, 7);
    dispatch(user, 9, 9);
    dispatch(PERFCONTROL_CLASS_NONUI, 0);
    gCurBusyPm[d] = 349;
    dispatch(user, 7);
    gCurBusyPm[d] = 350;
    dispatch(user, 15);
    dispatch(PERFCONTROL_CLASS_NONUI, 15);
    for (int cls : {PERFCONTROL_CLASS_BACKGROUND, PERFCONTROL_CLASS_UTILITY})
        dispatch(cls, 0);
    gCurBusyPm[d] = 0;
    gFramingCached = 1;
    dispatch(user, 15);
    gFramingCached = 0;
    gTouchActiveCached = 1;
    gWiActiveEnd = now + 1;
    dispatch(user, 15);
    dispatch(PERFCONTROL_CLASS_UI, 17);
    gTouchActiveCached = 0;
    gWiActiveEnd = now;
    dispatch(user, 7);
    // Balanced mode keeps passive framing at idle knee and uses low-voltage tiers.
    mode = TbPower::Balanced;
    gPowerMode = mode;
    gPerfModeCached = static_cast<uint32_t>(mode);
    gFramingCached = 1;
    dispatch(user, 4);
    gTouchActiveCached = 1;
    dispatch(user, 7);
    dispatch(PERFCONTROL_CLASS_UI, 11);
    gTouchActiveCached = 0;
    gFramingCached = 0;
    gPerfCapLevel[d] = 3;
    dispatch(user, 3);
    gScreenOffCached = 1;
    dispatch(user, 0);
    gScreenOffCached = 0;
    gPerfDomainReady[d] = 0;
    dispatch(user, 0);
}
"""


class X4Dispatch(unittest.TestCase):
    def test_user_initiated_and_background_votes(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "dispatch.cpp"
            src.write_text(harness(), encoding="utf-8")
            exe = src.with_suffix(".exe")
            compiler = shlex.split(os.environ.get("CXX", "c++"))
            flags = shlex.split(os.environ.get("CXXFLAGS", ""))
            subprocess.run([*compiler, *flags, "-UNDEBUG", "-std=c++17", "-I", str(PACKAGE),
                            str(src), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
