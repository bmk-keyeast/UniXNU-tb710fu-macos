/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Copyright (c) 2026, UniXNU contributors. All rights reserved.
 * See LICENSE.QcomUcsi.
 * UCSI over Qualcomm PMIC GLINK, one connector: what the port manager says is on the other end of the cable. The order of commands and
 * the message layout follow Linux drivers/usb/typec/ucsi/ucsi.c and ucsi_glink.c. No I/O and no waits: the owner hands in each message
 * and tick, and sends what comes back in out. */
#ifndef QCOM_UCSI_H
#define QCOM_UCSI_H
#include <stdint.h>
#include <string.h>
#define QCOM_UCSI_OWNER 32779u
#define QCOM_UCSI_V2_BUFFER 528u
#define QCOM_UCSI_MAX_MESSAGE (12u + QCOM_UCSI_V2_BUFFER + 4u)
enum {kUcsiOpRead = 0x11, kUcsiOpWrite = 0x12, kUcsiOpNotify = 0x13};
enum {kUcsiOffVersion = 0, kUcsiOffCci = 4, kUcsiOffControl = 8, kUcsiOffMessageIn = 16};
enum : uint32_t {kUcsiCciNotSupported = 1u << 25, kUcsiCciResetComplete = 1u << 27, kUcsiCciBusy = 1u << 28,
                 kUcsiCciAckComplete = 1u << 29, kUcsiCciError = 1u << 30,
                 kUcsiCciCommandComplete = 1u << 31};
/* UCSI commands for the board's single connector. */
static const uint64_t kUcsiReset = 0x01, kUcsiClearReset = 0x05, kUcsiEnableBasic = 0x05ull | 0x80010000ull,
                      kUcsiCapability = 0x06, kUcsiConnectorCapability = 0x07ull | 1ull << 16,
                      kUcsiStatus = 0x12ull | 1ull << 16, kUcsiAckCommand = 0x04ull | 1ull << 17,
                      kUcsiAckChange = kUcsiAckCommand | 1ull << 16;
enum QcomUcsiState {
    kUcsiIdleOff, kUcsiFirstRead, kUcsiClearing, kUcsiResetting,
    kUcsiEnablingBasic, kUcsiReadingCapability, kUcsiReadingConnectorCapability,
    kUcsiReadingInitialStatus, kUcsiEnablingChanges, kUcsiInitAck,
    kUcsiAskStatus, kUcsiAckStatus, kUcsiReady, kUcsiFailed,
    kUcsiReadingSourcePdo, kUcsiAckSourcePdo
};
enum {kUcsiPartnerDfp = 1, kUcsiPartnerUfp = 2, kUcsiPartnerCableUfp = 4};
enum {kUcsiPollMs = 20, kUcsiPollsPerCommand = 250, kUcsiDrainPollMs = 250};
struct QcomUcsi {
    int state, init_command;
    uint32_t buffer_bytes, version, cci, status, rdo, polls, polling, changes, errors;
    uint32_t source_pdo;  /* partner's selected PDO, valid only after the matching ACK */
    uint32_t status_reads; /* successful status reads in this GLINK session */
    bool pdo_quarantined; /* do not issue more PDO reads before the next GLINK session */
    bool late_pdo;       /* only a lost GET_PDOS can alias a short connector reply */
    bool optional_notify; /* a connector hint while an optional write awaited GLINK */
    bool refresh_due, refreshing; /* a passive recheck, never a connector-change ACK */
    uint16_t features;
    int change_pending, change_read;   /* a connector change seen; its status was read and the change waits for its acknowledge */
    int connected, partner, usb, status_valid;   /* the last GET_CONNECTOR_STATUS */
};
static inline void ucsi_put32(uint8_t *p, uint32_t v) {p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);}
static inline uint32_t ucsi_get32(const uint8_t *p) {return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;}
/* Filter before cancelling the outstanding request timer. A late write
 * reply may at most solicit a CCI read, never complete a UCSI command. */
