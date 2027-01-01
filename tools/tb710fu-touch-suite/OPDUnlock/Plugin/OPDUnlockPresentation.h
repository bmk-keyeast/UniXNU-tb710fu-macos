// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <atomic>

namespace opd_unlock {
// The host can deactivate or destroy a mechanism while its first reply or a
// main-queue update is pending. Logical cancellation is independent of when
// the last queued block releases the mechanism's storage.
class UnlockPresentation {
    enum class State { loading, ready, deactivated, destroyed };
    std::atomic<State> state_{State::loading};
    std::atomic<bool> touch_{false};

public:
    bool active() const {
        const auto state = state_.load();
        return state == State::loading || state == State::ready;
    }
    bool markReady() {
        auto expected = State::loading;
        return state_.compare_exchange_strong(expected, State::ready);
    }
    bool deactivate() {
        auto state = state_.load();
        while (state == State::loading || state == State::ready) {
            if (state_.compare_exchange_weak(state, State::deactivated)) return true;
        }
        return false;
    }
    bool deactivated() const { return state_.load() == State::deactivated; }
    void destroy() { state_.store(State::destroyed); }

    // Cancellation can run before the acquire reply arrives. In that case the
    // worker sees an inactive presentation after recording the reply and owns
    // the release. Otherwise deactivate/destroy or completion owns it.
    void acquiredTouch() { touch_.store(true); }
    bool takeTouchRelease() { return touch_.exchange(false); }
};
} // namespace opd_unlock
