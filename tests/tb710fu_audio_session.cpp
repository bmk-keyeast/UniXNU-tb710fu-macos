// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../tools/tb710fu-audio-idle/Session.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace tb_idle;
constexpr uint64_t ms = 1000000;
struct Fake {
    bool login = true, pending = false, refuse = false, failResume = false;
    bool locked = true, accessory = false;
    unsigned scans = 0, cooled = 0, independent = 0;
    int stops = 0, starts = 0, hot = 0, readings = 0;
    Identity mine{};
    Sample s{ms, {{313, 17, 53}, 0, true}, {{112, 7, 64}, 0, true}};

    Console console() const {
        return pending ? Console::Pending : login ?
            (locked ? Console::LockedLogin : Console::Login) : Console::Desktop;
    }
    bool idle(const Sample &) { assert(!mine.valid()); ++scans; return !accessory; }
    void response(bool quiet) { assert(!mine.valid()); quiet ? ++cooled : ++independent; }
    unsigned changes = 0;
    void unavailable(bool) { ++changes; }
    void report(bool pair) { if (pair) ++hot; }
    Sample sample() { ++readings; assert(!mine.valid()); return s; }
    bool pause(Sample now) {
        assert(login && now.audio.id == s.audio.id && !mine.valid());
        if (refuse) return false;
        mine = s.audio.id;
        ++stops;
        return true;
    }
    bool resume(Identity owner) {
        assert(mine.valid() && owner == mine);
        if (failResume) return false;
        if (s.audio.id == owner) ++starts;
        mine = {};
        return true;
    }
    Sample add(int wall = 1000, int audio = 770, int config = 320) {
        s.nowNs += wall * ms;
        s.audio.cpuNs += audio * ms;
        s.config.cpuNs += config * ms;
        return s;
    }
};

void windows() {
    for (bool named : {false, true}) for (bool login : {false, true}) for (bool lock : {false, true})
        for (int uid : {-1, 0, 501, 502}) for (int owner : {-1, 0, 501, 502}) {
            ConsoleFacts f{named, login, lock, uid, owner};
            assert(f.state() != Console::LockedLogin);
            f.logged = f.lockedUsers = 1;
            f.ioLocked = 1;
            auto s = f.state();
            assert((s == Console::LockedLogin) == (named && login && lock && uid == 0 && owner == 0));
            assert((s == Console::Login) == (named && login && !lock && uid == 0 && owner == 0));
            assert((s == Console::Desktop) == (named && !login && !lock && uid > 0 && owner == uid));
            if (!lock && s != Console::Login && s != Console::Desktop) assert(s == Console::Pending);
            f.userOnConsole = true;
            assert(f.state() != Console::LockedLogin);
            f.otherRows = f.inactiveRows = 1;
            assert(f.state() == s);
            f.lockedUsers = 0;
            assert(f.state() != Console::LockedLogin);
        }
    for (int kind = 0; kind < 12; ++kind) {
        Fake h;
        Detector d;
        assert(!d.observe(h.s));
        assert(!d.observe(h.add()));
        switch (kind) {
            case 0: h.add(1000, 299); break;
            case 1: h.add(1000, 800, 99); break;
            case 2: h.add(499); break;
            case 3: h.add(8001, 6000, 2000); break;
            case 4: h.add(); ++h.s.audio.id.micros; break;
            case 5: h.add(); ++h.s.config.id.seconds; break;
            case 6: h.add(); h.s.audio.cpuNs = 1; break;
            case 7: h.add(); h.s.config.cpuNs = 1; break;
            case 8: h.add(); h.s.audio.running = false; break;
            case 9: h.add(); h.s.audio.id.pid = 0; break;
            case 10: h.add(); h.s.config.running = false; break;
            case 11: h.add(); h.s.nowNs = 1; break;
        }
        assert(!d.observe(h.s));
        assert(!d.observe(h.add()));
    }
    Fake h;
    Detector d;
    assert(!d.observe(h.s));
    assert(!d.observe(h.add(1000, 300, 100)));
    assert(d.observe(h.add(1000, 300, 100)));
    const auto a = h.s;
    assert(!Detector::spinning(a, h.add(74, 50, 15), true));
    assert(Detector::spinning(a, h.add(26, 20, 10), true));
    assert(!Detector::spinning(a, h.add(151, 80, 20), true));
}

