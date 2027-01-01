// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb710fuInput/Tb710fuStandby.h"
#include "../package/GopPanelPower.h"
#include <cassert>
#include <cstdio>

static void panelPower()
{
    Tb710fuPanelPower panel{};
    bool masked = false;
    unsigned off = 0, on = 0, starts = 0;
    auto mask = [&](bool quiet) { assert(masked != quiet); masked = quiet; };
    auto start = [&] { assert(masked && !panel.canSwitch()); ++starts; return true; };
    auto send = [&](unsigned cmd) {
        assert(masked && !panel.canSwitch());
        if (cmd == 0x28) {
            ++off;
            return 5u; // Display Off might have latched despite a timeout.
        }
        assert(cmd == 0x29);
        return ++on < 2 ? 5u : 1u;
    };
    assert(panel.canSwitch() && panel.resume(send, mask, start) == 0 && !starts);
    assert(panel.suspend(send, mask) == 5 && masked && !panel.canSwitch());
    assert(panel.suspend(send, mask) == 0 && off == 1 && !panel.needsWakeRetry());
    assert(panel.resume(send, mask, start) == 5 && on == 1 && !masked && !panel.canSwitch());
    assert(panel.needsWakeRetry());
    assert(panel.resume(send, mask, start) == 1 && on == 2 && !masked && panel.canSwitch());
    assert(panel.resume(send, mask, start) == 0 && on == 2 && !masked && starts == 2);
    auto ok = [](unsigned) { return 1u; };
    assert(panel.suspend(ok, mask) == 1 && !panel.canSwitch());
    assert(panel.resume(ok, mask, [] { return false; }) == 1 && panel.needsWakeRetry());
    assert(!panel.canSwitch() && !masked);
    assert(panel.suspend(ok, mask) == 1 && !panel.needsWakeRetry());
    starts = 0;
    assert(panel.resume(ok, mask, [&] { return ++starts == 2; }) == 1);
    assert(panel.canSwitch() && !masked && starts == 2);
}

static void darkFetch()
{
    static uint32_t mdp[0x19000 / 4], before[0x19000 / 4];
    auto at = [](unsigned c, unsigned off) -> uint32_t & { return mdp[(0x15000 + c * 0x1000 + off) / 4]; };
    at(0, 0xf4) = 0x6; at(0, 0xfc) = 0x30000; at(0, 0x00) = 0x2; at(0, 0x44) = 0x5; at(0, 0x14) = 0x99;
    at(1, 0xf4) = 0x1; at(1, 0xfc) = 0x10; at(1, 0x10) = 1u << 24; // DisplayPort
    __builtin_memcpy(before, mdp, sizeof(mdp));

    Tb710fuDarkFetch dark{};
    assert(dark.off(mdp));
    assert(at(0, 0x00) == 1u << 24 && at(0, 0x04) == 1u << 24 && at(0, 0x44) == 0 && at(0, 0x08) == 0);
    assert(at(0, 0xfc) == 0 && at(0, 0x14) == 0x99 && at(0, 0x18) == ((1u << 6) | (1u << 7) | (1u << 17)));
    assert(!__builtin_memcmp(&at(1, 0), &before[0x16000 / 4], 0x1000));
    at(0, 0x18) = 0;
    assert(dark.off(mdp) && at(0, 0x18) == 0); // a second call must not save the dark state
    dark.on(mdp);
    assert(at(0, 0x18) == ((1u << 6) | (1u << 7) | (1u << 17)));
    at(0, 0x18) = 0;
    assert(!__builtin_memcmp(mdp, before, sizeof(mdp)));

    static uint32_t idle[0x19000 / 4];
    assert(!dark.off(idle) && !idle[0x15018 / 4]); // nothing staged: leave the engine alone
}

int main()
{
    Tb710fuTouchResume touch{};
    touch.park(false);
    const auto entered = touch.ticket();
    touch.park(true);
    const auto restored = touch.ticket();
    assert(!touch.ready(entered) && touch.ready(restored));
    const auto settling = touch.ticket();
    assert(!touch.ready(restored) && !touch.ready(settling));
    touch.park(false);
    assert(touch.ready(touch.ticket()) && !touch.consume(settling));
    assert(touch.consume(touch.ticket()) && !touch.consume(touch.ticket()));
    Tb710fuWakeCycle cycle{};
    assert(!cycle.restored(9));
    cycle.begin(9);
    cycle.begin(9);
    assert(!cycle.restored(9));
    assert(cycle.restored(10)); // actual restore, both power-on messages
    assert(cycle.restored(10));
    cycle.finish();
    cycle.begin(10);
    assert(!cycle.restored(10)); // automatic return from dark, previous PON is stale
    cycle.finish();
    assert(!cycle.restored(11)); // WillNotSleep or duplicate HasPoweredOn
    cycle.begin(UINT32_MAX);
    assert(cycle.restored(0));
    panelPower();
    darkFetch();
    Tb710fuWakeFilter key{};
    for (int n = 0; n != 50; ++n) assert(!key.sample(true, true));
    assert(!key.sample(false, false));
    assert(!key.sample(true, true));
    assert(!key.sample(true, false));
    assert(!key.sample(true, true));
    assert(!key.sample(false, true));
    assert(!key.sample(true, true));
    assert(!key.sample(true, false));
    assert(!key.sample(true, true));
    assert(key.sample(true, true));
    key = {};
    assert(!key.sample(true, true));
    assert(!key.sample(true, true));
    std::puts("PASS standby PON, debounce, bus errors and dual-DSI sleep recovery");
}