static inline bool ucsi_expected_reply(uint32_t pending, const uint8_t *data, uint32_t length) {
    if (length < 12 || ucsi_get32(data) != QCOM_UCSI_OWNER || ucsi_get32(data + 4) != 1u ||
        ucsi_get32(data + 8) != pending) return false;
    return (pending == kUcsiOpWrite && length == 16u) ||
           (pending == kUcsiOpRead && (length == 64u || length == QCOM_UCSI_MAX_MESSAGE));
}
static inline uint32_t ucsi_read_request(uint8_t *out) {
    ucsi_put32(out, QCOM_UCSI_OWNER); ucsi_put32(out + 4, 1); ucsi_put32(out + 8, kUcsiOpRead);
    return 12;
}
static inline uint32_t ucsi_write_request(const struct QcomUcsi *u, uint8_t *out, uint64_t control) {
    memset(out, 0, 12 + u->buffer_bytes + 4);
    ucsi_put32(out, QCOM_UCSI_OWNER); ucsi_put32(out + 4, 1); ucsi_put32(out + 8, kUcsiOpWrite);
    ucsi_put32(out + 12 + kUcsiOffControl, (uint32_t)control);
    ucsi_put32(out + 12 + kUcsiOffControl + 4, (uint32_t)(control >> 32));
    return 12 + u->buffer_bytes + 4;
}
/* The channel came up: ask for the buffer. Returns the bytes to send. */
static inline uint32_t ucsi_start(struct QcomUcsi *u, uint8_t *out) {
    memset(u, 0, sizeof *u);
    u->state = kUcsiFirstRead;
    return ucsi_read_request(out);
}
static inline uint32_t ucsi_command(struct QcomUcsi *u, int state, uint8_t *out, uint64_t control) {
    u->state = state; u->polls = 0; u->polling = 0;
    return ucsi_write_request(u, out, control);
}
static inline uint64_t ucsi_enable_changes(const struct QcomUcsi *u) {
    /* ucsi_get_supported_notifications: filter the UCSI 1.x mask by PPM capability. */
    uint64_t command = 0x05ull | 0xdbe70000ull;
    if (!(u->features & (1u << 2))) command &= ~(1ull << 24);   /* alternate modes */
    if (!(u->features & (1u << 4))) command &= ~((1ull << 21) | (1ull << 22));   /* PDO details */
    if (!(u->features & (1u << 6))) command &= ~(1ull << 17);   /* external supply */
    if (!(u->features & (1u << 7))) command &= ~(1ull << 23);   /* PD reset */
    if (u->version > 0x0120u) command |= 1ull << 32;   /* sink path status */
    return command;
}
static inline void ucsi_parse_status(struct QcomUcsi *u, const uint8_t *message, uint32_t length) {
    /* UCSI_CONSTAT: connected bit 19, partner flag USB bit 21, partner type bits 31:29. */
    u->status = ucsi_get32(message);
    u->rdo = length >= 8 ? ucsi_get32(message + 4) : 0;
    u->source_pdo = 0;
    u->connected = (u->status >> 19) & 1;
    u->usb = (u->status >> 21) & 1;
    u->partner = (int)(u->status >> 29);
    u->status_valid = 1;
    ++u->status_reads;
}
/* Consume the PPM's existing contract. No role swap, PDO selection, request
 * or VBUS control. Only the partner's selected SPR object is needed. */
struct QcomUcsiPdRequest {
    unsigned min_mv, max_mv, max_ma;     /* the selected fixed PDO or PPS APDO only */
    unsigned requested_mv, requested_ma;
    bool pps;
};
enum QcomUcsiPowerRole {kUcsiPowerUnknown, kUcsiPowerDetached, kUcsiPowerSink, kUcsiPowerSource};
static inline QcomUcsiPowerRole ucsi_power_role(const struct QcomUcsi *u) {
    if (!u->status_valid) return kUcsiPowerUnknown;
    if (!u->connected) return kUcsiPowerDetached;
    /* Type-C data host and power source are independent on a powered dock. */
    return u->status & (1u << 20) ? kUcsiPowerSource : kUcsiPowerSink;
}
// A polling hint only. Never treat it as permission for a role swap or
// charging decision. A pending change can make the last status stale.
static inline bool ucsi_idle_detached(const struct QcomUcsi *u) {
    return u->state == kUcsiReady && u->status_reads && !u->polling &&
        !u->change_pending && !u->change_read && !u->optional_notify &&
        !u->refresh_due && !u->refreshing && ucsi_power_role(u) == kUcsiPowerDetached;
}
static inline bool ucsi_pd_sink(const struct QcomUcsi *u) {
    const uint32_t position = u->rdo >> 28;
    return ucsi_power_role(u) == kUcsiPowerSink &&
           ((u->status >> 16) & 7u) == 3 && position > 0 && position <= 7;
}
/* Some PPS changes reach the battery manager without a connector indication.
 * Coalesce requests across pending GLINK/CCI transactions. An actual change
 * read supersedes a queued recheck. Do not recover by resetting a live port. */
