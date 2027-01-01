// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Tb710fuVirtualKeyboard.h"
#include <cassert>
#include <cstdio>

static void accessibilityChord()
{
    using namespace tb710fu_vk;
    constexpr uint8_t pair = AccessibilityChord::volume;
    constexpr uint8_t power = TB710FU_KEY_SAMPLE_POWER;
    constexpr uint8_t up = TB710FU_KEY_SAMPLE_VOLUME_UP;
    constexpr uint8_t down = TB710FU_KEY_SAMPLE_VOLUME_DOWN;
    constexpr uint64_t ms = 1000000ull;
    AccessibilityChord s{};
    // Do not fire if the pair was already held at startup.
    for (int i=0; i<160; ++i) assert(!s.update(pair,pair,true,i*10*ms));
    assert(!s.update(0,0,true,1700*ms));
    assert(!s.update(up,up,true,1710*ms) && s.filter(up) == up);
    assert(!s.update(up,pair,true,1720*ms) && s.filter(up) == up);
    assert(!s.update(pair,pair,true,1730*ms) && s.filter(pair) == 0);
    assert(s.filter(pair | power) == power);
    for (int i=1; i<=300; ++i)
        assert(s.update(pair,pair,true,(1730+i*10)*ms) == (i == 120));
    assert(!s.update(down,down,true,4740*ms) && !s.filter(down));
    assert(!s.update(0,0,true,4750*ms) && s.filter(up) == up);

    for (unsigned abort=0; abort<6; ++abort) {
        s={};
        assert(!s.update(0,0,true,10*ms));
        assert(!s.update(pair,pair,true,20*ms));
        assert(!s.update(pair,pair,true,30*ms));
        if (abort == 0) assert(!s.update(pair,pair,false,40*ms)); // display off
        if (abort == 1) assert(!s.update(pair,pair|power,true,40*ms));
        if (abort == 2) assert(!s.update(pair,up,true,40*ms)); // bounce on release
        if (abort == 3) assert(!s.update(pair,pair,true,140*ms)); // sampling gap
        if (abort == 4) assert(!s.update(pair,pair,true,10*ms)); // time reversal
        if (abort == 5) s.cancel(); // bus failure
        for (int i=0; i<160; ++i) assert(!s.update(pair,pair,true,(150+i*10)*ms));
        assert(!s.filter(down));
        assert(!s.update(0,0,true,1760*ms) && s.filter(down) == down);
    }
    // A volume key already held on its own must not become a shortcut.
    for (int i=0; i<30; ++i) assert(!s.update(up,up,true,(1770+i*10)*ms));
    for (int i=0; i<160; ++i) assert(!s.update(pair,pair,true,(2070+i*10)*ms));
    assert(s.filter(pair) == pair);

    const auto tap=AccessibilityChord::tap();
    uint8_t key[6]={uint8_t(tap.usage)}, report[9];
    keyReport(tap.mods,key,report);
    assert(tap.type == AccessibilityChord::event && report[0]==3 && report[1]==12 && report[3]==62);
    for (unsigned i=4; i<9; ++i) assert(!report[i]);
    keyReport(0,nullptr,report);
    for (unsigned i=1; i<9; ++i) assert(!report[i]);
}

static void rejectedReleases()
{
    using namespace tb710fu_vk;
    using namespace opd2515_kbd;
    Queue queue{};
    Delivery delivery{};
    Item next{};
    uint8_t key[] = {4, 0, 0, 0, 0, 0};
    unsigned calls = 0;
    auto send = [&](const uint8_t *p, unsigned n) {
        ++calls;
        if (calls == 1) return n == 9 && p[0] == keyId && p[3] == 4;
        // Only releases are allowed after a failed transition.
        for (unsigned i = 1; i < n; ++i) assert(!p[i]);
        return calls > 3;
    };
    kbdWatchdogOnKeyState(delivery.state, 2, key, 1);
    delivery.publish(send);
    assert(delivery.accepted && !delivery.mayTap());
    kbdWatchdogOnClear(delivery.state);
    assert(queue.push({Action::Tap, 0, 4, {}}));
    for (unsigned i = 0; i < 2; ++i) {
        delivery.publish(send);
        assert(delivery.accepted && !delivery.next(queue, next));
    }
    delivery.publish(send);
    assert(!delivery.accepted && delivery.mayTap() && delivery.next(queue, next));
    assert(next.type == Action::Tap && next.usage == 4);
    calls = 1;
    assert(queue.push({Action::ConsumerTap, 0, 0x29d, {}}));
    for (unsigned i = 0; i < 2; ++i) {
        delivery.clearConsumer(send);
        assert(!delivery.next(queue, next));
    }
    delivery.clearConsumer(send);
    assert(delivery.next(queue, next) && next.usage == 0x29d);

    // A rejected key-down followed by sleep cannot turn into a delayed press.
    kbdWatchdogOnKeyState(delivery.state, 2, key, 2);
    delivery.publish([](const uint8_t *, unsigned) { return false; });
    assert(!delivery.state.hasActiveInput && delivery.blocked());
    delivery.publish(send);
    assert(!delivery.blocked() && !delivery.accepted);
}

