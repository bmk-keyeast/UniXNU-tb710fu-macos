/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Copyright (c) 2026, UniXNU contributors. All rights reserved.
 * See package/Tb710fuPower/LICENSE.QcomUcsi. */
// Host test of QcomUcsi.h against a model of the port manager.
#include "../package/Tb710fuPower/QcomUcsi.h"
#include <assert.h>
#include <stdio.h>
#include <vector>
struct Ppm {
    uint32_t buffer, cci = 0, status, rdo = 0x100320c8; uint64_t last = 0; std::vector<uint64_t> log; bool enabled = false; uint32_t pending = 0;
    uint16_t features = 0;
    uint8_t connectors = 1;
    uint32_t pdo = 0, pdoResult = 4u << 8;
    bool detachDuringPdo = false;
    void write(uint64_t c) {
        last = c; log.push_back(c);
        if (c == kUcsiReset) {cci = kUcsiCciResetComplete; pending = 0;}
        else if ((c & 0xff) == 0x05) {cci = kUcsiCciCommandComplete; enabled = (c & (1ull << 30)) != 0;}
        else if (c == kUcsiCapability) cci = kUcsiCciCommandComplete | (16u << 8);
        else if (c == kUcsiConnectorCapability) cci = kUcsiCciCommandComplete | (2u << 8);
        else if ((c & 0xff) == 0x12) cci = kUcsiCciCommandComplete | (8u << 8);
        else if ((c & 0xff) == 0x10) {
            cci = kUcsiCciCommandComplete | pdoResult;
            if (detachDuringPdo) {pending = 2; status = 0;}
        }
        else if ((c & 0xff) == 0x04) {cci = kUcsiCciAckComplete; if (c & 1ull << 16) pending = 0;}

    }
    uint32_t readAnswer(uint8_t *m) {
        memset(m, 0, 16 + buffer); ucsi_put32(m, QCOM_UCSI_OWNER); ucsi_put32(m + 4, 1); ucsi_put32(m + 8, kUcsiOpRead);
        ucsi_put32(m + 12 + kUcsiOffVersion, buffer == 48 ? 0x0110 : 0x0200);
        ucsi_put32(m + 12 + kUcsiOffCci, cci | pending);
        uint8_t *message = m + 12 + kUcsiOffMessageIn;
        if (last == kUcsiCapability) {
            message[4] = connectors;
            message[5] = static_cast<uint8_t>(features);
            message[6] = static_cast<uint8_t>(features >> 8);
        } else if (last == kUcsiStatus) {
            ucsi_put32(message, status);
            ucsi_put32(message + 4, rdo);
        } else if ((last & 0xff) == 0x10) {
            ucsi_put32(message, pdo);
        }
        return 16 + buffer;
    }
};
static void run(QcomUcsi &u, Ppm &p, uint32_t n, uint8_t *out) {
    uint8_t in[QCOM_UCSI_MAX_MESSAGE];
    for (unsigned guard = 0; n && guard < 200; ++guard) {
        if (ucsi_get32(out + 8) == kUcsiOpWrite) {
            uint64_t c = ucsi_get32(out + 12 + kUcsiOffControl) | (uint64_t)ucsi_get32(out + 12 + kUcsiOffControl + 4) << 32;
            assert(n == 16 + p.buffer);
            p.write(c);
            uint8_t ack[16] = {}; ucsi_put32(ack, QCOM_UCSI_OWNER); ucsi_put32(ack + 4, 1); ucsi_put32(ack + 8, kUcsiOpWrite);
            n = ucsi_receive(&u, ack, 16, out);
        } else {
            uint32_t m = p.readAnswer(in);
            n = ucsi_receive(&u, in, m, out);
        }
    }
}
static void test_selected_pdo(uint32_t buffer) {
    Ppm p;
    p.buffer = buffer;
    p.status = (1u << 19) | (3u << 16);  // connected PD sink
    p.features = 1u << 4;
    p.pdo = (180u << 10) | 300u;              // fixed 9 V, 3 A
    p.rdo = (2u << 28) | (200u << 10) | 300u;
    QcomUcsi u; uint8_t out[QCOM_UCSI_MAX_MESSAGE];
    run(u, p, ucsi_start(&u, out), out);
    QcomUcsiPdRequest r = {};
    assert(ucsi_pd_request(&u, &r));
    assert(!r.pps && r.min_mv == 9000 && r.max_mv == 9000 && r.max_ma == 3000);
    assert(r.requested_mv == 9000 && r.requested_ma == 2000);
    assert(p.log[p.log.size() - 2] == 0x401810010ull && p.log.back() == kUcsiAckCommand);
    uint8_t ind[12] = {}; ucsi_put32(ind, QCOM_UCSI_OWNER);
    ucsi_put32(ind + 4, 2); ucsi_put32(ind + 8, kUcsiOpNotify);
    auto notify = [&]() {
        p.pending = 2;
        run(u, p, ucsi_receive(&u, ind, sizeof ind, out), out);
        assert(u.state == kUcsiReady && u.status_valid && !p.pending);
    };
    // Selected third object, PPS APDO 3.3-11 V / 3 A, request 8.56 V / 2.5 A.
    p.pdo = 0xc0000000u | (110u << 17) | (33u << 8) | 60u;
    p.rdo = (3u << 28) | (428u << 9) | 50u;
    notify();
    assert(p.log[p.log.size() - 2] == 0x402810010ull && p.log.back() == kUcsiAckCommand);
    assert(ucsi_pd_request(&u, &r) && r.pps);
    assert(r.min_mv == 3300 && r.max_mv == 11000 && r.max_ma == 3000);
    assert(r.requested_mv == 8560 && r.requested_ma == 2500);
    // If GLINK rejects just this optional write, port status and further
    // hotplug notifications still work. A missing read is not a rejection.
    assert(ucsi_status_done(&u, out) && u.state == kUcsiReadingSourcePdo);
    assert(!ucsi_optional_write_rejected(&u, kUcsiOpRead));
    assert(ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    assert(u.state == kUcsiReady && u.status_valid && u.connected && !u.source_pdo);
    assert(!ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    notify();
    assert(ucsi_pd_request(&u, &r) && r.pps);
    const uint32_t original = p.rdo;
    for (uint32_t bad : {original | (1u << 7), original | (1u << 20),
                          (3u << 28) | (551u << 9) | 50u, (3u << 28) | (164u << 9) | 50u,
                          (3u << 28) | (428u << 9) | 61u, (3u << 28) | (428u << 9)}) {
        p.rdo = bad;
        notify();
        assert(!ucsi_pd_request(&u, &r) && !r.pps && !r.requested_mv);
    }
    p.rdo = original;
    for (uint32_t result : {0u, 8u << 8, (uint32_t)kUcsiCciNotSupported, (uint32_t)kUcsiCciError}) {
        p.pdoResult = result;
        notify();
        assert(!u.source_pdo && !ucsi_pd_request(&u, &r));
    }
    p.pdoResult = 4u << 8;
    p.pdo |= 1u << 28;  // another APDO variant, never decode as PPS
    notify();
    assert(!ucsi_pd_request(&u, &r));
    p.pdo &= ~(1u << 28);
    p.status |= 1u << 20; // power source/OTG, no partner source query
    notify();
    assert(!u.source_pdo && p.log.back() == kUcsiAckChange);
    p.status &= ~(1u << 20);
    for (uint32_t bad : {0u, 8u << 28}) {
        p.rdo = bad;
        notify();
        assert(!u.source_pdo && p.log.back() == kUcsiAckChange);
    }
    p.rdo = original;
    p.detachDuringPdo = true;
    notify();
    assert(!u.connected && !u.source_pdo && !ucsi_pd_request(&u, &r));
    assert(p.log.back() == kUcsiAckChange && p.log[p.log.size() - 2] == kUcsiStatus);
    p.status = (1u << 19) | (3u << 16);
    p.features = 0; p.detachDuringPdo = false;
    run(u, p, ucsi_start(&u, out), out);
    assert(u.connected && !u.source_pdo && !ucsi_pd_request(&u, &r));
    assert((p.log[p.log.size() - 2] & 0xffu) == 0x05);
}
static void test_contract_refresh(uint32_t bytes) {
    Ppm p;
    p.buffer = bytes;
    p.features = 1u << 4;
    // USB host with a powered dock. Data role does not select power direction.
    p.status = (uint32_t(kUcsiPartnerUfp) << 29) | (1u << 21) | (1u << 19) | (3u << 16);
    p.rdo = 0x6301f43cu;
    p.pdo = 0xc0000000u | (110u << 17) | (33u << 8) | 60u;
    uint8_t out[QCOM_UCSI_MAX_MESSAGE], in[QCOM_UCSI_MAX_MESSAGE];
    QcomUcsi u = {};
    QcomUcsiPdRequest r = {};
    assert(ucsi_power_role(&u) == kUcsiPowerUnknown);
    run(u, p, ucsi_start(&u, out), out);
    assert(u.status_reads == 1 && ucsi_power_role(&u) == kUcsiPowerSink);
    assert(ucsi_pd_request(&u, &r) && r.pps && r.requested_mv == 5000 && r.requested_ma == 3000);
    assert(ucsi_voltage_delta_mv(&r, 7873) == 2873 && ucsi_voltage_delta_mv(&r, 7954) == 2954);
    assert(p.log[p.log.size() - 2] == 0x405810010ull);
    // A new operating point can have the same object position and no CCI
    // connector indication. Never issue a connector ACK for a passive read.
    p.rdo = (6u << 28) | (397u << 9) | 55u;
    const auto before = p.log.size();
    ucsi_request_refresh(&u);
    assert(!ucsi_pd_request(&u, &r) && !ucsi_take_refresh(&u, kUcsiOpRead, out));
    assert(u.refresh_due);
    run(u, p, ucsi_take_refresh(&u, 0, out), out);
    const std::vector<uint64_t> expected = {kUcsiStatus, kUcsiAckCommand, 0x405810010ull, kUcsiAckCommand};
    assert(std::vector<uint64_t>(p.log.begin() + before, p.log.end()) == expected);
    assert(u.status_reads == 2 && !u.changes && !u.refresh_due && !u.refreshing);
    assert(ucsi_pd_request(&u, &r) && r.pps && r.requested_mv == 7940 && r.requested_ma == 2750);
    assert(ucsi_voltage_delta_mv(&r, 7938) == 2);
    // A PPS-shaped RDO is not a valid 1.25 A fixed request with a 0.6 A
    // maximum. A GiveBack request carries the minimum in that field instead.
    p.rdo = 0x6301f43cu;
    p.pdo = (180u << 10) | 300u;
    ucsi_request_refresh(&u);
    run(u, p, ucsi_take_refresh(&u, 0, out), out);
    assert(!ucsi_pd_request(&u, &r));
    p.rdo |= 1u << 27;
    ucsi_request_refresh(&u);
    run(u, p, ucsi_take_refresh(&u, 0, out), out);
    assert(ucsi_pd_request(&u, &r) && !r.pps && r.requested_ma == 1250);
    // A queued recheck must wait until a GET_PDOS is acknowledged. Multiple
    // battery changes collapse into just one extra status transaction.
    const auto reads = u.status_reads;
    assert(ucsi_status_done(&u, out));
    p.write(0x405810010ull);
    ucsi_request_refresh(&u);
    ucsi_request_refresh(&u);
    assert(!ucsi_take_refresh(&u, 0, out));
    p.status |= 1u << 20;
    run(u, p, ucsi_receive(&u, in, p.readAnswer(in), out), out);
    assert(u.status_reads == reads + 1 && ucsi_power_role(&u) == kUcsiPowerSource);
    assert(!u.source_pdo && !ucsi_pd_request(&u, &r));
    // An explicit GLINK refusal leaves USB data role intact. Poll only
    // because an indication was received before the negative response.
    ucsi_request_refresh(&u);
    assert(ucsi_take_refresh(&u, 0, out));
    p.status = p.rdo = 0;
    p.pending = 2;
    assert(!ucsi_notify_ready(&u, kUcsiOpWrite));
    assert(ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    assert(u.polling && !u.rdo && !u.refreshing && ucsi_power_role(&u) == kUcsiPowerSource);
    run(u, p, ucsi_tick(&u, out), out);
    assert(u.state == kUcsiReady && ucsi_power_role(&u) == kUcsiPowerDetached);
    assert(ucsi_idle_detached(&u));
    for (unsigned n = 0; n < 10; ++n) {
        auto stale = u;
        switch (n) {
            case 0: stale.change_read = 1; break;
            case 1: stale.change_pending = 1; break;
            case 2: stale.polling = 1; break;
            case 3: stale.status_valid = 0; break;
            case 4: stale.connected = 1; break;
            case 5: stale.refresh_due = true; break;
            case 6: stale.refreshing = true; break;
            case 7: stale.optional_notify = true; break;
            case 8: stale.state = kUcsiFailed; break;
            case 9: stale.status_reads = 0; break;
        }
        assert(!ucsi_idle_detached(&stale));
    }
    assert(p.log.back() == kUcsiAckChange && u.changes == 1);
    // Real connector events win over a pending refresh even if discovered
    // during the periodic status command. Only the real event gets ACK_CC_CI.
    const auto now = p.log.size();
    ucsi_request_refresh(&u);
    assert(ucsi_take_refresh(&u, 0, out));
    p.write(kUcsiStatus);
    ucsi_request_refresh(&u);
    p.status = (1u << 19);
    p.pending = 2;
    run(u, p, ucsi_receive(&u, in, p.readAnswer(in), out), out);
    const std::vector<uint64_t> event = {kUcsiStatus, kUcsiAckCommand, kUcsiStatus, kUcsiAckChange};
    assert(std::vector<uint64_t>(p.log.begin() + now, p.log.end()) == event);
    assert(!u.refresh_due && !u.refreshing && !p.pending && u.changes == 2);
    // Unsupported optional status rechecks still get only a command ACK.
    // No previous contract is republished and normal notifications survive.
    ucsi_request_refresh(&u);
    assert(ucsi_take_refresh(&u, 0, out));
    p.cci = kUcsiCciCommandComplete | kUcsiCciNotSupported;
    run(u, p, ucsi_receive(&u, in, p.readAnswer(in), out), out);
    assert(ucsi_power_role(&u) == kUcsiPowerSink && !u.rdo && u.state == kUcsiReady);
    assert(!ucsi_pd_request(&u, &r) && !u.polling && p.log.back() == kUcsiAckCommand);
}
// A battery notification or minute refresh may arrive after a passive
// read has been dispatched but before GLINK explicitly refuses its write.
// No connector hint follows. Consume the one independent recheck once.
static void test_queued_refresh_after_refusal(uint32_t bytes, bool pdo) {
    Ppm p;
    p.buffer = bytes;
    p.features = pdo ? 1u << 4 : 0; // this board may omit PDO details
    p.status = (1u << 19) | (3u << 16);
    p.rdo = 0x6301f43cu;
    p.pdo = 0xc0000000u | (110u << 17) | (33u << 8) | 60u;
    QcomUcsi u;
    uint8_t out[QCOM_UCSI_MAX_MESSAGE];
    run(u, p, ucsi_start(&u, out), out);
    assert(u.state == kUcsiReady && u.status_reads == 1);
    if (pdo) {
        assert(ucsi_status_done(&u, out) && u.state == kUcsiReadingSourcePdo);
    } else {
        ucsi_request_refresh(&u);
        assert(ucsi_take_refresh(&u, 0, out) && u.refreshing);
    }
    const auto start = p.log.size();
    p.rdo = 0x63038c3cu;
    ucsi_request_refresh(&u);
    ucsi_request_refresh(&u);
    assert(!ucsi_take_refresh(&u, kUcsiOpWrite, out));
    assert(ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    assert(u.refresh_due && u.state == kUcsiReady && !u.source_pdo);
    assert(ucsi_needs_tick(&u));
    const auto n = ucsi_tick(&u, out);
    assert(n && u.state == kUcsiAskStatus && u.refreshing && !u.refresh_due);
    run(u, p, n, out);
    assert(u.state == kUcsiReady && u.rdo == p.rdo && u.status_reads == 2);
    assert(!ucsi_needs_tick(&u) && !ucsi_tick(&u, out));
    assert(!u.changes && !u.change_pending && !u.change_read);
    assert(p.log.size() == start + (pdo ? 4u : 2u));
    assert(p.log[start] == kUcsiStatus && p.log[start + 1] == kUcsiAckCommand);
    QcomUcsiPdRequest r = {};
    if (pdo) {
        assert(ucsi_pd_request(&u, &r) && r.pps);
        assert(r.requested_mv == 9080 && r.requested_ma == 3000);
    } else {
        assert(!ucsi_pd_request(&u, &r) && !r.pps && !r.requested_mv);
    }
    // A refusal without a newer request must not create a retry loop.
    ucsi_request_refresh(&u);
    assert(ucsi_take_refresh(&u, 0, out));
    assert(ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    assert(!ucsi_needs_tick(&u) && !ucsi_tick(&u, out));
}
static void test_refresh_timeout(uint32_t bytes, bool missingAck) {
    Ppm p;
    p.buffer = bytes;
    p.features = 1u << 4;
    p.status = (1u << 19) | (3u << 16);
    p.pdo = (180u << 10) | 300u;
    QcomUcsi u; uint8_t out[QCOM_UCSI_MAX_MESSAGE], in[QCOM_UCSI_MAX_MESSAGE];
    run(u, p, ucsi_start(&u, out), out);
    ucsi_request_refresh(&u);
    assert(ucsi_take_refresh(&u, 0, out));
    p.write(kUcsiStatus);
    if (missingAck) {
        assert(ucsi_receive(&u, in, p.readAnswer(in), out));
        assert(u.state == kUcsiAckStatus);
        p.write(kUcsiAckCommand);
    }
    assert(ucsi_drain_optional(&u));
    assert(!u.status_valid && !u.rdo && !u.source_pdo && u.polling && u.pdo_quarantined);
    assert(ucsi_poll_delay(&u) == kUcsiDrainPollMs);
    const auto reads = u.status_reads;
    p.status = p.rdo = 0;
    p.pending = 2;
    if (!missingAck) p.cci = kUcsiCciCommandComplete | (4u << 8);
    run(u, p, ucsi_tick(&u, out), out);
    assert(u.state == kUcsiReady && u.status_valid && !u.connected && !u.refreshing);
    assert(u.status_reads == reads + 1 && u.pdo_quarantined && u.changes == 1);
    assert(p.log.back() == kUcsiAckChange);
    ucsi_request_refresh(&u);
    assert(!ucsi_take_refresh(&u, 0, out));
}
static void test_detach_before_pdo_refusal(uint32_t bytes) {
    Ppm p;
    p.buffer = bytes;
    p.features = 1u << 4;
    p.status = (1u << 19) | (3u << 16) | (uint32_t(kUcsiPartnerUfp) << 29);
    p.pdo = (180u << 10) | 300u;
    QcomUcsi u; uint8_t out[QCOM_UCSI_MAX_MESSAGE];
    run(u, p, ucsi_start(&u, out), out);
    assert(u.connected && u.source_pdo && ucsi_notify_ready(&u, 0));
    assert(ucsi_status_done(&u, out) && ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    assert(!ucsi_tick(&u, out));  // no indication, no extra read

    // Only one detach indication, before the negative GLINK write result.
    // No GET_PDOS reached the PPM and there is no subsequent interrupt.
    assert(ucsi_status_done(&u, out) && u.state == kUcsiReadingSourcePdo);
    const auto start = p.log.size();
    ucsi_request_refresh(&u); // CCI has priority over a newer battery refresh
    p.status = p.rdo = 0;
    p.pending = 2;
    assert(!ucsi_notify_ready(&u, kUcsiOpWrite));
    assert(ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    assert(u.status_valid && u.connected && !u.source_pdo);
    const auto n = ucsi_tick(&u, out);
    assert(n == 12 && ucsi_get32(out + 8) == kUcsiOpRead);
    run(u, p, n, out);
    assert(!u.connected && u.status_valid && u.state == kUcsiReady && !u.polling);
    assert(!p.pending && p.log.size() == start + 2);
    assert(p.log[start] == kUcsiStatus && p.log.back() == kUcsiAckChange);
}
static void test_pdo_timeout(uint32_t bytes, bool missingAck) {
    Ppm p;
    p.buffer = bytes;
    p.features = 1u << 4;
    p.status = (1u << 19) | (3u << 16);
    p.pdo = (180u << 10) | 300u;
    QcomUcsi u; uint8_t out[QCOM_UCSI_MAX_MESSAGE], in[QCOM_UCSI_MAX_MESSAGE];
    run(u, p, ucsi_start(&u, out), out);
    assert(u.state == kUcsiReady && u.source_pdo);
    // Start another optional transaction and lose its GLINK read or ACK.
    assert(ucsi_status_done(&u, out));
    assert(!ucsi_notify_ready(&u, kUcsiOpWrite));
    p.write(0x400810010ull);
    if (missingAck) {
        assert(ucsi_receive(&u, in, p.readAnswer(in), out));
        assert(u.state == kUcsiAckSourcePdo);
        p.write(kUcsiAckCommand);
    }
    assert(ucsi_drain_optional(&u) && u.polling && u.pdo_quarantined);
    assert(!ucsi_optional_write_rejected(&u, kUcsiOpWrite));
    assert(!u.status_valid && !u.rdo && !u.source_pdo && ucsi_poll_delay(&u) == kUcsiDrainPollMs);
    uint8_t write[16] = {};
    ucsi_put32(write, QCOM_UCSI_OWNER);
    ucsi_put32(write + 4, 1);
    ucsi_put32(write + 8, kUcsiOpWrite);
    assert(ucsi_expected_reply(kUcsiOpWrite, write, sizeof write));
    assert(!ucsi_expected_reply(kUcsiOpRead, write, sizeof write));
    assert(!ucsi_expected_reply(kUcsiOpWrite, write, 12));
    ucsi_put32(write + 4, 2);
    assert(!ucsi_expected_reply(kUcsiOpWrite, write, sizeof write));
    // Unmatched replies and busy CCI never issue a second GET or an ACK.
    for (unsigned i = 0; i <= kUcsiPollsPerCommand; ++i) {
        assert(ucsi_tick(&u, out) == 12 && ucsi_get32(out + 8) == kUcsiOpRead);
        p.cci = i ? kUcsiCciBusy : missingAck ? kUcsiCciCommandComplete | (4u << 8) : kUcsiCciAckComplete;
        assert(!ucsi_receive(&u, in, p.readAnswer(in), out));
        assert(!u.status_valid && u.polling && !u.source_pdo);
    }
    if (!missingAck) {
        p.cci = kUcsiCciCommandComplete | (4u << 8);
        assert(ucsi_receive(&u, in, p.readAnswer(in), out));
        assert(ucsi_get32(out + 12 + kUcsiOffControl) == kUcsiAckCommand && !u.source_pdo);
    }
    p.pending = 2;
    p.cci = kUcsiCciAckComplete | kUcsiCciCommandComplete;
    assert(!ucsi_receive(&u, in, p.readAnswer(in), out) && !u.change_pending);
    p.cci = kUcsiCciAckComplete | kUcsiCciError;
    assert(!ucsi_receive(&u, in, p.readAnswer(in), out) && !u.change_pending);
    p.cci = kUcsiCciAckComplete;
    assert(ucsi_receive(&u, in, p.readAnswer(in), out));
    assert(u.state == kUcsiAskStatus && ucsi_get32(out + 12 + kUcsiOffControl) == kUcsiStatus);
    // The lost 4-byte PDO arrives while waiting for the new status. It
    // must never appear as a connector or trigger an unsolicited ACK.
    p.cci = kUcsiCciCommandComplete | (4u << 8);
    assert(!ucsi_receive(&u, in, p.readAnswer(in), out));
    assert(!u.status_valid && u.state == kUcsiAskStatus && u.polling);
    p.status = 0; p.rdo = 0;
    p.write(kUcsiStatus);
    run(u, p, ucsi_tick(&u, out), out);
    assert(u.state == kUcsiReady && u.status_valid && !u.connected && !u.source_pdo);
    assert(!p.pending && p.log.back() == kUcsiAckChange);
    p.cci = kUcsiCciCommandComplete | (4u << 8) | 2u;
    assert(!ucsi_receive(&u, in, p.readAnswer(in), out) && !u.change_pending && u.polling);
    p.cci = 0;
    // A new PD connection still receives connector events and uses the
    // ordinary battery manager data. PDO reads resume only after a restart.
    p.status = (1u << 19) | (3u << 16);
    p.rdo = 0x100320c8u; p.pending = 2;
    run(u, p, ucsi_read_request(out), out);
    assert(u.state == kUcsiReady && u.connected && u.pdo_quarantined && !u.source_pdo);
    assert(p.log.back() == kUcsiAckChange && !ucsi_drain_optional(&u));
    run(u, p, ucsi_start(&u, out), out);
    assert(!u.pdo_quarantined && u.source_pdo && u.status_valid);
}

int main() {
    for (uint32_t bytes : {48u, (uint32_t)QCOM_UCSI_V2_BUFFER}) {
        test_contract_refresh(bytes);
        test_queued_refresh_after_refusal(bytes, false);
        test_queued_refresh_after_refusal(bytes, true);
        test_refresh_timeout(bytes, false);
        test_refresh_timeout(bytes, true);
    }
    test_detach_before_pdo_refusal(48);
    test_detach_before_pdo_refusal(QCOM_UCSI_V2_BUFFER);
    for (bool missingAck : {true, false}) {
        test_pdo_timeout(48, missingAck);
        test_pdo_timeout(QCOM_UCSI_V2_BUFFER, missingAck);
    }
    test_selected_pdo(48);
    test_selected_pdo(QCOM_UCSI_V2_BUFFER);
    for (uint32_t buffer : {48u, (uint32_t)QCOM_UCSI_V2_BUFFER}) for (uint32_t latched : {0u, (uint32_t)kUcsiCciResetComplete}) {
        Ppm p; p.buffer = buffer; p.cci = latched;
        p.features = latched ? 0xd4u : 0;
        p.status = 1u << 19 | 1u << 21 | (uint32_t)kUcsiPartnerDfp << 29;
        QcomUcsi u; uint8_t out[QCOM_UCSI_MAX_MESSAGE];
        run(u, p, ucsi_start(&u, out), out);
        assert(u.state == kUcsiReady); assert(u.status_valid && u.connected && u.usb && u.partner == kUcsiPartnerDfp);
        assert(u.rdo == p.rdo); assert(u.version == (buffer == 48 ? 0x0110u : 0x0200u)); assert(p.enabled);
        assert(latched ? p.log[0] == kUcsiClearReset && p.log[1] == kUcsiReset : p.log[0] == kUcsiReset);
        const uint64_t changeMask = latched ? 0xdbe70005ull : 0xda050005ull;
        const uint64_t enableChanges = changeMask | (buffer == 48 ? 0 : 1ull << 32);
        const std::vector<uint64_t> init = {
            kUcsiEnableBasic, kUcsiAckCommand, kUcsiCapability, kUcsiAckCommand,
            kUcsiConnectorCapability, kUcsiAckCommand, kUcsiStatus, kUcsiAckCommand,
            enableChanges, kUcsiAckCommand,
        };
        assert(std::vector<uint64_t>(p.log.begin() + (latched ? 2 : 1), p.log.end()) == init);
        const size_t commands = p.log.size();
        // A notification with nothing changed, as after every command: reads the CCI and writes nothing.
        uint8_t ind[12]; ucsi_put32(ind, QCOM_UCSI_OWNER); ucsi_put32(ind + 4, 2); ucsi_put32(ind + 8, kUcsiOpNotify);
        run(u, p, ucsi_receive(&u, ind, 12, out), out);
        assert(u.state == kUcsiReady); assert(p.log.size() == commands); assert(u.changes == 0);
        // A change: the charger goes away. Status, then its acknowledge, then the connector bits are gone.
        p.status = 0; p.pending = 1u << 1;
        run(u, p, ucsi_receive(&u, ind, 12, out), out);
        assert(u.state == kUcsiReady); assert(!u.connected); assert(u.changes == 1); assert(p.pending == 0);
        assert(p.log.back() == kUcsiAckChange);
        // A change during the status of another one is taken after its acknowledge.
        p.status = 1u << 19 | 1u << 21 | (uint32_t)kUcsiPartnerDfp << 29; p.pending = 1u << 1;
        uint32_t n = ucsi_receive(&u, ind, 12, out);
        assert(n == 12); uint8_t in[QCOM_UCSI_MAX_MESSAGE]; n = ucsi_receive(&u, in, p.readAnswer(in), out);
        assert(n && u.state == kUcsiAskStatus && u.change_read);
        p.write(kUcsiStatus); p.status = 1u << 19 | (uint32_t)kUcsiPartnerUfp << 29;   // it changes again after this read
        n = ucsi_receive(&u, in, p.readAnswer(in), out);
        // Process the combined acknowledgement returned by the client.
        run(u, p, n, out);
        p.pending = 1u << 1;
        run(u, p, ucsi_receive(&u, ind, 12, out), out);
        assert(u.state == kUcsiReady); assert(u.connected && u.partner == kUcsiPartnerUfp && u.changes == 3); assert(p.pending == 0);
        // Busy hides the rest of the CCI.
        p.cci = kUcsiCciBusy | 1u << 1; const size_t before = p.log.size();
        ucsi_receive(&u, ind, 12, out); n = ucsi_receive(&u, in, p.readAnswer(in), out); assert(!n && p.log.size() == before);
        p.cci = 0;
    }
    {
        Ppm p; p.buffer = 48; p.status = 0; p.connectors = 0;
        QcomUcsi u; uint8_t out[QCOM_UCSI_MAX_MESSAGE];
        run(u, p, ucsi_start(&u, out), out);
        assert(u.state == kUcsiFailed && !u.status_valid && !p.enabled);
        assert(p.log.back() == kUcsiAckCommand && p.log[p.log.size() - 2] == kUcsiCapability);
    }
    // A manager that stops answering ends in failed, not in a loop.
    {Ppm p; p.buffer = 48; p.status = 0; QcomUcsi u; uint8_t out[QCOM_UCSI_MAX_MESSAGE], in[QCOM_UCSI_MAX_MESSAGE];
     ucsi_start(&u, out); uint32_t n = ucsi_receive(&u, in, p.readAnswer(in), out); assert(n && u.state == kUcsiResetting);
     p.cci = 0; ucsi_receive(&u, in, p.readAnswer(in), out); assert(u.polling);
     for (unsigned i = 0; i < kUcsiPollsPerCommand + 2 && u.state != kUcsiFailed; ++i) {u.polling = 1; ucsi_tick(&u, out);}
     assert(u.state == kUcsiFailed);}
    puts("PASS");
}
