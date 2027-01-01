// SPDX-License-Identifier: BSD-2-Clause-Patent
// The cover sends up to four active contacts per 0x13 frame. Its coordinates
// are in pad units, independent of the rotation and mode of the touch screen.
#pragma once
#include <stdint.h>

enum {
    POGO_PINCH = 1u, POGO_THREE_X = 2u, POGO_THREE_Y = 4u,
    POGO_FOUR_X = 8u, POGO_FOUR_Y = 16u
};

enum {
    POGO_UNDECIDED = 0, POGO_SCROLLING, POGO_ZOOMING, POGO_UNTIL_UP
};

// One snapshot: flags [7:0], swipe threshold [23:8], cover units per tick [31:24].
static inline uint32_t pogo_pack_options(uint8_t flags, uint16_t swipeThreshold, uint8_t scrollStepPx)
{
    // The touch control protocol supplies 8..48 px. Its default 22 px is 28 cover units.
    const uint32_t step = (28u * scrollStepPx + 11u) / 22u;
    return flags | ((uint32_t)swipeThreshold << 8) | (step << 24);
}

struct tb710fu_pogo_motion {
    uint16_t ids;
    unsigned count, mode;
    int32_t baseX, baseY, span, lastX, lastY, remX, remY;
    int32_t scrollStep;
    int32_t tapX[2], tapY[2];
    int8_t firstId, remainingId;
};

struct tb710fu_pogo_delta {
    int8_t pan, wheel, zoom, swipeX, swipeY;
    int claimed;
};

static inline int32_t pogo_abs(int32_t x) { return x < 0 ? -x : x; }

static inline int pogo_tap_moved(const struct tb710fu_pogo_motion *s,
                                 int8_t id, int32_t x, int32_t y)
{
    const unsigned slot = id == s->firstId ? 0u : 1u;
    return pogo_abs(x - s->tapX[slot]) > 95 || pogo_abs(y - s->tapY[slot]) > 95;
}

static inline void pogo_motion_reset(struct tb710fu_pogo_motion *s)
{
    s->count = s->ids = 0;
    s->mode = POGO_UNDECIDED;
    s->remX = s->remY = 0;
    s->remainingId = -1;
}

