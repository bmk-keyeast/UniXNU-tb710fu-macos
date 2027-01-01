// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include "Opd2515KbdProto.h"
extern "C" {
#include "Tb710fuHid.h"
}

namespace tb710fu_keyboard {

// Use array references at the HID boundary. An eight-byte boot report must
// never decay to a pointer and be read as a nine-byte Pogo report.
using Report = uint8_t[TB710FU_HID_KEYBOARD_BYTES];
using Keys = uint8_t[opd2515_kbd::kKbdMaxKeys];
static_assert(sizeof(Report) == 2 + sizeof(Keys) + 1, "unexpected keyboard layout");

enum class Source : uint8_t { None, Pogo, Console, Retry };

// The physical keyboard and console share only the Pogo report. The
// independent screen endpoint never submits here. The caller holds the
// report lock across dispatch and owner publication.
struct SharedKeyboard {
    Source owner;
    bool releasePending;

    template <class Send>
    bool submit(Source source, const Report &report, Send send)
    {
        const Report empty = {};
        const bool release = memcmp(report, empty, sizeof(report)) == 0;
        if (source == Source::Retry) {
            // The worker may have observed a failed release before another
            // writer acquired the lock and superseded it.
            if (!release || !__atomic_load_n(&releasePending, __ATOMIC_RELAXED)) return false;
        } else if (release) {
            if (owner != source) return false;
        } else if (owner != Source::None && owner != source && source != Source::Pogo) {
            return false;
        }
        if (!send(report)) {
            if (release) __atomic_store_n(&releasePending, true, __ATOMIC_RELEASE);
            return false;
        }
        __atomic_store_n(&releasePending, false, __ATOMIC_RELEASE);
        owner = release ? Source::None : source;
        return true;
    }
};

} // namespace tb710fu_keyboard