static inline void ucsi_request_refresh(struct QcomUcsi *u) {
    if (!u->status_valid || u->pdo_quarantined || u->state == kUcsiFailed) return;
    u->source_pdo = 0;
    u->refresh_due = true;
}
static inline bool ucsi_refresh_ready(const struct QcomUcsi *u) {
    return u->refresh_due && !u->polling && u->status_valid && !u->pdo_quarantined &&
           u->state == kUcsiReady && !u->change_pending && !u->change_read;
}
/* Call only with no GLINK reply pending. A refused optional write bypasses
 * ucsi_receive(), so a newer battery refresh may still need dispatch.
 * Never requeue the rejected write itself. A CCI hint has priority. */
static inline bool ucsi_needs_tick(const struct QcomUcsi *u) {
    return u->polling || ucsi_refresh_ready(u);
}
static inline uint32_t ucsi_take_refresh(struct QcomUcsi *u, uint32_t pending, uint8_t *out) {
    if (pending || !ucsi_refresh_ready(u)) return 0;
    u->refresh_due = false;
    u->refreshing = true;
    return ucsi_command(u, kUcsiAskStatus, out, kUcsiStatus);
}
/* An accepted command already reads CCI. A rejected optional write will
 * not, so remember any indication until its GLINK reply arrives. The
 * indication alone never authorizes a status change or an ACK. */
static inline bool ucsi_notify_ready(struct QcomUcsi *u, uint32_t pending) {
    if (pending == kUcsiOpWrite && !u->pdo_quarantined &&
        (u->state == kUcsiReadingSourcePdo || (u->state == kUcsiAskStatus && u->refreshing)))
        u->optional_notify = true;
    return !pending && !u->polling && u->state == kUcsiReady;
}
/* A rejected GET_PDOS or optional status write never reached the PPM. The last connector
 * status is still valid. Timeouts and unacknowledged commands are different:
 * their completion is unknown and cannot be recycled as a new transaction. */
static inline bool ucsi_optional_write_rejected(struct QcomUcsi *u, uint32_t opcode) {
    if (opcode != kUcsiOpWrite || u->pdo_quarantined ||
        (u->state != kUcsiReadingSourcePdo && !(u->state == kUcsiAskStatus && u->refreshing))) return false;
    if (u->refreshing) u->rdo = 0;
    u->refreshing = false;
    u->source_pdo = 0;
    u->state = kUcsiReady;
    u->polling = u->optional_notify ? 1u : 0u;
    u->optional_notify = false;
    return true;
}
static inline bool ucsi_pdo_phase(const struct QcomUcsi *u) {
    return u->state == kUcsiReadingSourcePdo || u->state == kUcsiAckSourcePdo;
}
/* No transaction IDs on this transport. A missing GLINK reply does not
 * establish whether the PPM consumed a command. Keep the same phase and
 * poll CCI only. Never replay GET_PDOS, reset a live PD port, or send an
 * unsolicited ACK. A new GLINK session is the other clean boundary. */
