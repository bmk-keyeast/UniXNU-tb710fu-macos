/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Only the radio worker advances this schedule. Controller creation is a
 * separate, one-shot operation. Polling waits for the existing BSD ifnet. */
#ifndef TB710FU_WIFI_ATTACH_H
#define TB710FU_WIFI_ATTACH_H

#include <stdbool.h>
#include <stdint.h>

enum { TB_WIFI_ATTACH_FAST_MS = 20, TB_WIFI_ATTACH_SLOW_MS = 2000 };

typedef struct {
    bool pending;
    uint64_t next_ms;
    uint64_t fast_until_ms; /* zero after the one-time delay report */
} Tb710fuWifiAttach;

typedef bool (*Tb710fuWifiAttachFn)(const uint8_t mac[6]);

static inline void tb710fu_wifi_attach_begin(Tb710fuWifiAttach *plan, uint64_t now)
{
    plan->pending = true;
    plan->next_ms = now;
    plan->fast_until_ms = now + 30000u;
}

static inline bool tb710fu_wifi_attach_due(const Tb710fuWifiAttach *plan, uint64_t now)
{
    return plan->pending && now >= plan->next_ms;
}

/* Return true once when the BSD interface is delayed past the fast window.
 * A parked radio must not call into the network stack or replay missed polls. */
static inline bool tb710fu_wifi_attach_step(Tb710fuWifiAttach *plan, uint64_t now, bool active,
                                            const uint8_t mac[6], Tb710fuWifiAttachFn en0)
{
    if (!tb710fu_wifi_attach_due(plan, now)) return false;
    if (!active) {
        plan->next_ms = now + TB_WIFI_ATTACH_SLOW_MS;
        return false;
    }
    if (en0(mac)) {
        plan->pending = false;
        return false;
    }
    const bool delayed = plan->fast_until_ms && now >= plan->fast_until_ms;
    if (delayed) plan->fast_until_ms = 0;
    plan->next_ms = now + (plan->fast_until_ms ? TB_WIFI_ATTACH_FAST_MS : TB_WIFI_ATTACH_SLOW_MS);
    return delayed;
}

/* Never extend a shorter radio deadline. A parked or slow retry must not
 * keep the worker on the 20 ms boot cadence with the screen off. */
static inline unsigned tb710fu_wifi_attach_wait_ms(const Tb710fuWifiAttach *plan, uint64_t now, unsigned limit)
{
    if (plan->pending && plan->fast_until_ms && plan->next_ms <= now + TB_WIFI_ATTACH_FAST_MS &&
        limit > TB_WIFI_ATTACH_FAST_MS) return TB_WIFI_ATTACH_FAST_MS;
    return limit;
}

#endif
