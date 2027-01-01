# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the board's read-only idle snapshot with synthetic worker inputs."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest

PACKAGE = Path(__file__).resolve().parents[1] / "package"


def section(source, start, end):
    pos = source.index(start)
    return source[pos:source.index(end, pos)]


class IdleStats(unittest.TestCase):
    def test_wait_choices_and_snapshot(self):
        cpu = (PACKAGE / "Tb710fuCpuFreq.cpp").read_text(encoding="utf-8")
        gpu = (PACKAGE / "Tb710fuA750/Tb710fuA750Driver.cpp").read_text(encoding="utf-8")
        ssc = (PACKAGE / "Tb710fuSensors/Tb710fuSensors.cpp").read_text(encoding="utf-8")
        parts = [r"""
#undef NDEBUG
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
struct sysctl_oid {};
struct sysctl_req { const void *newptr; };
struct { uint64_t value; } gPerfCswCount[8];
uint32_t gPerfFastUps[4] = {11, 22, 33, 44};
uint32_t gDcvsDarkWaits, gSscDarkWaits;
char result[512];
static int output(sysctl_req *, const char *s, size_t n) {
    assert(n == strlen(s) + 1 && n <= sizeof result);
    memcpy(result, s, n);
    return 0;
}
#define SYSCTL_OUT output
static unsigned reads;
static void wifi(uint32_t *b, uint32_t *q, uint32_t *d) {
    ++reads;
    *b = 12; *q = 13; *d = 14;
}
auto tb710fu_wifi_idle_counts = &wifi;
uint32_t (*tb710fu_cdc_dark_waits)() = nullptr;
""",
            section(gpu, 'extern "C" uint32_t tb710fu_a750_dark_waits(', '\n}\n') + "\n}",
            section(ssc, 'extern "C" uint32_t tb710fu_ssc_dark_waits(', '\n}\n')
            .replace("tb710fu_ssc_dark_waits", "sscWaits") + "\n}",
            "auto tb710fu_ssc_dark_waits = &sscWaits;",
            section(cpu, "uint32_t gDarkLongWaits =", "void registerPerfStatus("),
            "void cpuStep(bool darkPanel, bool deepIdle) {",
            section(cpu, "        if (darkPanel)\n            __atomic_fetch_add(", "        tb710fu_governor_wait("), "}",
            "void gpuStep(uint64_t idleSleepMs) {",
            section(gpu, "        if (idleSleepMs == 1000u)", "        tb710fu_governor_wait("), "}",
            "void sensorStep(bool panelOff) {",
            section(ssc, "        if (panelOff)\n            __atomic_fetch_add(", "        (void)waitVar("), "}",
            r"""
int main() {
    gPerfCswCount[0].value = UINT32_MAX;
    gPerfCswCount[7].value = 3;
    sysctl_req req{&reads};
    auto read = [&] { return idleStatusControl(nullptr, nullptr, 0, &req); };
    assert(read() == EPERM && !reads);
    req.newptr = nullptr;
    tb710fu_wifi_idle_counts = nullptr;
    assert(read() == ENOTSUP);
    tb710fu_wifi_idle_counts = &wifi;
    tb710fu_ssc_dark_waits = nullptr;
    assert(read() == ENOTSUP && !reads);
    tb710fu_ssc_dark_waits = &sscWaits;
    cpuStep(false, true); cpuStep(true, false); cpuStep(true, true); cpuStep(true, true);
    gpuStep(16); gpuStep(2000); gpuStep(1000);
    sensorStep(false); sensorStep(true);
    assert(!read() && reads == 1);
    assert(!strcmp(result, "v=2 csw=4294967298 fast_up0=11 fast_up1=22 fast_up2=33 fast_up3=44 "
                   "cpu_dark_long=2 cpu_dark_short=1 gpu_dark=1 burst_waits=12 quiet_waits=13 "
                   "wifi_dark=14 ssc_dark=1 cdc_dark_waits=-1"));
    tb710fu_cdc_dark_waits = []() -> uint32_t { return UINT32_MAX; };
    gDarkLongWaits = UINT32_MAX;
    cpuStep(true, true);
    assert(!read() && reads == 2);
    assert(strstr(result, " cpu_dark_long=0 cpu_dark_short=1 gpu_dark=1 "));
    assert(strstr(result, " ssc_dark=1 cdc_dark_waits=4294967295"));
}
"""]
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "idle.cpp"
            cpp.write_text("\n".join(parts), encoding="utf-8")
            exe = cpp.with_suffix(".exe")
            cmd = shlex.split(os.environ.get("CXX", "c++")) + shlex.split(os.environ.get("CXXFLAGS", ""))
            subprocess.run([*cmd, "-std=c++17", str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
