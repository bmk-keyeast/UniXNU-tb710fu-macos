/* Single-radio WCN7850 country requests. Never substitute a requested
 * alpha2 for an applied domain. Firmware can reject any request. */
#ifndef NW_REGION_HINT_H
#define NW_REGION_HINT_H
#include "nw_region_policy.h"

enum { NW_HINT_NONE, NW_HINT_AIR, NW_HINT_MANUAL, NW_HINT_RETURN };
enum { NW_CAP_CURRENT = 1, NW_CAP_MANUAL = 2, NW_CAP_11D = 4 };
enum { NW_HINT_IDLE, NW_HINT_SEND, NW_HINT_RELEASE };
struct nw_region_hint {
  unsigned preference, observed, target, source, phase, rejection, capabilities;
  unsigned response, attempts, release, bootstrapped;
  uint64_t not_before, deadline, seen, queued_until, retry_at;
};

/* While offline there is no wiphy to inspect. Only an opted-in build
 * may queue a preference. The radio must still pass its live checks. */
static inline unsigned nw_hint_caps(unsigned live, int offline, int manual_build) {
  if (offline) return manual_build ? NW_CAP_MANUAL : 0;
  return manual_build ? live : (live & ~NW_CAP_MANUAL);
}

static inline int nw_hint_set(struct nw_region_hint *h, unsigned code, int startup,
                              unsigned caps) {
  if (code && !nw_region_code(code)) return -EINVAL;
  /* An old daemon may be restarting after a user already changed the mode. */
  if (startup && h->bootstrapped) return 0;
  /* The first startup read can race an automatic request. It takes
   * precedence; the worker still waits for the outstanding radio reply. */
  if (h->phase == NW_REGION_WAITING && code && !startup) return -EBUSY;
  if (code && !(caps & NW_CAP_MANUAL)) return -EOPNOTSUPP;
  h->bootstrapped = 1;
  if (h->preference && !code) h->release = 1;
  h->preference = code;
  h->target = h->rejection = h->attempts = 0;
  h->queued_until = 0;
  h->source = code ? NW_HINT_MANUAL : NW_HINT_NONE;
  h->phase = code ? NW_REGION_QUEUED : NW_REGION_AUTO;
  return 0;
}

static inline void nw_hint_reset(struct nw_region_hint *h) {
  const unsigned pref = h->preference, seeded = h->bootstrapped, release = h->release;
  *h = (struct nw_region_hint){ .preference = pref, .bootstrapped = seeded,
      .release = release, .source = pref ? NW_HINT_MANUAL : NW_HINT_NONE,
      .phase = pref ? NW_REGION_QUEUED : NW_REGION_AUTO };
}

static inline void nw_hint_snapshot(struct nw_region_status *s, const struct nw_region_hint *h) {
  s->preference = h->preference;
  s->observed = h->observed;
  s->source = h->source;
  s->target = h->target;
  s->rejection = h->rejection;
  s->capabilities = h->capabilities;
  if (s->phase != NW_REGION_OFFLINE && h->source) {
    s->phase = h->phase;
    s->requested = h->target ? h->target : h->preference;
    s->cooldown = 0;
  }
}

/* response is a serial followed by status and alpha2. Only a new successful
 * table AND a matching live wiphy can confirm a change we submitted. */