int main()
{
    rejectedReleases();
    accessibilityChord();
    using namespace tb710fu_vk;
    using namespace opd2515_kbd;
    // Parse the actual HID descriptor. Each top-level collection has its
    // own report ID and the array sizes match the bytes submitted to IOHID.
    unsigned id = 0, bits = 0, count = 0, lengths[5] = {};
    for (unsigned i = 0; i < sizeof(descriptor);) {
        unsigned op = descriptor[i++];
        const unsigned n = (op & 3u) == 3 ? 4 : op & 3u;
        assert(n <= sizeof(descriptor) - i);
        unsigned val = 0;
        for (unsigned j = 0; j < n; ++j) val |= unsigned(descriptor[i++]) << (8 * j);
        if (op == 0x85) { id = val; assert(id == 3 || id == 4); }
        if (op == 0x75) bits = val;
        if (op == 0x95) count = val;
        if (op == 0x81) lengths[id] += bits * count;
    }
    assert(lengths[keyId] == 64 && lengths[consumerId] == 16);
    uint8_t wire[kKbdInjectReportLen], consumer[3], report[9];
    KbdInjectDecoded decoded{};
    encodeKbdConsumerTap(0x029d, wire);
    assert(decodeKbdInjectReport(wire, decoded) && decoded.consumerUsage == 0x029d);
    consumerReport(decoded.consumerUsage, consumer);
    assert(consumer[0] == 4 && consumer[1] == 0x9d && consumer[2] == 2);
    consumerReport(0, consumer);
    assert(consumer[0] == 4 && !consumer[1] && !consumer[2]);
    wire[4] ^= 0x01;
    assert(!decodeKbdInjectReport(wire, decoded));

    const uint8_t keys[] = {4, 5, 6, 7, 8, 9};
    KbdWatchdogState state{};
    kbdWatchdogOnKeyState(state, 3, keys, 0);
    keyReport(state.activeMods, state.activeKeys, report);
    assert(report[0] == 3 && report[1] == 3 && !report[2] && !memcmp(report + 3, keys, 6));
    for (unsigned i = 1; i <= 10; ++i) {
        assert(!kbdWatchdogCheckTimeout(state, i * 1500));
        kbdWatchdogOnKeyState(state, 3, keys, i * 1500);
    }
    assert(!kbdWatchdogCheckTimeout(state, 17999));
    assert(kbdWatchdogCheckTimeout(state, 18000));
    keyReport(state.activeMods, state.activeKeys, report);
    for (unsigned i = 1; i < sizeof(report); ++i) assert(!report[i]);
    assert(!kbdWatchdogCheckTimeout(state, 20000) && state.watchdogReleases == 1);
    assert(waitMs(5999, rectTimeoutMs) == 1 && !waitMs(6000, rectTimeoutMs));

    Queue queue{};
    Item item{};
    for (unsigned loops = 0; loops < 5; ++loops) {
        for (unsigned i = 0; i < Queue::capacity - 1; ++i) {
            item.type = Action::SetKeys; item.mods = static_cast<uint8_t>(i + 1);
            assert(queue.push(item));
        }
        assert(!queue.push(item));
        item.type = Action::Clear;
        assert(queue.push(item) && !queue.push(item));
        for (unsigned i = 0; i < Queue::capacity - 1; ++i)
            assert(queue.pop(item) && item.type == Action::SetKeys && item.mods == i + 1);
        assert(queue.pop(item) && item.type == Action::Clear && !queue.pop(item));
    }
    VolumeMapping vol{};
    constexpr auto pwr = TB710FU_KEY_SAMPLE_POWER, up = TB710FU_KEY_SAMPLE_VOLUME_UP, down = TB710FU_KEY_SAMPLE_VOLUME_DOWN;
    assert(vol.map(pwr | up, false) == (pwr | up));
    assert(vol.map(up, true) == up); // rotated while held
    assert(vol.map(0, true) == 0);
    assert(vol.map(down, true) == up);
    assert(vol.map(pwr | down, false) == (pwr | up));
    assert(vol.map(up | down, false) == (up | down));
    assert(vol.map(pwr, false) == pwr);
    assert(vol.map(down, false) == down);
    puts("PASS: virtual HID, globe, 6KRO, lease, queue overflow and volume rotation");
}