void replay() {
    // CPU time deltas in ms, with eligibility injected separately. A hot pair
    // alone is never proof of the console UID.
    for (int trace : {555, 560, 0}) {
        Fake h;
        Session<Fake> observe(h, false);
        assert(observe.tick() == 1000);
        h.add(trace == 555 ? 7000 : 6000, trace == 555 ? 4710 : trace ? 4670 : 0,
              trace == 555 ? 1950 : trace ? 1960 : 0);
        assert(observe.tick() == 1000 && !h.hot);
        h.add(6000, trace == 555 ? 4680 : trace ? 4670 : 0,
              trace == 555 ? 1940 : trace ? 2000 : 0);
        assert(observe.tick() == 1000 && h.hot == (trace != 0));
        assert(!h.stops && !h.starts);
    }
}

static void interactionRelease() {
    for (int phase = 0; phase < 6; ++phase) {
        Fake h;
        Session<Fake> s(h, true);
        assert(s.tick() == kObserveMs);
        h.add();
        assert(s.tick() == kObserveMs);
        if (phase == 0) {
            // A pending second hot window alone can no longer authorize a stop.
            assert(s.releaseForInteraction());
            h.add();
            assert(s.tick() == kObserveMs && !h.stops);
            h.add();
            assert(s.tick() == kObserveMs && !h.stops);
            continue;
        }
        h.add();
        assert(s.tick() == kTrialMs && h.mine.valid());
        if (phase == 1) {
            h.add(kTrialMs, 0, 0);
            assert(s.tick() == kRunMs);
            h.add(kRunMs, 77, 32);
            assert(s.tick() == kHoldMs && h.mine.valid());
        } else if (phase == 2) {
            h.add(kTrialMs, 0, 90);
            assert(!s.tick() && h.independent == 1);
        } else if (phase == 3) {
            assert(s.power(PowerNotice::Sleep));
        } else if (phase == 4) {
            h.failResume = true;
            assert(!s.releaseForInteraction() && h.mine.valid());
            h.failResume = false;
        }
        const int reads = h.readings;
        assert(s.releaseForInteraction() && s.releaseForInteraction());
        assert(!h.mine.valid() && h.starts == h.stops && reads == h.readings);
        for (int n = 0; n < 2; ++n) {
            h.add();
            assert(s.tick() == ((phase == 2 || phase == 3) ? 0 : kObserveMs));
            assert(!h.mine.valid());
        }
    }
}