static inline int nw_hint_step(struct nw_region_hint *h, uint64_t now, unsigned domain,
                               unsigned observed, unsigned caps, int ready, uint64_t response) {
  const unsigned sequence = (unsigned)(response >> 32);
  const unsigned result = (unsigned)(response >> 16) & 0xffffu;
  const unsigned table = (unsigned)response & 0xffffu;
  h->capabilities = caps;
  if (h->observed != observed) {
    h->observed = observed;
    h->seen = now;
  }
  if (h->release) {
    h->release = 0;
    if (!h->preference) {
      h->source = NW_HINT_RETURN;
      h->phase = NW_REGION_AUTO;
    }
    return NW_HINT_RELEASE;
  }
  if (h->phase == NW_REGION_WAITING) {
    if (h->response != sequence && result) {
      h->phase = NW_REGION_FAILED;
      h->rejection = result;
    } else if (now >= h->deadline) {
      h->phase = NW_REGION_TIMEOUT;
    } else if (h->response != sequence && table == h->target && domain == table) {
      h->phase = NW_REGION_CONFIRMED;
    } else if (h->response != sequence && table != h->target && domain == table) {
      h->phase = NW_REGION_CONFLICT;
    }
    if (h->phase != NW_REGION_WAITING && h->phase != NW_REGION_CONFIRMED)
      h->retry_at = now + NW_REGION_GUARD_MS;
    return NW_HINT_IDLE;
  }
  if (h->phase == NW_REGION_FAILED || h->phase == NW_REGION_TIMEOUT ||
      h->phase == NW_REGION_CONFLICT) {
    /* No automatic retry for a rejected user preference. A newly
     * corroborated country may eventually replace failed air evidence. */
    if (h->preference || h->source != NW_HINT_AIR || h->attempts >= 2 ||
        domain != NW_REGION_WORLD || observed == h->target || !nw_region_code(observed) ||
        now < h->retry_at || now < h->seen + 1500) return NW_HINT_IDLE;
    h->rejection = 0;
    h->phase = NW_REGION_AUTO;
    h->queued_until = 0;
  }
  if (h->phase == NW_REGION_CONFIRMED) {
    if (domain == h->target) return NW_HINT_IDLE;
    h->phase = NW_REGION_CHANGED;
    h->not_before = now + 3000;
  }
  if (h->preference) {
    h->target = h->preference;
    if (!(caps & NW_CAP_MANUAL)) {
      h->phase = NW_REGION_UNSUPPORTED;
      return NW_HINT_IDLE;
    }
    if (domain == h->target) {
      h->phase = NW_REGION_CONFIRMED;
      h->queued_until = 0;
      return NW_HINT_IDLE;
    }
  } else {
    /* Native discovery wins on a non-world domain unless we are still
     * releasing a manual choice. Keep this intent across busy polls. */
    const int returning = h->source == NW_HINT_RETURN && domain != NW_REGION_WORLD;
    if (!returning && domain != NW_REGION_WORLD) {
      h->source = NW_HINT_NONE;
      h->phase = NW_REGION_AUTO;
      h->target = h->queued_until = 0;
      return NW_HINT_IDLE;
    }
    if (!(caps & NW_CAP_CURRENT) || !nw_region_code(observed) || now < h->seen + 1500) {
      h->source = returning ? NW_HINT_RETURN : NW_HINT_NONE;
      h->phase = NW_REGION_AUTO;
      h->target = h->queued_until = 0;
      return NW_HINT_IDLE;
    }
    h->target = observed;
    h->source = returning ? NW_HINT_RETURN : NW_HINT_AIR;
    if (domain == observed) {
      h->source = NW_HINT_AIR;
      h->phase = NW_REGION_CONFIRMED;
      h->queued_until = 0;
      return NW_HINT_IDLE;
    }
  }
  if (h->attempts >= 2) {
    h->phase = NW_REGION_CHANGED;
    return NW_HINT_IDLE;
  }
  h->phase = NW_REGION_QUEUED;
  if (!h->queued_until) h->queued_until = now + NW_REGION_WAIT_MS;
  if (now >= h->queued_until) {
    h->phase = NW_REGION_TIMEOUT;
    h->retry_at = now + NW_REGION_GUARD_MS;
    return NW_HINT_IDLE;
  }
  if (!ready || now < h->not_before || (!nw_region_code(domain) && domain != NW_REGION_WORLD))
    return NW_HINT_IDLE;
  if (!h->preference) h->source = NW_HINT_AIR;
  h->queued_until = 0;
  ++h->attempts;
  h->deadline = now + 12000;
  h->not_before = now + 3000;
  h->response = sequence;
  h->phase = NW_REGION_WAITING;
  return NW_HINT_SEND;
}
#endif
