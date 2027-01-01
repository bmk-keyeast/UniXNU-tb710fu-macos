// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Policy.h"
#include <cerrno>
#include <poll.h>
#include <unistd.h>

namespace tb_idle {
// Fixed-size records from one writer, smaller than PIPE_BUF. Arm before STOP
// so that a death immediately after the signal cannot strand the target.
// Recovery checks stopped state plus identity. No global search for stops.
inline bool record(int fd, Identity owned) {
    ssize_t n;
    do { n = write(fd, &owned, sizeof(owned)); } while (n < 0 && errno == EINTR);
    return n == sizeof(owned);
}

template <class Resume>
int backup(int fd, Resume release) {
    Identity held{};
    for (;;) {
        pollfd p{fd, POLLIN, 0};
        const int count = poll(&p, 1, held.valid() ? kHoldMs + 400 : -1);
        if (count < 0 && errno == EINTR && !held.valid()) continue;
        if (count <= 0) return release(held) ? 1 : 2;
        Identity next{};
        const ssize_t n = read(fd, &next, sizeof(next));
        if (n == 0 && !held.valid()) return 0;
        if (n != sizeof(next)) return release(held) ? 1 : 2;
        held = next;
    }
}

enum class Handoff { Paused, Rejected, Failed };

template <class Pause>
Handoff beginHold(int fd, Identity id, Pause pause) {
    if (!id.valid() || !record(fd, id)) return Handoff::Failed;
    if (pause()) return Handoff::Paused;
    return record(fd, {}) ? Handoff::Rejected : Handoff::Failed;
}
} // namespace tb_idle