static inline bool ucsi_drain_optional(struct QcomUcsi *u) {
    if (!ucsi_pdo_phase(u) && !u->refreshing) return false;
    u->pdo_quarantined = true;
    u->late_pdo = ucsi_pdo_phase(u);
    u->refresh_due = u->optional_notify = false;
    u->source_pdo = u->rdo = 0;
    u->status_valid = 0;
    u->polls = 0;
    u->polling = 1;
    return true;
}
static inline unsigned ucsi_poll_delay(const struct QcomUcsi *u) {
    return u->pdo_quarantined && (ucsi_pdo_phase(u) || u->refreshing) ? kUcsiDrainPollMs : kUcsiPollMs;
}
static inline bool ucsi_pd_request(const struct QcomUcsi *u, struct QcomUcsiPdRequest *request) {
    *request = {};
    if (u->state != kUcsiReady || u->change_pending || u->change_read || u->refresh_due ||
        u->pdo_quarantined || !ucsi_pd_sink(u) || !u->source_pdo) return false;
    /* USB PD RDOs are not self-describing. Interpret them only with a PDO
     * returned for this exact object position. Linux include/linux/usb/pd.h. */
    const uint32_t pdo = u->source_pdo, rdo = u->rdo;
    QcomUcsiPdRequest r = {};
    if ((pdo >> 30) == 0) {
        r.min_mv = r.max_mv = ((pdo >> 10) & 0x3ffu) * 50;
        r.max_ma = (pdo & 0x3ffu) * 10;
        r.requested_mv = r.max_mv;
        r.requested_ma = ((rdo >> 10) & 0x3ffu) * 10;
        /* The low field is a minimum only for GiveBack. Otherwise a
         * maximum below operating current cannot be a fixed request. */
        const unsigned other_ma = (rdo & 0x3ffu) * 10;
        if ((rdo & (1u << 27)) ? other_ma > r.requested_ma : other_ma < r.requested_ma) return false;
    } else if ((pdo >> 28) == 0xcu) {
        /* PPS augmented PDO. Bits 8:7 and 22:20 in the request are reserved. */
        if (rdo & ((7u << 20) | (3u << 7))) return false;
        r.pps = true;
        r.min_mv = ((pdo >> 8) & 0xffu) * 100;
        r.max_mv = ((pdo >> 17) & 0xffu) * 100;
        r.max_ma = (pdo & 0x7fu) * 50;
        r.requested_mv = ((rdo >> 9) & 0x7ffu) * 20;
        r.requested_ma = (rdo & 0x7fu) * 50;
    } else return false;
    if (!r.min_mv || !r.requested_ma || r.requested_ma > r.max_ma ||
        r.requested_mv < r.min_mv || r.requested_mv > r.max_mv) return false;
    *request = r;
    return true;
}
static inline unsigned ucsi_voltage_delta_mv(const struct QcomUcsiPdRequest *pd, unsigned mv) {
    return mv > pd->requested_mv ? mv - pd->requested_mv : pd->requested_mv - mv;
}
/* Called only once per completed connector status transaction. A latched
 * change always takes precedence over the optional GET_PDOS read. */
static inline uint32_t ucsi_status_done(struct QcomUcsi *u, uint8_t *out) {
    if (u->change_pending) {
        u->refresh_due = false;
        u->change_pending = 0;
        u->change_read = 1;
        u->source_pdo = 0;
        return ucsi_command(u, kUcsiAskStatus, out, kUcsiStatus);
    }
    if (!u->refresh_due && !u->pdo_quarantined && (u->features & (1u << 4)) && ucsi_pd_sink(u)) {
        /* UCSI GET_PDOS: connector 1, partner, zero-based PDO offset,
         * count minus one = 0, source PDO. No PD policy command. */
        const uint64_t offset = (u->rdo >> 28) - 1u;
        const uint64_t command = 0x10ull | (1ull << 16) | (1ull << 23) |
                                 (offset << 24) | (1ull << 34);
        return ucsi_command(u, kUcsiReadingSourcePdo, out, command);
    }
    u->state = kUcsiReady;
    u->polling = 0;
    return 0;
}
/* Drain only completions belonging to the current phase. A four-byte PDO
 * cannot stand in for connector status (the original status contained an
 * RDO). Discard even the change bit in an incompatible, late response. */