int main() {
    interactionRelease();
    windows();
    replay();
    for (bool control : {false, true}) {
        struct LockSurvey : Fake {
            bool hint = false;
            Console console() const { return hint ? Console::LockHint : Fake::console(); }
        } h;
        Session<LockSurvey> s(h, control);
        h.locked = false;
        for (bool hint : {false, true}) {
            h.hint = hint;
            for (unsigned i = 1; i <= 8; ++i) {
                assert(s.tick() == (i < 7 ? kObserveMs : 0));
                h.add();
            }
        }
        assert(h.hot == 2 && h.readings == 14 && !h.stops && !h.scans);
        h.hint = false;
        h.locked = true;
        assert(s.tick() == kObserveMs);
        h.add();
        assert(s.tick() == kObserveMs && !h.stops);
        h.accessory = true;
        h.add();
        assert(s.tick() == (control ? 30000 : kObserveMs));
        assert(!h.stops && h.scans == 1);
        if (!control) {
            for (int i = 1; i <= 30; ++i) {
                h.add();
                assert(s.tick() == kObserveMs && !h.stops);
                assert(h.scans == (i == 30 ? 2u : 1u));
            }
        }
        assert(s.reset());
        h.accessory = false;
        for (int i = 1; i <= 8; ++i) {
            h.add(i > 6 ? 5000 : 1000, 0, 0);
            assert(s.tick() == (i >= 6 ? 5000 : kObserveMs));
        }
        h.add(5000,3500,1100);
        assert(s.tick() == 5000);
        h.add(5000,3500,1100);
        assert(s.tick() == (control ? kTrialMs : kObserveMs));
        h.hint = true;
        h.add(900,0,0);
        assert(s.tick() == kObserveMs && h.starts == int(control) && !h.mine.valid());
    }
    puts("PASS bounded lock survey, cold login, accessory veto, quiet backoff and session changes");
    {
        Fake h;
        Session<Fake> s(h, true);
        h.pending = true;
        for (int msWait : {250, 500, 1000, 2000, 4000, 8000, 0}) assert(s.tick() == msWait);
        assert(!h.readings && s.reset());
        assert(s.tick() == 250);
        h.pending = false;
        h.s.config.running = false;
        for (int msWait : {1000, 2000, 4000, 8000, 16000, 30000, 30000}) assert(s.tick() == msWait);
        assert(h.changes == 1 && !h.stops);
        h.s.config.running = true;
        assert(s.tick() == 1000 && h.changes == 2);
        h.pending = true;
        assert(s.tick() == 250);
        h.pending = h.login = false;
        assert(!s.tick());
    }
    for (int scenario = 0; scenario < 19; ++scenario) {
        Fake h;
        Session<Fake> s(h, true);
        h.login = false;
        assert(!s.tick() && !h.readings);
        h.login = true;
        assert(s.tick() == 1000);
        h.add();
        assert(s.tick() == 1000 && !h.stops);
        h.add();
        h.refuse = scenario == 0;
        if (h.refuse) {
            assert(s.tick() == 1000 && s.reset() && !h.stops && !h.starts);
            continue;
        }
        assert(s.tick() == kTrialMs && h.stops == 1 && h.hot == 1);
        h.add(kTrialMs, 0, 0);
        if (scenario == 1) {
            h.login = false;
            assert(!s.tick() && h.starts == 1 && h.readings == 3);
        } else if (scenario == 2) {
            ++h.s.audio.id.micros;
            assert(s.tick() == 1000 && !h.starts);
        } else if (scenario == 3) {
            h.failResume = true;
            assert(s.tick() < 0 && !h.starts);
            h.failResume = false;
            assert(s.reset() && h.starts == 1);
        } else if (scenario == 4) {
            assert(s.reset() && s.reset() && h.starts == 1);
        } else if (scenario == 5) {
            for (int i = 1; i < kMaxPulses; ++i) {
                assert(s.tick() == kRunMs && h.starts == i);
                h.add(kRunMs, 77, 32);
                assert(s.tick() == kHoldMs && h.stops == i + 1);
                h.add(kHoldMs, 0, 0);
            }
            assert(s.tick() == 1000 && h.starts == kMaxPulses && h.scans == kMaxPulses);
            h.add();
            assert(s.tick() == 1000 && h.stops == kMaxPulses);
        } else if (scenario == 13 || scenario == 14) {
            assert(s.power(scenario == 13 ? PowerNotice::Sleep : PowerNotice::Query));
            assert(h.starts == 1 && !h.mine.valid());
            assert(s.reset() && s.sleeping());
            assert(!s.tick() && h.readings == 3);
            assert(s.power(PowerNotice::Query) && s.sleeping());
            h.add(60000, 0, 0);
            assert(s.power(PowerNotice::Awake));
            assert(!s.sleeping() && s.tick() == kObserveMs);
            h.add();
            assert(s.tick() == kObserveMs && h.stops == 1);
            h.add();
            assert(s.tick() == kTrialMs && h.stops == 2);
            assert(s.reset() && h.starts == 2);
        } else if (scenario == 15) {
            h.add(0, 0, 16); // exactly 8% is too busy
            assert(s.tick() == 0 && h.independent == 1 && h.starts == 1);
            for (int i = 0; i < 5; ++i) { h.add(); assert(!s.tick()); }
            assert(h.stops == 1 && s.reset() && s.tick() == kObserveMs);
        } else if (scenario == 16) {
            h.add(0, 0, 15);
            assert(s.tick() == kRunMs && h.cooled == 1);
            h.add(kRunMs, 77, 32);
            h.accessory = true; // appeared after the first short probe
            assert(s.tick() == 30000 && h.starts == 1 && h.stops == 1 && h.scans == 2);
        } else if (scenario == 17) {
            assert(s.tick() == kRunMs);
            h.add(kRunMs, 77, 32);
            assert(s.tick() == kHoldMs);
            h.add(kHoldMs, 1, 125);
            assert(!s.tick() && h.independent == 1 && h.cooled == 1 && h.starts == 2);
        } else if (scenario == 18) {
            --h.s.config.cpuNs;
            assert(s.tick() == kObserveMs && !h.independent && !h.cooled);
        } else if (scenario >= 10) {
            if (scenario == 10) h.add(0, 40, 0);
            if (scenario == 11) h.add(60000, 0, 0);
            if (scenario == 12) h.s.audio.cpuNs = 0;
            assert(s.tick() == 1000 && h.starts == 1);
            h.add();
            assert(s.tick() == 1000 && h.stops == 1);
        } else {
            assert(s.tick() == kRunMs && h.starts == 1);
            h.add(kRunMs, scenario == 6 ? 0 : 77, scenario == 7 ? 0 : 32);
            if (scenario == 8) ++h.s.config.id.pid;
            if (scenario == 9) ++h.s.audio.id.pid;
            assert(s.tick() == 1000 && h.stops == 1);
        }
        assert(!h.mine.valid());
    }
    puts("PASS audio pair: console, identity, two intervals, cooldown, recovery, sleep, replay");
}
