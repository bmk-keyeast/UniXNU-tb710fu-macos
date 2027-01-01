// SPDX-License-Identifier: BSD-2-Clause-Patent
// TB710FU virtual device. Report IDs follow OPD2515TouchHid.cpp in the
// OPPO Pad Mini release. The physical Pogo keyboard keeps its 9-byte ABI.
#pragma once
#include "Opd2515KbdProto.h"
extern "C" {
#include "Tb710fuKeys.h"
}

namespace tb710fu_vk {
constexpr uint8_t keyId = 3u, consumerId = 4u;
constexpr uint8_t descriptor[] = {
    0x05,0x01, 0x09,0x06, 0xa1,0x01, 0x85,keyId,
    0x05,0x07, 0x19,0xe0, 0x29,0xe7, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x08, 0x81,0x02, 0x95,0x01, 0x75,0x08, 0x81,0x01,
    0x95,0x06, 0x15,0x00, 0x26,0xff,0x00, 0x19,0x00, 0x2a,0xff,0x00, 0x81,0x00, 0xc0,
    0x05,0x0c, 0x09,0x01, 0xa1,0x01, 0x85,consumerId,
    0x15,0x00, 0x26,0xff,0x03, 0x19,0x00, 0x2a,0xff,0x03,
    0x75,0x10, 0x95,0x01, 0x81,0x00, 0xc0
};

// These actions are internal. Feature report 7 keeps its wire opcodes.
enum class Action : uint8_t { Tap, Gesture, SetKeys, Clear, ConsumerTap, Accessibility };

struct Item {
    Action type;
    uint8_t mods;
    uint16_t usage;
    uint8_t keys[6];
};

// Protected by gKbdQueueLock. Reserve room for a release if the UI outruns
// the worker. An explicit failure lets the caller resynchronise.
struct Queue {
    static constexpr unsigned capacity = 64u;
    Item items[capacity];
    unsigned head, count;
    bool push(const Item &item) {
        const bool release = item.type == Action::Clear ||
            (item.type == Action::SetKeys && !item.mods && !opd2515_kbd::packKeys6(item.keys));
        if (count >= capacity - (release ? 0u : 1u)) return false;
        items[(head + count) % capacity] = item;
        ++count;
        return true;
    }
    bool pop(Item &item) {
        if (!count) return false;
        item = items[head];
        head = (head + 1u) % capacity;
        --count;
        return true;
    }
};

inline void consumerReport(uint16_t usage, uint8_t (&out)[3]) {
    out[0] = consumerId;
    out[1] = static_cast<uint8_t>(usage);
    out[2] = static_cast<uint8_t>(usage >> 8);
}

inline void keyReport(uint8_t mods, const uint8_t *keys, uint8_t (&out)[9]) {
    out[0] = keyId;
    out[1] = mods;
    out[2] = 0;
    for (unsigned i = 0; i < 6; ++i) out[3 + i] = keys ? keys[i] : 0u;
}

// One worker owns both virtual collections. A failed transition leaves
// only a release to retry. Never resurrect an old press after sleep or
// after a later key-up has been queued.
struct Delivery {
    opd2515_kbd::KbdWatchdogState state;
    bool releaseKeys, releaseConsumer;
    uint64_t accepted;

    bool blocked() const { return releaseKeys || releaseConsumer; }
    bool mayTap() const { return !blocked() && !state.hasActiveInput; }

    template <class Send>
    void publish(Send send) {
        uint8_t report[9];
        keyReport(state.activeMods, state.activeKeys, report);
        releaseKeys = !send(report, sizeof report);
        if (releaseKeys) {
            opd2515_kbd::kbdWatchdogOnClear(state);
        } else {
            accepted = (uint64_t(state.activeMods) << 48) | opd2515_kbd::packKeys6(state.activeKeys);
        }
    }

    template <class Send>
    void clearConsumer(Send send) {
        uint8_t report[3];
        consumerReport(0, report);
        releaseConsumer = !send(report, sizeof report);
    }

    bool next(Queue &queue, Item &item) const {
        return !blocked() && queue.pop(item);
    }
};

struct VolumeMapping {
    bool held, swap;
    uint8_t map(uint8_t sample, bool requested) {
        constexpr uint8_t down = TB710FU_KEY_SAMPLE_VOLUME_DOWN, up = TB710FU_KEY_SAMPLE_VOLUME_UP;
        if (!held) swap = requested;
        held = (sample & (down | up)) != 0;
        if (!swap || !held) return sample;
        return static_cast<uint8_t>((sample & ~(down | up)) |
            ((sample & down) ? up : 0u) | ((sample & up) ? down : 0u));
    }
};

// Physical alternative to attaching a keyboard for Apple's Accessibility
// Shortcuts panel. Does not select an option or handle any login data.
// No dependency on the per-user control panel. Requires a fully released
// sample after boot, resume, a bus failure, or either button coming up.
struct AccessibilityChord {
    static constexpr uint8_t volume = TB710FU_KEY_SAMPLE_VOLUME_UP | TB710FU_KEY_SAMPLE_VOLUME_DOWN;
    static constexpr Action event = Action::Accessibility; // Internal queue only. No new input-report command.
    static constexpr uint64_t joinNs = 150000000ull;
    static constexpr uint64_t holdNs = 1200000000ull;
    static constexpr uint64_t gapNs = 100000000ull;
    enum Phase { blocked, ready, first, holding } phase;
    uint64_t since, last;
    bool suppress;

    static Item tap() {
        Item item = {};
        item.type = event;
        item.mods = 0x0c; // Left Option + Left Command
        item.usage = 0x3e; // F5
        return item;
    }
    void cancel() {
        phase = blocked;
        since = last = 0;
        // Once a chord owns both keys, never turn a partial release into
        // a fresh volume press. Keep masking until the pair is released.
    }
    bool update(uint8_t stable, uint8_t raw, bool awake, uint64_t now) {
        if (!awake || ((raw | stable) & TB710FU_KEY_SAMPLE_POWER)) {
            cancel();
            return false;
        }
        if (!((stable | raw) & volume)) {
            phase = ready;
            suppress = false;
            last = now;
            return false;
        }
        if (phase == blocked) return false;
        if (now < last || now - last > gapNs) {
            cancel();
            return false;
        }
        last = now;
        if (phase == holding) {
            if ((stable & raw & volume) != volume) { cancel(); return false; }
            if (now - since < holdNs) return false;
            cancel();
            return true;
        }
        if (phase == ready) {
            phase = first;
            since = now;
        }
        if (now - since > joinNs) { cancel(); return false; }
        if ((stable & raw & volume) == volume) {
            phase = holding;
            since = now;
            suppress = true;
        }
        return false;
    }
    uint8_t filter(uint8_t sample) const {
        return suppress ? uint8_t(sample & ~volume) : sample;
    }
};

// UI refreshes visible direct-touch rectangles every 2 s. Give the application
// two missed heartbeats before returning the region to normal gesture routing.
constexpr uint64_t rectTimeoutMs = 6000u;
inline unsigned waitMs(uint64_t now, uint64_t deadline) {
    return now >= deadline ? 0u : static_cast<unsigned>(deadline - now);
}
} // namespace tb710fu_vk
