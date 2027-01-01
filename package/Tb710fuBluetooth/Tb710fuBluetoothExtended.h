// SPDX-License-Identifier: BSD-2-Clause-Patent
// HCI compatibility for a legacy-scanning host on WCN7850. Bluetooth Core,
// Vol 4, Part E sections 3.1.1, 7.8.52-7.8.58 and 7.8.64-7.8.66, 7.7.65.13.
// The controller, never the user-space application, receives the extended
// commands. The host keeps ownership of discovery, connections and pairing.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct Tb710fuBtExtended {
    enum Path : uint8_t { Unselected, Legacy, Native, Converted } path;
    bool feature, commands, requested;
    bool reports, directed, enhanced;
    uint8_t scanPolicy;
    uint32_t scanStarts, rxReports, rxExtended;
    uint32_t penReports, rejected, createRequests, errors, lastError;
    uint32_t dockMatches, dockOther, dockLinks;
    uint32_t tipMatches, tipOther, tipLinks;
    // The input driver supplies a comparison only during an active
    // pen search. No address is returned, logged, or converted into an ID.
    int (*compareDock)(const uint8_t *);

    int comparePublic(uint8_t type, const uint8_t *address) const {
        return compareDock && (type == 0 || type == 2) ? compareDock(address) : 0;
    }
    bool dirty;

    static uint16_t word(const uint8_t *p) {
        return uint16_t(p[0] | (uint16_t(p[1]) << 8));
    }
    static void put16(uint8_t *p, uint16_t v) {
        p[0] = uint8_t(v); p[1] = uint8_t(v >> 8);
    }
    static bool supports(const uint8_t *bits, size_t n) {
        // 2035..2039 (advertising set 0), 2041..2043 (scan + initiator).
        return n == 64 && (bits[36] & 0x3e) == 0x3e && (bits[37] & 0xe0) == 0xe0;
    }
    bool available() const { return requested && feature && commands; }

    // Only complete undirected connectable 1M reports for this pen family
    // may be presented as a new legacy peer. The two observed AD layouts
    // have a 2- or 4-byte service list. Keep HID and identify a shortened
    // list as incomplete. Never infer identity from RSSI or manufacture PnP.
    static uint8_t penData(const uint8_t *data, size_t length, uint8_t *out, bool dockMatch) {
        static const char model[] = "Lenovo Tab Pen Pro";
        const uint8_t *name = nullptr, *appearance = nullptr, *flags = nullptr, *hid = nullptr;
        bool complete = false;
        uint8_t nameType = 0, nameSize = 0;
        for (size_t i = 0; i < length;) {
            const size_t count = data[i++];
            if (!count || count > length - i) return 0;
            const uint8_t type = data[i];
            const uint8_t *value = data + i + 1;
            if (type == 0x09 || type == 0x08) {
                // Preserve an actual shortened name only if the attached
                // pen agrees. Never manufacture the missing model suffix.
                const bool shortHint = type == 8 && dockMatch &&
                    (count == 15 || count == 17 || count == 18 || count == sizeof(model));
                if (name || (!shortHint && (type != 9 || count != sizeof(model)))) return 0;
                for (size_t j = 0; j < count-1; ++j)
                    if (value[j] != uint8_t(model[j])) return 0;
                name = value; nameType = type; nameSize = uint8_t(count);
            } else if (type == 0x19) {
                if (appearance || count != 3 || word(value) != 0x03c7) return 0;
                appearance = value;
            } else if (type == 0x01) {
                if (flags || count != 2) return 0;
                flags = value;
            } else if (type == 0x02 || type == 0x03) {
                if (count < 3 || !(count & 1u)) return 0;
                for (size_t j = 0; j + 2 <= count - 1; j += 2) {
                    if (word(value + j) == 0x1812) {
                        if (hid) return 0;
                        hid = value + j;
                        complete = type == 3 && count == 3;
                    }
                }
            }
            i += count;
        }
        if (!name || !appearance || !flags || !hid) return 0;
        static_assert(3 + 4 + 4 + sizeof(model) + 1 == 31, "advertising budget");
        out[0] = 2; out[1] = 1; out[2] = *flags;
        out[3] = 3; out[4] = 0x19; out[5] = appearance[0]; out[6] = appearance[1];
        out[7] = 3; out[8] = complete ? 3 : 2; out[9] = hid[0]; out[10] = hid[1];
        out[11] = nameSize; out[12] = nameType;
        for (size_t i = 0; i+1 < nameSize; ++i) out[13+i] = name[i];
        return uint8_t(12 + nameSize);
    }

    // In-place H4 event conversion. Each report becomes at most one
    // smaller H4 event. Validate the whole batch before emitting a prefix.
    size_t advertising(uint8_t *ev, size_t len) {
        dirty = true;
        if (len < 5 || len > 258 || len != size_t(ev[2]) + 3 || !ev[4]) {
            ++rejected; return 0;
        }
        const unsigned count = ev[4];
        size_t pos = 5;
        for (unsigned i = 0; i < count; ++i) {
            if (len - pos < 24 || size_t(ev[pos+23]) > len - pos - 24) {
                ++rejected; return 0;
            }
            pos += 24 + ev[pos+23];
        }
        if (pos != len) { ++rejected; return 0; }
        pos = 5;
        size_t used = 0;
        for (unsigned i = 0; i < count; ++i) {
            uint8_t packet[46] = {4,0x3e,0,2,1};
            const uint8_t *p = ev + pos;
            const uint16_t kind = word(p);
            const size_t n = p[23];
            pos += 24+n;
            ++rxReports;
            const bool legacy = (kind & 0x10u) != 0;
            if (!legacy) ++rxExtended;
            if (p[2] > 3 || (kind & 0xffe0u)) { ++rejected; continue; }
            packet[6] = p[2];
            for (size_t j=0; j<6; ++j) packet[7+j] = p[3+j];
            size_t size = 0;
            if (legacy) {
                if (n > 31) { ++rejected; continue; }
                switch (kind) {
                case 0x13: packet[5] = 0; break; // ADV_IND
                case 0x15: packet[5] = 1; break; // ADV_DIRECT_IND
                case 0x12: packet[5] = 2; break; // ADV_SCAN_IND
                case 0x10: packet[5] = 3; break; // ADV_NONCONN_IND
                case 0x1a: case 0x1b: packet[5] = 4; break; // SCAN_RSP
                default: ++rejected; continue;
                }
                // A directed report to an unresolved RPA uses subevent 0B.
                if (kind == 0x15 && directed && scanPolicy >= 2 && p[16] == 0xfe) {
                    packet[3] = 0x0b; packet[13] = 1;
                    for (size_t j=0; j<6; ++j) packet[14+j] = p[17+j];
                    packet[20] = p[13];
                    size = 21;
                } else {
                    if (!reports) continue;
                    packet[13] = uint8_t(n);
                    for (size_t j=0; j<n; ++j) packet[14+j] = p[24+j];
                    packet[14+n] = p[13];
                    size = 15+n;
                }
            } else {
                if (!reports || kind != 1 || p[9] != 1 || p[10] != 1 || n < 27) continue;
                const int cmp = comparePublic(p[2],p+3);
                const uint8_t kept = penData(p+24, n, packet+14, cmp > 0);
                if (!kept) continue;
                // Only narrow the explicitly requested user search for
                // this model. With no current public hint use normal discovery.
                if (cmp == -2) { ++tipOther; continue; }
                if (cmp < 0) { ++dockOther; continue; }
                if (cmp == 2) ++tipMatches;
                if (cmp == 1) ++dockMatches;
                packet[5] = 0; packet[13] = kept; packet[14+kept] = p[13];
                size = 15+kept;
                ++penReports;
            }
            if (used + size > pos) { ++rejected; return 0; }
            packet[2] = uint8_t(size-3);
            for (size_t j=0; j<size; ++j) ev[used++] = packet[j];
        }
        return used;
    }

    // At most one translated command is on the wire. Additional commands
    // needed to construct set 0 use the same host credit, sequentially.
    struct Operation {
        uint16_t host, wire;
        uint8_t own, policy, enable;
        uint16_t requestedMask;
        bool highDuty, extendedMask;
        uint8_t random[6];
        bool before;
    } staged, pending;
    uint8_t resume[36];
    bool ready, waitCredit, retired;
    // Changing clients is not a controller reset. An old command can still
    // complete, but must not complete the same opcode for a different client.
    uint8_t random[6], setOwn, power;
    bool randomValid, setValid, powerValid, highDuty, extendedMask;
    uint16_t eventMask;
    bool maskSet;

    void transportChanged() {
        // A TTY close is not a controller reset. Retain the family and the
        // controller state, discard work belonging to the old client.
        retired = pending.wire != 0;
        staged = {}; ready = waitCredit = false;
        for (auto &v : resume) v = 0;
        dirty = true;
    }
    void resetController() {
        pending = {};
        transportChanged();
        setValid = powerValid = randomValid = highDuty = extendedMask = false;
        setOwn = power = scanPolicy = 0;
        for (auto &v : random) v = 0;
        reports = directed = enhanced = false;
        eventMask = 0; maskSet = false;
        path = Unselected;
    }
    static bool legacyCommand(uint16_t op) { return op >= 0x2006 && op <= 0x200d; }
    static bool nativeScan(uint16_t op) {
        // Reading the advertising set count or data length also commits the
        // radio to extended commands. It says nothing about how the host
        // wants to receive scan reports. Only an actual scan/initiator does.
        return (op >= 0x2041 && op <= 0x2043) || op == 0x2085;
    }
    void stageMask(uint8_t *p) {
        staged.host = staged.wire = 0x2001;
        staged.requestedMask = word(p);
        if (available() && path != Legacy && path != Native) {
            if ((p[0] & 2) || (p[1] & 4)) p[1] |= 0x10;
            if (p[0] & 1u) p[1] |= 2u;
        }
        staged.extendedMask = (p[1] & 0x10u) != 0;
    }
    void acceptMask(const Operation &job) {
        eventMask = job.requestedMask;
        maskSet = true;
        reports = (eventMask & 2u) != 0;
        directed = (eventMask & 0x400u) != 0;
        enhanced = (eventMask & 0x200u) != 0;
        extendedMask = job.extendedMask;
    }
    static void header(uint8_t *frame, uint16_t op, uint8_t n) {
        frame[0] = 1; put16(frame+1, op); frame[3] = n;
    }
    static bool params(const uint8_t *p, uint8_t *q) {
        // Legacy PDUs preserve the original channel map, policy and intervals.
        const uint8_t props[] = {0x13,0x1d,0x12,0x10,0x15};
        if (p[4] >= sizeof(props)) return false;
        q[0] = 0; q[1] = props[p[4]]; q[2] = 0;
        q[3] = p[0]; q[4] = p[1]; q[5] = 0;
        q[6] = p[2]; q[7] = p[3]; q[8] = 0;
        q[9] = p[13]; q[10] = p[5]; q[11] = p[6];
        for (unsigned i = 0; i < 6; ++i) q[12+i] = p[7+i];
        q[18] = p[14]; q[19] = 0x7f; q[20] = 1; q[21] = 0; q[22] = 1;
        q[23] = 0; q[24] = 0;
        return true;
    }

    // Sender provides a complete H4 command and at least 40 bytes of space.
    // Blocked means keep the original host frame and retry after its predecessor.
    enum Action { Forward, Blocked, Invalid, Disallowed, CachedPower };
    Action prepare(uint8_t *f, size_t &len) {
        const uint16_t op = word(f+1);
        const uint8_t n = f[3];
        if (op == 0x0c03) { staged = {}; return Forward; }
        if (pending.wire && !retired) return Blocked;
        staged = {};
        if (retired && (op == 0x2001 || op == 0x2005 || legacyCommand(op) ||
                        op == pending.wire)) return Disallowed;
        if (op == 0x2001 && n == 8) { stageMask(f+4); return Forward; }
        if (op == 0x2005 && n == 6) {
            staged.wire = staged.host = op;
            for (unsigned i=0; i<6; ++i) staged.random[i] = f[4+i];
            return Forward;
        }
        if (nativeScan(op) && path == Unselected) { path = Native; dirty = true; }
        if (!legacyCommand(op)) return Forward;
        if (path == Unselected) {
            // An early mask set without feature information may have enabled
            // legacy reports only. Do not switch to an invisible scan path.
            const bool canReport = !maskSet || !(reports || directed) || extendedMask;
            path = available() && canReport ? Converted : Legacy;
            dirty = true;
        }
        if (path != Converted) return Forward;
        const uint8_t sizes[] = {15,0,32,32,1,7,2,25};
        if (n != sizes[op-0x2006] || len != size_t(n)+4) return Invalid;
        const uint8_t *p = f+4;
        uint8_t q[35] = {};
        uint16_t wire = 0;
        uint8_t count = 0;
        bool before = false;
        const bool ensure = !setValid && (op == 0x2008 || op == 0x2009 || (op == 0x200a && p[0] == 1));
        if (op == 0x2006 || op == 0x2007 || ensure) {
            if (op == 0x2007 && powerValid) return CachedPower;
            const uint8_t defaults[15] = {0,8,0,8,0,0,0,0,0,0,0,0,0,7,0};
            if (!params(op == 0x2006 ? p : defaults, q)) return Invalid;
            wire = 0x2036; count = 25; before = ensure;
            staged.own = q[10];
            staged.highDuty = q[1] == 0x1d;
        } else if (op == 0x2008 || op == 0x2009) {
            if (p[0] > 31) return Invalid;
            wire = op == 0x2008 ? 0x2037 : 0x2038;
            q[1] = 3; // Complete data, no changes to AD contents
            q[3] = p[0]; count = uint8_t(4+p[0]);
            for (unsigned i=0; i<p[0]; ++i) q[4+i] = p[1+i];
        } else if (op == 0x200a) {
            if (p[0] > 1) return Invalid;
            if (p[0] && (setOwn & 1) && !ready) {
                if (!randomValid) return Invalid;
                wire = 0x2035; count = 7; before = true;
                for (unsigned i=0; i<6; ++i) q[1+i] = random[i];
            } else {
                wire = 0x2039;
                q[0] = p[0]; q[1] = setValid ? 1 : 0; count = setValid ? 6 : 2;
                // High-duty directed legacy advertising lasts at most 1.28 s.
                if (p[0] && highDuty) q[3] = 128;
            }
        } else if (op == 0x200b) {
            wire = 0x2041; count = 8;
            q[0] = p[5]; q[1] = p[6]; q[2] = 1; // LE 1M, including AUX_ADV_IND
            for (unsigned i=0; i<5; ++i) q[3+i] = p[i];
            staged.policy = p[6];
        } else if (op == 0x200c) {
            wire = 0x2042; count = 6;
            q[0] = staged.enable = p[0]; q[1] = p[1];
        } else if (op == 0x200d) {
            wire = 0x2043; count = 26;
            q[0] = p[4]; q[1] = p[12]; q[2] = p[5];
            for (unsigned i=0; i<6; ++i) q[3+i] = p[6+i];
            q[9] = 1;
            for (unsigned i=0; i<4; ++i) q[10+i] = p[i];
            for (unsigned i=0; i<12; ++i) q[14+i] = p[13+i];
        } else return Invalid;
        if (before) for (size_t i=0; i<len; ++i) resume[i] = f[i];
        staged.host = op; staged.wire = wire; staged.before = before;
        header(f, wire, count);
        for (unsigned i=0; i<count; ++i) f[4+i] = q[i];
        len = 4u+count;
        return Forward;
    }

    void submitted(bool written) {
        if (!staged.wire) return;
        if (written) {
            pending = staged;
            if (pending.wire == 0x2043) ++createRequests;
        } else {
            ++errors; lastError = (uint32_t(staged.wire) << 8) | 0xffu;
        }
        staged = {}; dirty = true;
    }

    // A completed internal setup step consumes its own reply and schedules
    // the original host command. Never report a successful HCI request
    // without a controller completion. CC and CS have different layouts.
    size_t reply(uint8_t *ev, size_t len) {
        if (len < 6 || (ev[1] != 0x0e && ev[1] != 0x0f)) return len;
        const bool cs = ev[1] == 0x0f;
        if (cs && len < 7) return len;
        const uint16_t op = word(ev+(cs ? 5 : 4));
        const uint8_t credit = ev[cs ? 4 : 3];
        if (waitCredit && credit) {
            waitCredit = false;
            // Reserve one credit for the second half of the same transaction.
            // Opcode 0 carries only a credit update, with no status byte.
            if (!op && credit == 1) return 0;
            ev[cs ? 4 : 3] = uint8_t(credit - 1);
        }
        if (len < 7) return len;
        uint8_t &status = ev[cs ? 3 : 6];
        if (!cs && !status) {
            if (op == 0x0c03) resetController();
            if (op == 0x2003 && len == 15) { feature = (ev[8] & 0x10) != 0; dirty = true; }
            if (op == 0x1002 && len == 71) { commands = supports(ev+7,64); dirty = true; }
        }
        if (!pending.wire || op != pending.wire) return len;
        if (cs != (op == 0x2043) && !status) return len;
        const Operation job = pending;
        const bool late = retired;
        pending = {}; retired = false; dirty = true;
        if (op == 0x2036 && !status && len != 8) status = 0x1f;
        if (status) {
            ++errors; lastError = (uint32_t(op) << 8) | status;
        } else {
            switch (op) {
            case 0x2001: acceptMask(job); break;
            case 0x2005:
                for (unsigned i=0; i<6; ++i) random[i] = job.random[i];
                randomValid = true;
                break;
            case 0x2036:
                setValid = true; setOwn = job.own; highDuty = job.highDuty;
                powerValid = true; power = ev[7];
                break;
            case 0x2041: scanPolicy = job.policy; break;
            case 0x2042: if (job.enable) ++scanStarts; break;
            default: break;
            }
            if (job.before && !late) { ready = true; waitCredit = credit == 0; return 0; }
        }
        if (late) return 0;
        if (job.host == op) return len;
        if (job.host == 0x200d) {
            const uint8_t result = status;
            ev[1] = 0x0f; ev[2] = 4; ev[3] = result; ev[4] = credit;
            put16(ev+5,job.host); return 7;
        }
        const uint8_t result = status;
        ev[1] = 0x0e; ev[3] = credit; put16(ev+4,job.host); ev[6] = result;
        if (job.host == 0x2007 && !result) { ev[2] = 5; return 8; }
        ev[2] = 4;
        return 7;
    }

    size_t event(uint8_t *ev, size_t len) {
        if (len < 3 || len > 258 || ev[0] != 4 || len != size_t(ev[2])+3) {
            ++rejected; dirty = true; return 0;
        }
        if (ev[1] == 0x0e || ev[1] == 0x0f) return reply(ev,len);
        if (ev[1] != 0x3e) return len;
        if (((len == 22 && ev[3] == 1) || (len == 34 && ev[3] == 0x0a) ||
             (len == 37 && ev[3] == 0x29)) && ev[4] == 0 && ev[7] == 0) {
            const int match = comparePublic(ev[8],ev+9);
            if (match == 1) { ++dockLinks; dirty = true; }
            if (match == 2) { ++tipLinks; dirty = true; }
        }
        if (path != Converted) return len;
        if (len < 4) { ++rejected; dirty = true; return 0; }
        if (ev[3] == 0x0d) return advertising(ev,len);
        if (ev[3] == 0x0a && !enhanced && maskSet && (eventMask & 1u)) {
            // Enhanced completion: drop local and peer RPA slots, leave
            // success/failure, handle, role, identity and timing intact.
            if (len != 34) { ++rejected; dirty = true; return 0; }
            ev[2] = 19; ev[3] = 1;
            if (ev[8] == 2 || ev[8] == 3) ev[8] -= 2;
            for (unsigned i=0; i<7; ++i) ev[15+i] = ev[27+i];
            return 22;
        }
        return len;
    }
};
