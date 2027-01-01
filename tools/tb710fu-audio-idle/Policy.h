// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB710FU adaptation of the dual-service lock-screen symptom. No OS actions here.
#pragma once
#include <cstdint>

namespace tb_idle {
struct Identity {
    int pid = 0;
    uint64_t seconds = 0, micros = 0;
    bool valid() const { return pid > 1 && seconds != 0 && micros < 1000000; }
    bool operator==(Identity b) const {
        return pid == b.pid && seconds == b.seconds && micros == b.micros;
    }
};
struct Reading {
    Identity id;
    uint64_t cpuNs = 0;
    bool running = false; // valid counters and not stopped, including idle processes
    bool stopped = false;
};
struct Sample {
    uint64_t nowNs = 0;
    Reading audio, config;
    bool valid() const {
        return nowNs && audio.running && config.running && audio.id.valid() &&
               config.id.valid() && audio.id.pid != config.id.pid;
    }
};

constexpr int kObserveMs = 1000;
constexpr int kTrialMs = 200;
constexpr int kHoldMs = 400;
constexpr int kRunMs = 100;
constexpr int kMaxPulses = 20; // periodically require two new full hot windows

enum class Console { Desktop, Pending, Login, LockHint, LockedLogin };
struct ConsoleFacts {
    bool named = false, loginWindow = false, lockSeen = false;
    int uid = -1, owner = -1;
    int ioLocked = -1;
    bool topLock = false, malformed = false, userOnConsole = false;
    unsigned logged = 0, lockedUsers = 0;
    unsigned otherRows = 0, inactiveRows = 0;

    bool confirmed() const {
        if (!lockSeen || ioLocked != 1 || malformed || logged != 1) return false;
        // On this 26C5035r tablet the sole locked user remains OnConsole.
        // Only accept that case with its own typed lock, one inactive
        // non-login row, and the root login window verified by state().
        if (userOnConsole)
            return lockedUsers == 1 && otherRows == 1 && inactiveRows == 1;
        return topLock || lockedUsers == 1;
    }

    Console state() const {
        // A session list can contain logged-in and logged-out users at once.
        // Only the top-level console and the device owner establish identity.
        if (named && loginWindow && uid == 0 && owner == 0)
            return confirmed() ? Console::LockedLogin : (lockSeen ? Console::LockHint : Console::Login);
        if (lockSeen) return Console::LockHint;
        if (named && !loginWindow && uid > 0 && owner == uid) return Console::Desktop;
        return Console::Pending;
    }
};

inline const char *consoleLabel(Console c) {
    switch (c) {
    case Console::Desktop: return "desktop";
    case Console::Login: return "login";
    case Console::LockHint: return "lock_hint";
    case Console::LockedLogin: return "locked_login";
    default: return "unconfirmed";
    }
}

class Detector {
    Sample last{};
    unsigned hot = 0;

    static bool busy(const Reading &a, const Reading &b, uint64_t elapsed, unsigned percent) {
        return a.id == b.id && b.cpuNs >= a.cpuNs &&
               b.cpuNs - a.cpuNs >= (elapsed * percent + 99) / 100;
    }

public:
    void reset() { last = {}; hot = 0; }

    // This function is also used for the short, fully released interval following
    // a pause. Never divide CPU time by the elapsed time spent stopped.
    static bool spinning(const Sample &a, const Sample &b, bool released) {
        if (!a.valid() || !b.valid() || b.nowNs <= a.nowNs) return false;
        const auto dt = b.nowNs - a.nowNs;
        if (released ? (dt < 75000000 || dt > 250000000)
                     : (dt < 500000000 || dt > 8000000000ULL)) return false;
        return busy(a.audio, b.audio, dt, 30) && busy(a.config, b.config, dt, 10);
    }

    bool observe(const Sample &s) {
        if (spinning(last, s, false)) {
            if (hot < 2) ++hot;
        } else {
            hot = 0;
        }
        last = s;
        return hot == 2;
    }
};
} // namespace tb_idle
