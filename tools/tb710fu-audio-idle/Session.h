// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Policy.h"

namespace tb_idle {
enum class PowerNotice { Query, Sleep, Awake };
// Host owns identity checks and the emergency resume channel. All callbacks
// run serially. A zero result disarms the timer until a console notification.
template <class Host> class Session {
    Host &host;
    const bool control;
    Detector detector;
    Identity owner{};
    Sample released{};
    int pulses = 0;
    unsigned lost = 0, pending = 0;
    unsigned probes = 0, cool = 0;
    uint64_t nextSurvey = 0;
    Console previous = Console::Pending;
    bool reported = false;
    bool asleep = false;
    bool independent = false;

    bool resume() {
        if (!owner.valid()) return true;
        if (!host.resume(owner)) return false;
        owner = {};
        return true;
    }

    int rest() {
        detector.reset();
        released = {};
        pulses = 0;
        cool = 0;
        nextSurvey = 0;
        return kObserveMs;
    }

public:
    Session(Host &h, bool guard) : host(h), control(guard) {}

    // A Darwin notification has no trusted sender or payload. It can only
    // end our own hold and discard evidence. Never start a timer here,
    // clear an independent-load veto, or cancel a sleep transition.
    bool releaseForInteraction() {
        if (!control) return true;
        if (!resume()) return false;
        detector.reset();
        released = {};
        pulses = 0;
        return true;
    }

    // Always release first, before any potentially blocking configd query.
    bool reset() {
        if (!resume()) return false;
        lost = pending = 0;
        probes = 0;
        previous = Console::Pending;
        reported = false;
        independent = false;
        rest();
        return true;
    }

    // A console notification or a previously queued timer must not arm
    // another hold while the system is waiting for clients to go to sleep.
    bool power(PowerNotice event) {
        asleep = event != PowerNotice::Awake;
        return reset();
    }
    bool sleeping() const { return asleep; }

    int tick() {
        if (asleep || independent) return 0;
        const bool held = owner.valid();
        const auto target = owner;
        if (!resume()) return -1;
        const auto state = host.console();
        if (state != previous) {
            previous = state;
            probes = lost = pending = 0;
            reported = false;
            rest(); // never combine hot intervals from different sessions
        }
        const bool survey = state == Console::LockHint || state == Console::Login;
        if (!survey && state != Console::LockedLogin) {
            reported = false;
            lost = 0;
            rest();
            // Store and /dev/console updates may arrive in either order.
            if (state == Console::Pending && pending < 6) return 250 << pending++;
            return 0; // no polling on a known desktop
        }
        pending = 0;
        // A desktop lock hint or cold login alone is observational. Bound
        // the diagnostic window even if a background session stays locked.
        if (survey && probes >= 7) return 0;
        if (survey) ++probes;
        auto now = host.sample();
        if (!now.valid()) {
            rest();
            reported = false;
            if (!lost) host.unavailable(true);
            if (survey) return probes < 7 ? kObserveMs : 0;
            return lost < 5 ? (1000 << lost++) : 30000;
        }
        if (lost) host.unavailable(false);
        lost = 0;
        if (held && !survey) {
            // A long stall, an external continue or a changed identity
            // invalidates the entire episode. Require two new full samples.
            const uint64_t expected = (pulses == 1 ? kTrialMs : kHoldMs) * 1000000ull;
            if (!(now.audio.id == target) ||
                !(now.config.id == released.config.id) || now.nowNs < released.nowNs ||
                now.nowNs - released.nowNs < expected * 3 / 4 ||
                now.nowNs - released.nowNs > expected + 150000000ull ||
                now.config.cpuNs < released.config.cpuNs ||
                now.audio.cpuNs < released.audio.cpuNs ||
                now.audio.cpuNs - released.audio.cpuNs > 20000000ull)
                return rest();
            // During a probe, configd must cool below 8% of a core. If it
            // remains busy independently, stop control for this console
            // episode. Never send any signal to configd.
            const bool cooled = (now.config.cpuNs - released.config.cpuNs) <
                                (now.nowNs - released.nowNs) * 8 / 100;
            if (!cooled || pulses == 1) host.response(cooled);
            if (!cooled) { independent = true; rest(); return 0; }
            if (pulses >= kMaxPulses) return rest();
            released = now;
            return kRunMs;
        }

        const bool hot = pulses ? Detector::spinning(released, now, true)
                                : detector.observe(now);
        if (hot != reported) {
            reported = hot;
            host.report(hot);
        }
        if (survey) return probes < 7 ? kObserveMs : 0;
        if (!hot) {
            if (pulses) return rest();
            if (cool < 6) ++cool;
            return cool == 6 ? 5000 : kObserveMs;
        }
        cool = 0;
        if (!control) {
            // Show why control would be vetoed without stopping either
            // service. Limit full HAL and process scans on a stable pair.
            if (now.nowNs >= nextSurvey) {
                host.idle(now);
                nextSurvey = now.nowNs + 30000000000ull;
            }
            return kObserveMs;
        }
        if (!host.idle(now)) {
            rest();
            return 30000;
        }
        if (host.console() != Console::LockedLogin || !host.pause(now)) return rest();
        owner = now.audio.id;
        released = now;
        ++pulses;
        return pulses == 1 ? kTrialMs : kHoldMs;
    }
};
} // namespace tb_idle
