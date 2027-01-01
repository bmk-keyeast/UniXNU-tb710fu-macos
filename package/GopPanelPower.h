// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef TB710FU_GOP_PANEL_POWER_H
#define TB710FU_GOP_PANEL_POWER_H

// All operations are serialized with the refresh-rate path by the DSI lock.
// A timeout may follow a successful transfer. Always send Display On after
// attempting Display Off and only commit a resume after acknowledgement.
struct Tb710fuPanelPower {
    bool sleeping;
    bool pendingOn;

    bool canSwitch() const { return !sleeping && !pendingOn; }
    bool needsWakeRetry() const { return !sleeping && pendingOn; }

    template <typename Send, typename Quiet>
    unsigned suspend(Send send, Quiet quiet) {
        if (sleeping) return 0u;
        sleeping = pendingOn = true;
        quiet(true);
        return send(0x28u);
    }

    template <typename Send, typename Quiet, typename Start>
    unsigned resume(Send send, Quiet quiet, Start start) {
        if (!pendingOn) return 0u;
        // The DSI sender bounds its own retries. If the timing engines
        // needed Display On to start, verify them once more afterwards.
        if (!sleeping) quiet(true);
        bool running = start();
        const unsigned rc = send(0x29u);
        if (!running && rc == 1u) running = start();
        pendingOn = !running || rc != 1u;
        sleeping = false;
        quiet(false);
        return rc;
    }
};

// Dark panel: unstage every plane of the CTLs that drive the two DSI interfaces, so the DPU
// scans a border colour and stops reading DDR. INTF timing, vblank and frame counters keep running.
// mdp is mapped at 0x0ae01000; the layout matches the CTL_1 programming in Tb710fuDp.cpp.
struct Tb710fuDarkFetch {
    static constexpr uint32_t kBanks[5] = {0x00u, 0x40u, 0x70u, 0xa0u, 0xb8u}; // LAYER, EXT, EXT2-4
    uint32_t saved[4][5][4];
    uint32_t pipes[4];
    uint32_t flush[4];
    bool active;

    bool off(volatile uint32_t *mdp) {
        if (active) return true;
        for (unsigned c = 0; c < 4u; ++c) {
            volatile uint32_t *ctl = mdp + (0x15000u + c * 0x1000u) / 4u;
            flush[c] = 0u;
            if (!(ctl[0xf4u / 4u] & 0x6u)) continue; // INTF_1/INTF_2 only: leave DisplayPort alone
            for (unsigned lm = 0; lm < 4u; ++lm) {
                uint32_t staged = 0u;
                for (unsigned b = 0; b < 5u; ++b)
                    staged |= saved[c][b][lm] = ctl[kBanks[b] / 4u + lm];
                if (!staged) continue;
                for (unsigned b = 0; b < 5u; ++b) ctl[kBanks[b] / 4u + lm] = b ? 0u : 1u << 24; // BORDER_OUT
                flush[c] |= 1u << (6u + lm);
            }
            if (!flush[c]) continue;
            pipes[c] = ctl[0xfcu / 4u];
            ctl[0xfcu / 4u] = 0u; // CTL_FETCH_PIPE_ACTIVE
            __asm__ volatile("" ::: "memory");
            ctl[0x18u / 4u] = flush[c] |= 1u << 17;
            active = true;
        }
        return active;
    }

    void on(volatile uint32_t *mdp) {
        if (!active) return;
        for (unsigned c = 0; c < 4u; ++c) {
            if (!flush[c]) continue;
            volatile uint32_t *ctl = mdp + (0x15000u + c * 0x1000u) / 4u;
            for (unsigned lm = 0; lm < 4u; ++lm)
                if (flush[c] & (1u << (6u + lm)))
                    for (unsigned b = 0; b < 5u; ++b) ctl[kBanks[b] / 4u + lm] = saved[c][b][lm];
            ctl[0xfcu / 4u] = pipes[c];
            __asm__ volatile("" ::: "memory");
            ctl[0x18u / 4u] = flush[c];
        }
        active = false;
    }
};
#endif
