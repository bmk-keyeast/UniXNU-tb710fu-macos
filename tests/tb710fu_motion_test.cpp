// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <cassert>
#include <cstring>
#include "../tools/tb710fu-touch-suite/OPDTouchControl/TB710FUMotion.h"

static int turn(const char *gravity, const char *accel, int expectedReads)
{
    int reads = 0;
    int result = tbReadQuarterTurnWith([&](const char *name, char *buf, size_t len) {
        const bool first = ++reads == 1;
        assert(!std::strcmp(name, first ? "kern.tb710fu_gravity" : "kern.tb710fu_accel"));
        const char *value = first ? gravity : accel;
        if (!value) return false;
        assert(std::strlen(value) < len);
        std::memcpy(buf, value, std::strlen(value));
        return true;
    });
    assert(reads == expectedReads);
    return result;
}

static void testOrientationRead()
{
    const char *axes[] = {"9807,0,0", "0,9807,0", "-9807,0,0", "0,-9807,0"};
    for (int i = 0; i < 4; ++i) {
        assert(turn(axes[i], axes[(i + 1) % 4], 1) == i); // gravity wins over conflicting motion
        assert(turn("unavailable", axes[i], 2) == i);
        assert(turn("0,0,9807", axes[i], 1) == -1);       // no rotation from a flat panel
    }
}

static void testRotationTiming()
{
    TB710FUTurnFilter filter;
    const double poll = TB710FUTurnFilter::pollSeconds;
    // For each source and target, start just after a poll. Three matching
    // observations must trigger within 300 ms (plus timer tolerance).
    for (int from = 0; from < 4; ++from) {
        for (int to = 0; to < 4; ++to) {
            filter = {};
            const double end = 3 * poll + TB710FUTurnFilter::tolerance;
            assert(end <= 0.311);
            assert(!filter.observe(to, poll));
            assert(!filter.observe(to, 2 * poll));
            assert(filter.observe(to, end));
            assert(filter.request(to, -1, from * 90, end) == (to != from));
        }
    }
    filter = {};
    for (int i = 0; i < 12; ++i) assert(!filter.observe(i % 2, i * poll));
    assert(!filter.observe(2, 1.2));
    assert(!filter.observe(2, 1.3));
    assert(!filter.observe(-1, 1.4)); // diagonal or flat breaks the run
    assert(!filter.observe(2, 1.5));
    assert(!filter.observe(2, 1.51));
    assert(!filter.observe(2, 1.52)); // timer callbacks bunched together
    assert(!filter.observe(2, 2.0));  // stale candidate after a stalled run loop
    assert(!filter.observe(2, 2.1));
    assert(filter.observe(2, 2.2));
    assert(!filter.request(-1, -1, 0, 2.2));
    assert(!filter.request(2, 2, 0, 2.2)); // hold manual override
    assert(filter.request(2, -1, 0, 2.2));
    filter.clearRetry(180);
    assert(!filter.request(3, -1, 180, 2.6)); // transient reversal
    assert(filter.request(3, -1, 180, 2.7));
    filter.clearRetry(180); // WindowServer did not apply the request
    assert(filter.request(0, -1, 180, 3.2));
    filter.clearRetry(180); // a different failure cannot rearm the first angle
    assert(!filter.observe(3, 3.4));
    assert(!filter.observe(3, 3.5));
    filter.resetObservations(); // lock then unlock with the same IMU value
    assert(!filter.observe(3, 3.6));
    assert(!filter.observe(3, 3.7));
    assert(filter.observe(3, 3.8));
    assert(!filter.request(3, -1, 180, 3.8)); // backoff survives reactivation
    assert(!filter.request(3, -1, 180, 4.6));
    assert(filter.request(3, -1, 180, 4.71));
    filter.clearRetry(270);
    assert(filter.request(3, -1, 0, 5.22)); // successful turn cleared failure backoff
    filter.clearRetry(270); // cancelled during close, no mode change attempted
    assert(!filter.request(3, -1, 0, 5.3));
    assert(filter.request(3, -1, 0, 5.7));
}

int main()
{
    testOrientationRead();
    testRotationTiming();
    assert(turn("9807,0,0", "0,9807,0", 1) == 0);
    assert(turn("0,9807,0", nullptr, 1) == 1);
    assert(turn("-9807,0,0", nullptr, 1) == 2);
    assert(turn("0,-9807,0", nullptr, 1) == 3);
    assert(turn("0,0,9807", "9807,0,0", 1) == -1);
    assert(turn("6900,6900,0", "9807,0,0", 1) == -1);
    assert(turn("unavailable", "9807,0,0", 2) == 0);
    assert(turn("0,9807,0x", "0,-9807,0", 2) == 3);
    assert(turn(nullptr, "-9807,0,0", 2) == 2);
    assert(turn(nullptr, "unavailable", 2) == -1);
    assert(tbQuarterTurn(6500, 0, 0) == -1);
    assert(tbQuarterTurn(6501, -4000, 0) == -1);
    assert(tbQuarterTurn(6501, -3999, -7500) == 0);
    assert(tbQuarterTurn(-6501, 0, 7501) == -1);
    assert(tbQuarterTurn(0, 9807, INT32_MIN) == -1);

    std::puts("PASS TB710FU motion fallback, debounce, manual hold and four-way rotation");
}