// Coordinates are unsigned 16-bit on the wire. IDs can arrive in any order.
// Do not promote a finger left over from a gesture to a new mouse contact.
static inline struct tb710fu_pogo_delta pogo_motion_step(
    struct tb710fu_pogo_motion *s, unsigned n, const int8_t *id,
    const int32_t *x, const int32_t *y, uint32_t options, int physicalClick)
{
    struct tb710fu_pogo_delta out = {0, 0, 0, 0, 0, 0};
    if (!n) {
        pogo_motion_reset(s);
        return out;
    }
    if (s->count == 2 && (n == 1 || s->remainingId >= 0)) {
        // A stationary staggered lift can still be a two-finger tap. Check
        // the remaining finger against its own origin, not the first slot.
        if (s->remainingId < 0) s->remainingId = id[0];
        out.claimed = n != 1 || id[0] != s->remainingId ||
            !(s->ids & (1u << (unsigned)id[0])) ||
            pogo_tap_moved(s, id[0], x[0], y[0]);
        s->mode = POGO_UNTIL_UP;
        return out;
    }
    if (s->mode == POGO_UNTIL_UP) return out;
    if (n < s->count || (physicalClick && n >= 2)) {
        s->mode = POGO_UNTIL_UP;
        return out;
    }
    if (n < 2) return out;

    uint16_t mask = 0;
    int32_t cx = 0, cy = 0;
    for (unsigned i = 0; i < n; ++i) {
        const uint16_t bit = (uint16_t)(1u << (unsigned)id[i]);
        if (mask & bit) {
            s->mode = POGO_UNTIL_UP;
            out.claimed = 1;
            return out;
        }
        mask |= bit;
        cx += x[i];
        cy += y[i];
    }
    cx /= (int32_t)n;
    cy /= (int32_t)n;
    const int32_t span = pogo_abs(x[1] - x[0]) + pogo_abs(y[1] - y[0]);
    if (n != s->count || mask != s->ids) {
        if (s->count && (s->mode != POGO_UNDECIDED || n == s->count)) {
            // A changed ID set at constant count is not continuous motion.
            s->mode = POGO_UNTIL_UP;
            out.claimed = 1;
            return out;
        }
        s->count = n;
        s->ids = mask;
        s->lastX = s->baseX = cx;
        s->lastY = s->baseY = cy;
        s->span = span;
        if (n == 2) {
            s->firstId = id[0];
            s->remainingId = -1;
            for (unsigned i = 0; i < 2; ++i) {
                s->tapX[i] = x[i];
                s->tapY[i] = y[i];
            }
        }
        return out;
    }

    const int32_t dx = cx - s->lastX, dy = cy - s->lastY;
    s->lastX = cx;
    s->lastY = cy;
    if (pogo_abs(dx) > 450 || pogo_abs(dy) > 450) {
        s->mode = POGO_UNTIL_UP;
        out.claimed = 1;
        return out;
    }
    const int32_t tx = cx - s->baseX, ty = cy - s->baseY;
    const int32_t ax = pogo_abs(tx), ay = pogo_abs(ty);
    const int32_t travel = ax > ay ? ax : ay;
    if (n >= 3) {
        const int32_t swipeThreshold = (int32_t)((options >> 8) & 0xffffu);
        if (travel < swipeThreshold) return out;
        if (ax > ay && (options & (n == 3 ? POGO_THREE_X : POGO_FOUR_X)))
            out.swipeX = tx < 0 ? -1 : 1;
        if (ay >= ax && (options & (n == 3 ? POGO_THREE_Y : POGO_FOUR_Y)))
            out.swipeY = ty < 0 ? -1 : 1;
        s->mode = POGO_UNTIL_UP;
        out.claimed = 1;
        return out;
    }

    // Preserve the cover's 28-unit activation threshold and the screen gesture engine's
    // 95/105 spread thresholds. Once committed, never mix scroll and zoom.
    const int32_t spread = span - s->span;
    // A not-yet-published snapshot retains the cover's original 28-unit step.
    const int32_t configuredStep = (int32_t)(options >> 24);
    const int32_t step = configuredStep ? configuredStep : 28;
    if (s->mode == POGO_UNDECIDED) {
        // Opposite movements can cancel at the centroid even when neither
        // contact is a tap. Keep tracking in case a scroll or pinch follows.
        out.claimed = pogo_tap_moved(s, id[0], x[0], y[0]) ||
                      pogo_tap_moved(s, id[1], x[1], y[1]);
        if ((options & POGO_PINCH) && pogo_abs(spread) > travel) {
            if (pogo_abs(spread) < 95) {
                out.claimed = out.claimed || travel >= 28;
                return out;
            }
            s->mode = POGO_ZOOMING;
        } else {
            if (travel < 28) return out;
            s->mode = POGO_SCROLLING;
            s->scrollStep = step;
            s->remX = tx - dx;
            s->remY = ty - dy;
        }
    }
    out.claimed = 1;
    if (s->mode == POGO_ZOOMING) {
        if (pogo_abs(spread) >= 105) {
            out.zoom = spread > 0 ? 1 : -1;
            s->span = span;
        }
    } else {
        if (step != s->scrollStep) {
            // Preserve the signed fraction of a tick without emitting one at rest.
            s->remX = s->remX * step / s->scrollStep;
            s->remY = s->remY * step / s->scrollStep;
            s->scrollStep = step;
        }
        s->remX += dx;
        s->remY += dy;
        // The 450-unit frame guard and minimum 10-unit step keep both axes in int8_t.
        out.pan = (int8_t)(s->remX / step);
        out.wheel = (int8_t)(-s->remY / step);
        s->remX %= step;
        s->remY %= step;
    }
    return out;
}
