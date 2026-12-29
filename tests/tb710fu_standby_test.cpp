// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../package/Tb710fuInput/Tb710fuStandby.h"
#include "../package/GopPanelPower.h"
#include <cassert>
#include <cstdio>

static void panelPower()
{
    Tb710fuPanelPower panel{};
    bool masked = false;
    unsigned off = 0, on = 0;
    auto mask = [&](bool quiet) { assert(masked != quiet); masked = quiet; };
    auto send = [&](unsigned cmd) {
        assert(masked && !panel.canSwitch());
        if (cmd == 0x28) {
            ++off;
            return 5u; // Display Off might have latched despite a timeout.
        }
        assert(cmd == 0x29);
        return ++on < 3 ? 5u : 1u;
    };
    assert(panel.canSwitch() && panel.resume(send, mask) == 0);
    assert(panel.suspend(send, mask) == 5 && masked && !panel.canSwitch());
    assert(panel.suspend(send, mask) == 0 && off == 1);
    assert(panel.resume(send, mask) == 5 && on == 2 && !masked && !panel.canSwitch());
    assert(panel.resume(send, mask) == 1 && on == 3 && !masked && panel.canSwitch());
    assert(panel.resume(send, mask) == 0 && on == 3 && !masked);
    auto ok = [](unsigned) { return 1u; };
    assert(panel.suspend(ok, mask) == 1 && !panel.canSwitch());
    assert(panel.resume(ok, mask) == 1 && panel.canSwitch());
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
