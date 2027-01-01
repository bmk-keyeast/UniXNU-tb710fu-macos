// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../OPDTouchControl/TBPenPressure.h"
#include <cassert>
#include <cstdio>

int main() {
    TBPenPressure force;
    force.accept(1, 0x30, 0, 8191, 3000);
    force.accept(13, 0x42, 0, 8191, 1);
    force.accept(13, 0x30, 0, 8191, 8192);
    force.accept(13, 0x30, 0, 8191, -1);
    assert(!force.maximum && !force.peak && !force.contacts);
    force.accept(13, 0x30, 0, 8191, 0);
    assert(!force.contacts);
    for (int v = 1; v <= 8191; ++v) {
        force.accept(13, 0x30, 0, 8191, v);
        assert(force.peak == v && force.contacts == 1);
    }
    force.accept(13, 0x30, 0, 8191, 0);
    force.accept(13, 0x30, 0, 4095, 1000);
    assert(force.contacts == 1 && !force.down);
    force.accept(13, 0x30, 0, 8191, 1);
    assert(force.contacts == 2 && force.peak == 8191);
    TBPenPressure old;
    old.accept(13, 0x30, 0, 4095, 4095);
    old.accept(13, 0x30, 0, 4095, 4096);
    assert(old.maximum == 4095 && old.peak == 4095 && old.contacts == 1);
    puts("PASS: native pen pressure, element bounds and contacts");
}
