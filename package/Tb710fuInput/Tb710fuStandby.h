// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef TB710FU_STANDBY_H
#define TB710FU_STANDBY_H

#include <stdint.h>

// A cancelled full -> dark transition can send both power-on messages even
// though the board was never parked. Only the platform restore callback makes
// the power, cover and ArmCpu reason fields valid for this transition.
struct Tb710fuWakeCycle {
    uint32_t before, offGeneration;
    bool pending, ownsOff;

    void begin(uint32_t restores) {
        // Repeated WillSleep notifications must not lose the original edge.
        if (!pending || before != restores) ownsOff = false;
        before = restores;
        pending = true;
    }
    bool restored(uint32_t restores) const { return pending && before != restores; }
    void finish() { pending = ownsOff = false; }
};

// Only a fresh debounced press during sleep entry can request an explicit
// relight. Its release must not schedule another sleep. Board restore drains
// the request without changing PMIC or ArmCpu wake attribution.
struct Tb710fuEntryKey {
    enum : uint32_t { Idle, Entering, Pressed };
    uint32_t state;

    void begin() {
        uint32_t value = Idle;
        __atomic_compare_exchange_n(&state, &value, Entering, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    bool press() {
        uint32_t value = Entering;
        return __atomic_compare_exchange_n(&state, &value, Pressed, false, __ATOMIC_ACQ_REL,
                                           __ATOMIC_ACQUIRE) || value == Pressed;
    }
    bool finish() { return __atomic_exchange_n(&state, Idle, __ATOMIC_ACQ_REL) == Pressed; }
};

// The PM notifier and the key worker can both finish the same display
// resume. Keep a generation with the phase so neither a late completion
// nor a touch worker settling for 35 ms can consume the next transition.
struct Tb710fuTouchResume {
    enum : uint32_t { Running, Entering, Restored, Pending, Mask = 3u };
    uint32_t state;

    uint32_t ticket() const { return __atomic_load_n(&state, __ATOMIC_ACQUIRE); }
    static uint32_t phase(uint32_t t) { return t & Mask; }
    static bool parked(uint32_t t) { return phase(t) == Entering || phase(t) == Restored; }
    static uint32_t running(uint32_t t) { return t & ~Mask; }

    // Only the serialized PM entry and masked board restore start epochs.
    void park(bool restored) {
        const uint32_t next = running(ticket()) + (Mask + 1u);
        __atomic_store_n(&state, next | (restored ? Restored : Entering), __ATOMIC_RELEASE);
    }
    bool ready(uint32_t t) {
        const uint32_t next = running(t) | Pending;
        return parked(t) && __atomic_compare_exchange_n(&state, &t, next, false,
                                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
    bool consume(uint32_t t) {
        const uint32_t next = running(t);
        return phase(t) == Pending && __atomic_compare_exchange_n(&state, &t, next, false,
                                                                 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
};

// The key that put us to sleep may still be held. Wait for release, then
// require two consecutive pressed samples at 20 ms intervals. A failed
// observer transaction cannot be interpreted as a release or a press.
struct Tb710fuWakeFilter {
    bool released;
    bool previousDown;

    bool sample(bool valid, bool down)
    {
        if (!valid) {
            previousDown = false;
            return false;
        }
        if (!down) released = true;
        const bool wake = released && previousDown && down;
        previousDown = released && down;
        return wake;
    }
};

#endif
