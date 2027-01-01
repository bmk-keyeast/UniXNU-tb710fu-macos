// SPDX-License-Identifier: BSD-2-Clause-Patent
// No UI, IPC, system accounts, or authorization callbacks.
#include "../OPDUnlock/Plugin/OPDUnlockPresentation.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <thread>

using opd_unlock::UnlockPresentation;

int main() {
    UnlockPresentation missing;
    assert(missing.markReady());
    assert(!missing.markReady());
    assert(missing.deactivate());
    assert(missing.deactivated());
    assert(!missing.takeTouchRelease());
    missing.destroy();
    assert(!missing.active() && !missing.deactivated());

    // All orderings in which acquisition precedes the first window callback.
    // Deactivation is optional when destroy wins the race.
    enum Event { reply, window, deactivate, destroy };
    std::array<Event, 4> order = {reply, window, deactivate, destroy};
    unsigned permutations = 0;
    do {
        if (std::find(order.begin(), order.end(), window) < std::find(order.begin(), order.end(), reply))
            continue;
        UnlockPresentation presentation;
        bool stopped = false, gone = false;
        unsigned releases = 0;
        for (Event e : order) {
            switch (e) {
            case reply:
                presentation.acquiredTouch();
                if (!presentation.active()) releases += presentation.takeTouchRelease();
                break;
            case window:
                assert(presentation.markReady() == !stopped);
                break;
            case deactivate:
                assert(presentation.deactivate() == !stopped);
                releases += presentation.takeTouchRelease();
                stopped = true;
                break;
            case destroy:
                presentation.destroy();
                releases += presentation.takeTouchRelease();
                gone = stopped = true;
                break;
            }
            assert(presentation.active() == !stopped);
            assert(presentation.deactivated() == (stopped && !gone));
        }
        assert(releases == 1 && !presentation.takeTouchRelease());
        assert(!presentation.markReady());
        ++permutations;
    } while (std::next_permutation(order.begin(), order.end()));
    assert(permutations == 12);

    for (unsigned i = 0; i < 128; ++i) {
        UnlockPresentation presentation;
        std::atomic<unsigned> releases{0};
        std::atomic<bool> go{false};
        auto release = [&] { if (presentation.takeTouchRelease()) ++releases; };
        std::thread worker([&] {
            while (!go.load()) std::this_thread::yield();
            presentation.acquiredTouch();
            if (!presentation.active()) release();
            presentation.markReady();
        });
        std::thread cancel([&] {
            while (!go.load()) std::this_thread::yield();
            if (presentation.deactivate()) release();
        });
        go.store(true);
        presentation.destroy();
        release();
        worker.join();
        cancel.join();
        assert(!presentation.active() && !presentation.deactivated());
        assert(!presentation.markReady() && releases == 1);
    }
    std::puts("PASS: unlock presentation, 12 lifecycle orders, 128 cancellation races");
}
