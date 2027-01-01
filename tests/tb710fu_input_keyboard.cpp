// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Tb710fuKeyboard.h"
#include "Tb710fuVirtualKeyboard.h"
#include <cassert>
#include <cstdio>

using namespace tb710fu_keyboard;

static void test_virtual_report()
{
    using namespace opd2515_kbd;
    const Keys keys = {4, 5, 6, 7, 8, 9};
    uint8_t feature[kKbdInjectReportLen] = {};
    encodeKbdSetKeyState(2, keys, kKbdMaxKeys, feature);
    KbdInjectDecoded decoded = {};
    assert(decodeKbdInjectReport(feature, decoded));
    assert(decoded.op == kKbdOpSetKeyState);

    uint8_t out[9];
    memset(out, 0xff, sizeof(out));
    tb710fu_vk::keyReport(decoded.mods, decoded.keys, out);
    const uint8_t expected[] = {3, 2, 0, 4, 5, 6, 7, 8, 9};
    static_assert(sizeof(out) == sizeof(expected));
    assert(!memcmp(out, expected, sizeof(out)));
    encodeKbdClearAll(feature);
    assert(decodeKbdInjectReport(feature, decoded));
    assert(decoded.op == kKbdOpClearAll);
}

static void test_shared_endpoint()
{
    SharedKeyboard state = {};
    Report last = {};
    unsigned count = 0;
    bool deliver = true;
    auto send = [&](const Report &bytes) {
        if (!deliver) return false;
        memcpy(last, bytes, sizeof(last));
        ++count;
        return true;
    };
    const Report up = {};
    const Report tap = {1, 0, 0x52};
    const Report media = {0, 0, 0, 0, 0, 0, 0, 0, 1};
    assert(state.submit(Source::Console, tap, send));
    assert(state.submit(Source::Pogo, media, send));
    // Virtual key-down, Globe and releases have separate report IDs and
    // must leave the cover's consumer byte and ownership intact.
    uint8_t screen[9], consumer[3];
    const Keys held = {0x52};
    tb710fu_vk::keyReport(1, held, screen);
    tb710fu_vk::consumerReport(0x029d, consumer);
    assert(screen[0] == 3 && screen[3] == 0x52 && consumer[0] == 4);
    tb710fu_vk::keyReport(0, nullptr, screen);
    tb710fu_vk::consumerReport(0, consumer);
    assert(screen[0] == 3 && !screen[3] && !consumer[1] && !consumer[2]);
    assert(state.owner == Source::Pogo && !memcmp(last, media, sizeof(last)));
    assert(!state.submit(Source::Console, up, send));
    assert(!state.submit(Source::Console, tap, send));
    assert(!state.submit(Source::Retry, up, send));
    assert(count == 2 && !memcmp(last, media, sizeof(last)));
    assert(state.submit(Source::Pogo, up, send));
    assert(state.submit(Source::Console, tap, send));
    assert(!state.submit(Source::Pogo, up, send)); // detach with no physical keys
    assert(state.owner == Source::Console);

    deliver = false;
    assert(!state.submit(Source::Console, up, send));
    assert(state.releasePending && state.owner == Source::Console);
    deliver = true;
    assert(state.submit(Source::Retry, up, send));
    assert(!state.releasePending && state.owner == Source::None);
    assert(!memcmp(last, up, sizeof(last)));

    assert(state.submit(Source::Console, tap, send));
    deliver = false;
    assert(!state.submit(Source::Console, up, send));
    deliver = true;
    assert(state.submit(Source::Pogo, media, send));
    assert(!state.submit(Source::Retry, up, send));
    assert(!memcmp(last, media, sizeof(last)));
    assert(state.submit(Source::Pogo, up, send));
}

static void test_queue()
{
    using namespace tb710fu_vk;
    Queue queue = {};
    Item item = {};
    for (unsigned cycle = 0; cycle < 3; ++cycle) {
        assert(!queue.pop(item));
        for (unsigned i = 0; i < Queue::capacity - 1; ++i)
            assert(queue.push({Action::Tap, 0, (uint8_t)i, {}}));
        assert(!queue.push({Action::SetKeys, 1, 0, {}}));
        assert(queue.push({Action::Clear, 0, 0, {}}));
        assert(!queue.push({Action::Clear, 0, 0, {}}));
        for (unsigned i = 0; i < Queue::capacity - 1; ++i) {
            assert(queue.pop(item));
            assert(item.type == Action::Tap && item.usage == i);
        }
        assert(queue.pop(item) && item.type == Action::Clear && !queue.count);
    }
}

static void test_screen_routing()
{
    using namespace opd2515_kbd;
    const KbdDirectRect left = {0, 0, 200, 200}, right = {800, 0, 1000, 200};
    KbdTouchSplitState split = {};
    const int32_t xs[] = {50, 500, 950}, ys[] = {50, 50, 50}, ids[] = {0, 1, 2};
    auto frame = splitTrackpadTouchesForDirectRects(split, left, right, 3, xs, ys, ids, nullptr);
    assert(frame.directCount == 2 && frame.tpCount == 1 && frame.tpIds[0] == 1);
    frame = splitTrackpadTouchesForDirectRects(split, left, right, 0, nullptr, nullptr, nullptr, nullptr);
    assert(frame.emitDirectTouch && frame.emitTrackpadFrame);
    assert(!frame.directCount && !frame.tpCount);
}

int main()
{
    test_virtual_report();
    test_shared_endpoint();
    test_queue();
    test_screen_routing();
    puts("PASS: keyboard reports, interleaved releases, queue wrap and OPD screen routing");
}
