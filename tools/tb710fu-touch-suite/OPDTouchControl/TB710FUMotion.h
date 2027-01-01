// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <cstdio>
#include <stdint.h>

// The TB710FU panel is landscape at zero degrees. The physical accelerometer
// and the fused gravity stream use the same axes, in milli-m/s^2.
static inline int tbQuarterTurn(int32_t x, int32_t y, int32_t z)
{
    if (z > 7500 || z < -7500) return -1;
    if ((x > 6500 || x < -6500) && y > -4000 && y < 4000) return x > 0 ? 0 : 2;
    if ((y > 6500 || y < -6500) && x > -4000 && x < 4000) return y > 0 ? 1 : 3;
    return -1;
}

// Match the fused gravity stream. Use elapsed time as well as three polls:
// a delayed timer followed by catch-up callbacks is not a stable orientation.
struct TB710FUTurnFilter {
    static constexpr double pollSeconds = 0.1;
    static constexpr double tolerance = 0.01;

    // Restart evidence collection without allowing a quick lock/unlock to
    // bypass the retry interval of a refused mode change.
    void resetObservations() { samples = 0; }

    bool observe(int turn, double now) {
        if (!samples || turn != candidate || now < previous || now - previous > 0.35) {
            candidate = turn;
            first = now;
            samples = 0;
        }
        previous = now;
        if (samples < 3) ++samples;
        return samples == 3 && now - first >= 0.16;
    }

    // An accepted turn can be followed promptly by a different stable one.
    // A refused mode change still gets a full two-second retry interval.
    bool request(int turn, int manualTurn, int displayedDegrees, double now) {
        if (turn < 0 || turn > 3 || turn == manualTurn || turn * 90 == displayedDegrees ||
            now < nextTurn || now < retry[turn]) return false;
        nextTurn = now + 0.45;
        retry[turn] = now + 2.0;
        return true;
    }

    // Release on confirmed readback or cancellation before WindowServer.
    // A rejected request keeps its per-angle backoff.
    void clearRetry(int degrees) {
        if (degrees >= 0 && degrees <= 270 && degrees % 90 == 0) retry[degrees / 90] = 0;
    }

private:
    int candidate = -1, samples = 0;
    double first = 0, previous = 0, nextTurn = 0, retry[4] = {};
};

template <typename ReadVector>
static inline int tbReadQuarterTurnWith(ReadVector readVector) {
    const char *sources[] = { "kern.tb710fu_gravity", "kern.tb710fu_accel" };
    for (const char *name : sources) {
        char buf[64] = {};
        int x, y, z;
        char trailing;
        // A valid flat gravity reading is a deliberate hold. Only an
        // unavailable or malformed reading warrants acceleration fallback.
        if (readVector(name, buf, sizeof(buf) - 1) &&
            std::sscanf(buf, "%d,%d,%d%c", &x, &y, &z, &trailing) == 3)
            return tbQuarterTurn(x, y, z);
    }
    return -1;
}

#if defined(__APPLE__)
#include <sys/sysctl.h>
static inline int tbReadQuarterTurn() {
    // kern.tb710fu_orientation can report portrait-native degrees and retain
    // a stale angle while flat. The raw axes agree across both driver versions.
    return tbReadQuarterTurnWith([](const char *name, char *buf, size_t n) {
        return sysctlbyname(name, buf, &n, nullptr, 0) == 0;
    });
}
#endif