static inline bool ucsi_stale_cci(const struct QcomUcsi *u, uint32_t cci, uint32_t length) {
    if (!u->pdo_quarantined && !u->refreshing) return false;
    const bool command = (cci & kUcsiCciCommandComplete) != 0;
    const bool ack = (cci & kUcsiCciAckComplete) != 0;
    switch (u->state) {
    case kUcsiReadingSourcePdo:
        return ack || (command && length && length != 4);
    case kUcsiAckSourcePdo:
    case kUcsiAckStatus:
        return command || (ack && (length || (cci & (kUcsiCciError | kUcsiCciNotSupported))));
    case kUcsiAskStatus:
        return ack || (command && u->late_pdo && length < 8);
    case kUcsiReady:
        return command && length == 4;
    default:
        return false;
    }
}
/* A complete read answer. */
static inline uint32_t ucsi_advance(struct QcomUcsi *u, uint8_t *out, const uint8_t *buffer) {
    const uint32_t cci = ucsi_get32(buffer + kUcsiOffCci);
    u->cci = cci;
    if (!u->version) u->version = ucsi_get32(buffer + kUcsiOffVersion) & 0xffffu;
    /* ucsi_notify_common: the busy indicator makes the rest of the CCI bogus; a connector number reports a change. */
    if (cci & kUcsiCciBusy) {u->polling = 1; return 0;}
    const uint32_t length = (cci >> 8) & 0xff;
    if (ucsi_stale_cci(u, cci, length)) {
        u->polling = 1;
        return 0;
    }
    if (((cci >> 1) & 0x7fu) == 1 && (!u->change_read ||
        (u->state == kUcsiAckStatus && (cci & kUcsiCciAckComplete))) &&
        (u->state >= kUcsiEnablingChanges)) u->change_pending = 1;
    const bool response_ok = !(cci & (kUcsiCciNotSupported | kUcsiCciError)) &&
                             length <= u->buffer_bytes - kUcsiOffMessageIn;
    const uint8_t *message = buffer + kUcsiOffMessageIn;
    switch (u->state) {
    case kUcsiFirstRead:
        /* ucsi_reset_ppm: a latched reset completion is cleared first. */
        if (cci & kUcsiCciResetComplete) return ucsi_command(u, kUcsiClearing, out, kUcsiClearReset);
        return ucsi_command(u, kUcsiResetting, out, kUcsiReset);
    case kUcsiClearing:
        if (cci & kUcsiCciCommandComplete) return ucsi_command(u, kUcsiResetting, out, kUcsiReset);
        break;
    case kUcsiResetting:
        if (cci & kUcsiCciResetComplete) return ucsi_command(u, kUcsiEnablingBasic, out, kUcsiEnableBasic);
        break;
    case kUcsiEnablingBasic:
    case kUcsiReadingCapability:
    case kUcsiReadingConnectorCapability:
    case kUcsiReadingInitialStatus:
    case kUcsiEnablingChanges:
        if (cci & kUcsiCciCommandComplete) {
            bool valid = response_ok;
            if (valid && u->state == kUcsiReadingCapability) {
                valid = length >= 16 && (message[4] & 0x7fu) == 1;
                if (valid) u->features = static_cast<uint16_t>(message[5] | (message[6] << 8));
            }
            if (u->state == kUcsiReadingConnectorCapability) valid = valid && length >= 2;
            if (u->state == kUcsiReadingInitialStatus) {
                valid = valid && length >= 4;
                if (valid) ucsi_parse_status(u, message, length);
            }
            if (!valid) u->errors++;
            u->init_command = u->state;
            return ucsi_command(u, kUcsiInitAck, out, kUcsiAckCommand);
        }
        break;
    case kUcsiInitAck:
        if (cci & kUcsiCciAckComplete) {
            if (u->errors) {u->state = kUcsiFailed; u->status_valid = 0; return 0;}
            switch (u->init_command) {
            case kUcsiEnablingBasic:
                return ucsi_command(u, kUcsiReadingCapability, out, kUcsiCapability);
            case kUcsiReadingCapability:
                return ucsi_command(u, kUcsiReadingConnectorCapability, out, kUcsiConnectorCapability);
            case kUcsiReadingConnectorCapability:
                return ucsi_command(u, kUcsiReadingInitialStatus, out, kUcsiStatus);
            case kUcsiReadingInitialStatus:
                return ucsi_command(u, kUcsiEnablingChanges, out, ucsi_enable_changes(u));
            default:
                return ucsi_status_done(u, out);
            }
        }
        break;
    case kUcsiAskStatus:
        if (cci & kUcsiCciCommandComplete) {
            if (u->refreshing && u->pdo_quarantined)
                return ucsi_command(u, kUcsiAckStatus, out, kUcsiAckCommand);
            if (!response_ok || length < 4) {
                u->errors++;
                /* A refused optional recheck does not invalidate the last
                 * USB data role. It cannot confirm the old power request. */
                u->rdo = u->source_pdo = 0;
                if (!u->refreshing) u->status_valid = 0;
                return ucsi_command(u, kUcsiAckStatus, out, kUcsiAckCommand);
            }
            ucsi_parse_status(u, message, length);
            return ucsi_command(u, kUcsiAckStatus, out, u->change_read ? kUcsiAckChange : kUcsiAckCommand);
        }
        break;
    case kUcsiAckStatus:
        if (cci & kUcsiCciAckComplete) {
            if (u->refreshing) {
                u->refreshing = false;
                if (u->pdo_quarantined) {
                    // A late status/ACK is only a completion fence.
                    u->status_valid = 0;
                    u->change_read = u->change_pending;
                    u->change_pending = 0;
                    return ucsi_command(u, kUcsiAskStatus, out, kUcsiStatus);
                }
            }
            if (!u->status_valid) {u->state = kUcsiFailed; return 0;}
            if (u->change_read) {u->change_read = 0; u->changes++;}
            return ucsi_status_done(u, out);
        }
        break;
    case kUcsiReadingSourcePdo:
        if (cci & kUcsiCciCommandComplete) {
            /* Unsupported/empty replies do not disable connector changes. */
            u->source_pdo = !u->pdo_quarantined && response_ok && length == 4 &&
                            !u->change_pending ? ucsi_get32(message) : 0;
            return ucsi_command(u, kUcsiAckSourcePdo, out, kUcsiAckCommand);
        }
        break;
    case kUcsiAckSourcePdo:
        if (cci & kUcsiCciAckComplete) {
            if (u->pdo_quarantined) {
                if (!response_ok) break;
                // A completed command ACK is the fence. Reread the actual
                // partner and power direction even if no change was latched.
                u->change_read = u->change_pending;
                u->change_pending = 0;
                return ucsi_command(u, kUcsiAskStatus, out, kUcsiStatus);
            }
            if (!response_ok) u->source_pdo = 0;
            if (u->change_pending) return ucsi_status_done(u, out);
            u->state = kUcsiReady; u->polling = 0;
            return 0;
        }
        break;
    case kUcsiReady:
        u->polls = 0;
        if (u->change_pending) return ucsi_status_done(u, out);
        return 0;
    default:
        return 0;
    }
    u->polling = 1;   /* the state did not move: the tick reads again */
    return 0;
}
/* A message of the USB-C owner. Returns the bytes to send. */
static inline uint32_t ucsi_receive(struct QcomUcsi *u, const uint8_t *data, uint32_t length, uint8_t *out) {
    if (length < 12 || ucsi_get32(data) != QCOM_UCSI_OWNER || u->state == kUcsiIdleOff || u->state == kUcsiFailed) return 0;
    const uint32_t opcode = ucsi_get32(data + 8);
    if (opcode == kUcsiOpNotify) return ucsi_read_request(out);   /* pmic_glink_ucsi_notify: the indication says only to read the CCI */
    if (opcode == kUcsiOpWrite) {
        u->optional_notify = false;
        return ucsi_read_request(out);   /* written: read how the command went */
    }
    if (opcode != kUcsiOpRead || length < 16 + 48) return 0;
    const uint32_t bytes = length - 16;
    if (bytes != 48 && bytes != QCOM_UCSI_V2_BUFFER) return 0;
    u->buffer_bytes = bytes;
    const uint32_t n = ucsi_advance(u, out, data + 12);
    return n ? n : ucsi_take_refresh(u, 0, out);
}
/* Timer fired with no GLINK request in flight. Returns the bytes to send. */
static inline uint32_t ucsi_tick(struct QcomUcsi *u, uint8_t *out) {
    if (!u->polling) return ucsi_take_refresh(u, 0, out);
    if (++u->polls > kUcsiPollsPerCommand && !ucsi_drain_optional(u)) {
        u->state = kUcsiFailed; u->polling = 0; return 0;
    }
    u->polling = 0;
    return ucsi_read_request(out);
}
#endif
