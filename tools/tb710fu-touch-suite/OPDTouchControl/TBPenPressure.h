// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// The board publishes Tip Pressure on the Digitizer page. Apple's callback
// also provides the element limits. Keep only the peak and contact count.
struct TBPenPressure {
    int maximum = 0, peak = 0, contacts = 0;
    bool down = false;

    void accept(uint32_t page, uint32_t usage, int64_t low, int64_t high, int64_t value) {
        if (page != 13 || usage != 0x30 || low || (high != 8191 && high != 4095) ||
            value < 0 || value > high || (maximum && maximum != high)) return;
        maximum = int(high);
        if (value > peak) peak = int(value);
        if (value && !down) ++contacts;
        down = value > 0;
    }
};
