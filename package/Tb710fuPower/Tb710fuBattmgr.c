/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Tb710fuBattmgr.h"
#include "../Tb710fuUsbCdc/CdcUsbPower.h"

/* Battery properties as this board's firmware numbers them: qti_battery_charger.ko's .BTF enums.
 * status 0, health 1, present 2, charge type 3, capacity 4 (hundredths of a percent), SOH 5, OCV 6, voltage now 7
 * (uV), voltage max 8, current now 9 (uA, discharge positive), charge control limit 10 (uA), its max 11,
 * temperature 12 (hundredths of a degree), technology 13, charge counter 14 (uAh), cycle count 15, full design 16
 * (uAh), full 17 (uAh), model 18 (a string), time to full 19 (s), time to empty 20 (s).
 * USB: online 0, voltage now 1 (uV), voltage max 2, current now 3 (uA), current max 4, input current limit 5,
 * type 6, adapter type 7, real type 11.
 * The unverified vendor-specific slots remain empty. See the header for the module evidence. */
_Static_assert(BmFields <= 32, "battery validity bitmap is 32 bits");
static const struct {uint8_t opcode, property, slow;} kFields[BmFields] = {
    [BmStatus] = {TB710FU_BATTMGR_OP_BATTERY_GET, 0, 0},
    [BmPresent] = {TB710FU_BATTMGR_OP_BATTERY_GET, 2, 0},
    [BmCapacity] = {TB710FU_BATTMGR_OP_BATTERY_GET, 4, 0},
    [BmVoltage] = {TB710FU_BATTMGR_OP_BATTERY_GET, 7, 0},
    [BmCurrent] = {TB710FU_BATTMGR_OP_BATTERY_GET, 9, 0},
    [BmTemperature] = {TB710FU_BATTMGR_OP_BATTERY_GET, 12, 0},
    [BmCharge] = {TB710FU_BATTMGR_OP_BATTERY_GET, 14, 0},
    [BmUsbOnline] = {TB710FU_BATTMGR_OP_USB_GET, 0, 0},
    [BmUsbType] = {TB710FU_BATTMGR_OP_USB_GET, 6, 0},
    [BmUsbVoltage] = {TB710FU_BATTMGR_OP_USB_GET, 1, 0},
    [BmUsbCurrent] = {TB710FU_BATTMGR_OP_USB_GET, 3, 0},
    [BmTimeToEmpty] = {TB710FU_BATTMGR_OP_BATTERY_GET, 20, 0},
    [BmTimeToFull] = {TB710FU_BATTMGR_OP_BATTERY_GET, 19, 0},
    [BmFull] = {TB710FU_BATTMGR_OP_BATTERY_GET, 17, 1},
    [BmDesign] = {TB710FU_BATTMGR_OP_BATTERY_GET, 16, 1},
    [BmCycles] = {TB710FU_BATTMGR_OP_BATTERY_GET, 15, 1},
    [BmUsbAdapter] = {TB710FU_BATTMGR_OP_USB_GET, 7, 0},
    [BmUsbLimit] = {TB710FU_BATTMGR_OP_USB_GET, 5, 0},
    [BmUsbMax] = {TB710FU_BATTMGR_OP_USB_GET, 4, 0},
    [BmChargeType] = {TB710FU_BATTMGR_OP_BATTERY_GET, 3, 0},
    [BmCtrlLimit] = {TB710FU_BATTMGR_OP_BATTERY_GET, 10, 0},
    [BmCtrlMax] = {TB710FU_BATTMGR_OP_BATTERY_GET, 11, 1},
    [BmRealType] = {TB710FU_BATTMGR_OP_USB_GET, 11, 0},
    [BmUsbVoltageMax] = {TB710FU_BATTMGR_OP_USB_GET, 2, 0},
};
#define NO_CYCLE 0xff

static void put32(uint8_t *p, uint32_t v) {p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);}
static uint32_t le32(const uint8_t *p) {return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;}
static void header(uint8_t *out, uint32_t opcode)
{
    put32(out, TB710FU_BATTMGR_OWNER);
    put32(out + 4, TB710FU_BATTMGR_TYPE_REQUEST);
    put32(out + 8, opcode);
}

void tb710fu_battmgr_init(Tb710fuBattmgr *b)
{
    for (unsigned i = 0; i < sizeof *b; ++i) ((uint8_t *)b)[i] = 0;
    b->cursor = NO_CYCLE;
    b->last_timeout = -1;
    b->limit_port = -1;
}

void tb710fu_battmgr_reset(Tb710fuBattmgr *b)
{
    const uint32_t sdp = b->sdp_limit_ua, limit = b->charge_limit;
    const int32_t max = b->charge_max_ua;
    const uint8_t hold = b->charge_hold, dirty = b->charge_dirty;
    tb710fu_battmgr_init(b);
    b->sdp_limit_ua = sdp;
    b->charge_limit = limit;
    b->charge_max_ua = max;
    b->charge_hold = hold;    /* the band between resuming and the limit remembers which way it was going */
    b->charge_dirty = dirty;  /* what the firmware kept is unknown: write the wanted state again */
}

int tb710fu_battmgr_set_charge_limit(Tb710fuBattmgr *b, uint32_t percent)
{
    if (percent && (percent < TB710FU_CHARGE_LIMIT_MIN || percent > TB710FU_CHARGE_LIMIT_MAX)) return -1;
    b->charge_limit = percent;
    b->charge_hold = 0;  /* decided afresh */
    b->charge_tries = 0;
    return 0;
}

static uint32_t charge_request(const Tb710fuBattmgr *b, uint8_t what, uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES]);

uint32_t tb710fu_battmgr_release_request(Tb710fuBattmgr *b, uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES])
{
    if (!b->charge_dirty || b->charge_max_ua < TB710FU_CHARGE_MIN_UA) return 0;
    b->charge_limit = 0;
    b->charge_hold = b->charge_due = 0;
    return charge_request(b, BmChargeRestore, out);
}

void tb710fu_battmgr_usb_session(Tb710fuBattmgr *b, uint32_t session)
{
    if (b->usb_session == session) return;
    b->usb_session = session;
    b->sample_session = 0;
    b->limit_due = 0;
    b->limit_tries = 0;
}

uint32_t tb710fu_battmgr_enable_request(Tb710fuBattmgr *b, uint8_t out[TB710FU_BATTMGR_ENABLE_BYTES])
{
    if (b->enabled || b->notifications || b->notify_attempts >= 2 ||
        (b->notify_attempts && !b->notify_send_result)) return 0;
    /* TB710FU 470 qti_battery_charger.ko: battery_chg_notify_enable and
     * battery_chg_subsys_up_work use the notify header, with all four
     * payload words zero. Ordinary property requests remain type 1. */
    put32(out, TB710FU_BATTMGR_OWNER);
    put32(out + 4, TB710FU_BATTMGR_TYPE_NOTIFY);
    put32(out + 8, TB710FU_BATTMGR_OP_REQUEST_NOTIFICATION);
    for (unsigned i = 12; i < TB710FU_BATTMGR_ENABLE_BYTES; i += 4) put32(out + i, 0);
    b->notify_attempts++;
    b->notify_send_result = 0;
    return TB710FU_BATTMGR_ENABLE_BYTES;
}

static void skip_to_wanted(Tb710fuBattmgr *b)
{
    while (b->cursor < BmFields) {
        const unsigned f = b->cursor;
        /* Never reuse a previous supply's capability or wait on optional
         * charger queries while on battery or after an online read error. */
        if ((b->usb_changed && kFields[f].opcode == TB710FU_BATTMGR_OP_USB_GET) ||
            ((f == BmRealType || f == BmUsbVoltageMax) &&
             (!(b->valid & (1u << BmUsbOnline)) || b->value[BmUsbOnline] <= 0))) {
            b->valid &= ~(1u << f);
        } else if (kFields[f].opcode && (!kFields[f].slow || b->slow_due)) {
            break;
        }
        b->cursor++;
    }
}

static void advance(Tb710fuBattmgr *b)
{
    b->in_flight = 0;
    b->cursor++;
    skip_to_wanted(b);
}

void tb710fu_battmgr_refresh(Tb710fuBattmgr *b, int slow)
{
    /* A queued computer-port limit belongs only to the completed sample.
     * A new connector indication can arrive before the request is sent. */
    b->limit_due = 0;
    if (b->cursor != NO_CYCLE) {
        if (slow || !b->refresh_wanted) b->refresh_wanted = 1 + (slow != 0);
        return;
    }
    /* powerd needs all three pack readings. A successful full-charge read
     * alone must not postpone a missing cycle count or design capacity. */
    const uint32_t pack_fields = (1u << BmFull) | (1u << BmDesign) | (1u << BmCycles);
    b->slow_due = slow || (b->valid & pack_fields) != pack_fields ||
                  (b->charge_limit && !(b->valid & (1u << BmCtrlMax))) ||
                  b->value[BmFull] <= 0 || b->value[BmDesign] <= 0 || b->value[BmCycles] < 0 ||
                  b->value[BmFull] == INT32_MAX || b->value[BmDesign] == INT32_MAX ||
                  b->value[BmCycles] == INT32_MAX;
    b->cursor = 0;
    b->in_flight = 0;
    skip_to_wanted(b);
}

static uint32_t charge_request(const Tb710fuBattmgr *b, uint8_t what, uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES])
{
    header(out, TB710FU_BATTMGR_OP_BATTERY_SET);
    put32(out + 12, 0);
    put32(out + 16, 10);  /* charge control limit */
    put32(out + 20, what == BmChargeHold ? 0u : (uint32_t)b->charge_max_ua);
    return TB710FU_BATTMGR_REQUEST_BYTES;
}

static void discard_usb(Tb710fuBattmgr *b)
{
    for (unsigned i = 0; i < BmFields; ++i)
        if (kFields[i].opcode == TB710FU_BATTMGR_OP_USB_GET) b->valid &= ~(1u << i);
    /* Ordinary USB notifications also cover renegotiation on the same
     * cable. Only an explicit role change retires the powerd fallback. */
    if (b->usb_detached || b->usb_source) b->charge_known &= ~(1u << BmUsbOnline);
}

void tb710fu_battmgr_usb_changed(Tb710fuBattmgr *b)
{
    /* Drop even the previous complete sample before a new cycle starts. */
    discard_usb(b);
    if (b->cursor >= BmUsbOnline && b->cursor < BmFields) b->usb_changed = 1;
    tb710fu_battmgr_refresh(b, 0);
}

uint32_t tb710fu_battmgr_next(Tb710fuBattmgr *b, uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES])
{
    if (b->in_flight || b->limit_in_flight || b->charge_in_flight) return 0;
    if (b->limit_due) {
        header(out, TB710FU_BATTMGR_OP_USB_SET);
        put32(out + 12, 0);
        put32(out + 16, 5);  /* input current limit */
        put32(out + 20, b->limit_due);
        b->limit_in_flight = b->limit_due;
        b->limit_due = 0;
        b->limit_tries++;
        return TB710FU_BATTMGR_REQUEST_BYTES;
    }
    if (b->charge_due) {
        b->charge_in_flight = b->charge_due;
        b->charge_due = 0;
        b->charge_applied = BmChargeUnset;
        if (b->charge_in_flight == BmChargeHold) {b->charge_dirty = 1; b->charge_tries++;}  /* answered or not */
        return charge_request(b, b->charge_in_flight, out);
    }
    if (b->cursor == NO_CYCLE || b->cursor >= BmFields) return 0;
    if (b->cursor == BmUsbOnline) b->sample_session = b->usb_session;
    header(out, kFields[b->cursor].opcode);
    put32(out + 12, 0);
    put32(out + 16, kFields[b->cursor].property);
    put32(out + 20, 0);
    b->in_flight = 1;
    return TB710FU_BATTMGR_REQUEST_BYTES;
}

/* Leave USB input current limits completely under ADSP firmware control by
 * default (matching pre-PR#57 behavior). Explicit usb-sdp-ma retains manual
 * override for SDP (port=1) and CDP (port=3). */
static uint32_t wanted_limit(const Tb710fuBattmgr *b, int port)
{
    if (!b->sdp_limit_ua) return 0u;
    if (port == 1) return b->sdp_limit_ua;
    if (port == 3) return 1500000u;
    return 0u;
}

/* After a cycle: a set is due when the port wants a higher limit than the firmware reports, at most three tries
 * per port type. */
static void check_limit(Tb710fuBattmgr *b)
{
    if (!b->sdp_limit_ua || b->refresh_wanted ||
        b->usb_changed || b->usb_source || b->usb_detached) return;
    const int port = (b->valid & (1u << BmUsbOnline)) && b->value[BmUsbOnline] > 0 &&
        b->value[BmUsbOnline] != INT32_MAX && (b->valid & (1u << BmUsbAdapter)) ? b->value[BmUsbAdapter] : 0;
    if (port != b->limit_port) {b->limit_port = port; b->limit_tries = 0;}
    const uint32_t want = wanted_limit(b, port);
    if (!want || b->limit_tries >= 3) return;
    /* An ambiguous port during renegotiation, a suspended input or a failed
     * limit read must leave even the opt-in computer-port override inactive. */
    if (!(b->valid & (1u << BmRealType)) || b->value[BmRealType] != port ||
        !(b->valid & (1u << BmUsbLimit)) || b->value[BmUsbLimit] <= 0 ||
        b->value[BmUsbLimit] >= (int32_t)want - 100000) return;
    b->limit_due = want;
}

/* After a cycle: hold the battery at the limit, let it charge again below the band, without a charger or without a
 * limit. A few cycles without the readings change nothing (single answers do go missing); then the hold ends, so a
 * driver that cannot see the battery never keeps it from charging. */
static void check_charge(Tb710fuBattmgr *b)
{
    if (!b->charge_limit && !b->charge_dirty) return;  /* never asked for: never write */
    const uint32_t need = 1u << BmUsbOnline | 1u << BmCapacity;
    if ((b->valid >> BmCtrlMax) & 1 && b->value[BmCtrlMax] >= TB710FU_CHARGE_MIN_UA) b->charge_max_ua = b->value[BmCtrlMax];
    if (!b->charge_limit) {
        b->charge_hold = 0;
    } else if ((b->valid & need) != need) {
        if (b->charge_blind < 3) {b->charge_blind++; return;}
        b->charge_hold = 0;
    } else {
        const int32_t capacity = b->value[BmCapacity];
        b->charge_blind = 0;
        if (!b->value[BmUsbOnline]) {b->charge_hold = 0; b->charge_tries = 0;}
        else if (capacity >= (int32_t)(b->charge_limit * 100u)) b->charge_hold = 1;
        else if (capacity <= (int32_t)((b->charge_limit - TB710FU_CHARGE_RESUME_BELOW) * 100u)) b->charge_hold = 0;
    }
    if (b->charge_max_ua < TB710FU_CHARGE_MIN_UA) return;  /* no value to go back to: do not start */
    const int reading = (b->valid >> BmCtrlLimit) & 1 ? b->value[BmCtrlLimit] : -1;
    if (b->charge_hold) {
        /* A reading above zero after an accepted hold: the firmware took its own value back (or does not report
         * ours); at most three writes per plug either way. */
        if ((b->charge_applied != BmChargeHold || reading > 0) && b->charge_tries < 3) b->charge_due = BmChargeHold;
    } else if (b->charge_dirty) {
        b->charge_due = BmChargeRestore;  /* every cycle until the firmware accepts it */
    }
}

/* Ends the cycle when the cursor ran past the last field; starts the remembered one. Returns 1 when a cycle ended. */
static int finish(Tb710fuBattmgr *b)
{
    if (b->cursor == NO_CYCLE || b->cursor < BmFields) return 0;
    b->cursor = NO_CYCLE;
    b->cycles_done++;
    if (b->usb_changed) {
        discard_usb(b);
        b->usb_changed = 0;
    }
    check_limit(b);
    check_charge(b);
    if (b->refresh_wanted) {
        const int slow = b->refresh_wanted == 2;
        b->refresh_wanted = 0;
        tb710fu_battmgr_refresh(b, slow);
    }
    return 1;
}

void tb710fu_battmgr_timeout(Tb710fuBattmgr *b)
{
    if (b->limit_in_flight) {b->limit_in_flight = 0; b->limit_result = -60; b->timeouts++; return;}
    if (b->charge_in_flight) {b->charge_in_flight = 0; b->charge_result = -60; b->timeouts++; return;}  /* the next cycle tries again */
    if (b->cursor == NO_CYCLE || !b->in_flight) return;
    b->timeouts++;
    b->last_timeout = b->cursor;
    b->valid &= ~(1u << b->cursor);
    advance(b);
    finish(b);
}

/* Unsigned hundredths of a percent. Never clamp error sentinels to empty or full. */
static int valid_capacity(uint32_t value) {return value <= 10000u;}

int tb710fu_battmgr_receive(Tb710fuBattmgr *b, const uint8_t *data, uint32_t length)
{
    if (length < 12 || le32(data) != TB710FU_BATTMGR_OWNER) {b->ignored++; return BmIgnored;}
    const uint32_t type = le32(data + 4), opcode = le32(data + 8);
    if (type != TB710FU_BATTMGR_TYPE_REQUEST && type != TB710FU_BATTMGR_TYPE_NOTIFY) {
        b->ignored++;
        return BmIgnored;
    }
    if (opcode == TB710FU_BATTMGR_OP_REQUEST_NOTIFICATION) {
        /* The OEM completion dispatch uses opcode 4 for this frame. A
         * reply and a delivered event are separate pieces of evidence.
         * Neither may complete a concurrent GET or consume its timer. */
        if (!b->notify_attempts || b->notify_send_result || b->enabled || (length & 3u)) {
            b->ignored++;
            return BmIgnored;
        }
        b->enabled = 1;
        b->notify_reply_type = (uint8_t)type;
        return BmEnabled;
    }
    if (opcode == TB710FU_BATTMGR_OP_NOTIFICATION) {
        if (length < 16 || (length & 3u)) {b->ignored++; return BmIgnored;}
        b->notifications++;
        /* The payload is one word; its low byte names what changed (0x30/0x32/0x34 a property family, 0x80 battery
         * status, 0x81 battery information, 0x83 charging state -- qcom_battmgr.c in mainline Linux). Only 0x81
         * moves the slow set (model, design/full capacity, cycle count), so only that notification forces the slow
         * fields into the next cycle instead of waiting for the ten-cycle pass. Everything else is a status
         * change and a normal cycle is enough. */
        const uint32_t what = le32(data + 12) & 0xffu;
        b->notify_last_code = (uint8_t)what;
        if (what == TB710FU_BATTMGR_OP_USB_GET) {
            b->usb_events++;
            tb710fu_battmgr_usb_changed(b);
        } else tb710fu_battmgr_refresh(b, what == 0x81u);
        return BmNotified;
    }
    if (type != TB710FU_BATTMGR_TYPE_REQUEST) {b->ignored++; return BmIgnored;}
    if (opcode == TB710FU_BATTMGR_OP_USB_SET) {
        if (!b->limit_in_flight || length < 24 || le32(data + 12) != 5) {b->ignored++; return BmIgnored;}
        b->limit_result = (int32_t)le32(data + 20);
        if (!b->limit_result) b->limit_sets++;
        b->limit_in_flight = 0;
        tb710fu_battmgr_refresh(b, 0);  /* read the limit back */
        return BmAnswer;
    }
    if (opcode == TB710FU_BATTMGR_OP_BATTERY_SET) {
        if (!b->charge_in_flight || length < 24 || le32(data + 12) != 10) {b->ignored++; return BmIgnored;}
        const uint8_t what = b->charge_in_flight;
        b->charge_in_flight = 0;
        b->charge_result = (int32_t)le32(data + 20);
        if (b->charge_result) return BmAnswer;  /* refused: the next regular cycle tries again, not this one's end */
        b->charge_applied = what;
        b->charge_sets++;
        if (what == BmChargeRestore) {b->charge_dirty = 0; b->charge_tries = 0;}
        tb710fu_battmgr_refresh(b, 0);  /* read the battery's state back */
        return BmAnswer;
    }
    if (b->cursor == NO_CYCLE || b->cursor >= BmFields || !b->in_flight || length < 24) {b->ignored++; return BmIgnored;}
    const uint32_t property = le32(data + 12), value = le32(data + 16), result = le32(data + 20);
    if (opcode != kFields[b->cursor].opcode || property != kFields[b->cursor].property) {b->ignored++; return BmIgnored;}
    b->responses++;
    if (result || (b->cursor == BmUsbOnline && value >= INT32_MAX) ||
        (b->cursor == BmCapacity && !valid_capacity(value))) {
        b->errors++;
        b->valid &= ~(1u << b->cursor);
    } else if (b->cursor == BmUsbOnline && b->usb_changed) {
        /* Completed after the connector indication. Keep neither the
         * reading nor a new fallback from the invalidated request. */
        b->valid &= ~(1u << BmUsbOnline);
    } else {
        b->value[b->cursor] = (int32_t)value;
        b->valid |= 1u << b->cursor;
        if (b->cursor == BmStatus ||
            (b->cursor == BmUsbOnline && !b->usb_source && !b->usb_detached))
            b->charge_known |= 1u << b->cursor;
    }
    advance(b);
    return finish(b) ? BmCycleDone : BmAnswer;
}

void tb710fu_battmgr_snapshot(const Tb710fuBattmgr *b, Tb710fuBatterySnapshot *s)
{
#define HAS(f) (((b->valid | b->charge_known) >> (f)) & 1u)
#define V(f) (b->value[(f)])
    const int status = HAS(BmStatus) ? V(BmStatus) : 0;  /* POWER_SUPPLY_STATUS: 1 charging, 2 discharging, 3 not charging, 4 full */
    s->charge_known = HAS(BmCapacity) && valid_capacity((uint32_t)V(BmCapacity));
    s->percent = s->charge_known ? (V(BmCapacity) + 50) / 100 : 0;
    s->present = HAS(BmPresent) ? V(BmPresent) != 0 : s->charge_known;
    /* A fresh charger GET may precede UCSI on reattachment. A retained
     * reading must never override a confirmed disconnect. */
    const int offline = b->usb_source ||
        (b->usb_detached && (b->usb_changed || !(b->valid & (1u << BmUsbOnline))));
    const int online_valid = HAS(BmUsbOnline) && V(BmUsbOnline) >= 0 && V(BmUsbOnline) != INT32_MAX;
    s->external_known = offline || online_valid;
    s->status_known = HAS(BmStatus);
    s->external = !offline && online_valid && V(BmUsbOnline) > 0;
    s->input_suspended = -1;
    const int current_valid = HAS(BmCurrent) && V(BmCurrent) != INT32_MIN && V(BmCurrent) != INT32_MAX;
    s->charge_held = s->external && b->charge_hold && b->charge_applied == BmChargeHold;
    s->charging = s->external && status == 1 && (!current_valid || V(BmCurrent) <= 0);
    if (s->charge_held && current_valid && V(BmCurrent) > -100000) s->charging = 0;  /* under 100 mA: held, whatever the status says */
    /* A rounded 99.50% can still be taking charge. */
    s->fully_charged = s->external && status == 4 && !s->charge_held;
    s->critical = s->charge_known && s->present && s->external_known && !s->external && s->percent <= 2;
    s->voltage_mv = HAS(BmVoltage) && V(BmVoltage) > 0 &&
        V(BmVoltage) != INT32_MAX ? V(BmVoltage) / 1000 : 0;
    s->current_ma = current_valid ? -(V(BmCurrent) / 1000) : 0;
    /* -40 to 90 C; the firmware answers a fixed out-of-range value when it has no reading */
    s->temperature_valid = HAS(BmTemperature) && V(BmTemperature) >= -4000 && V(BmTemperature) <= 9000;
    s->temperature = s->temperature_valid ? V(BmTemperature) : 0;
    s->raw_mah = HAS(BmCharge) && V(BmCharge) >= 0 && V(BmCharge) != INT32_MAX ? V(BmCharge) / 1000 : -1;
    s->full_mah = HAS(BmFull) && V(BmFull) > 0 && V(BmFull) != INT32_MAX ? V(BmFull) / 1000 : 0;
    s->design_mah = HAS(BmDesign) && V(BmDesign) > 0 && V(BmDesign) != INT32_MAX ? V(BmDesign) / 1000 : 0;
    s->cycles = HAS(BmCycles) ? V(BmCycles) : 0;
    s->cycles_valid = HAS(BmCycles) && s->cycles >= 0 && s->cycles != INT32_MAX;
    s->ctrl_limit_ua = HAS(BmCtrlLimit) && V(BmCtrlLimit) > 0 && V(BmCtrlLimit) != INT32_MAX ?
        V(BmCtrlLimit) : 0;
    /* The gauge reports times in seconds, and a negative or huge value when it has none. */
    s->time_to_empty_min = HAS(BmTimeToEmpty) && V(BmTimeToEmpty) > 0 && V(BmTimeToEmpty) < 100 * 3600 ? V(BmTimeToEmpty) / 60 : -1;
    s->time_to_full_min = HAS(BmTimeToFull) && V(BmTimeToFull) > 0 && V(BmTimeToFull) < 100 * 3600 ? V(BmTimeToFull) / 60 : -1;
    /* An idle adapter does not turn a time-to-empty estimate into a
     * charge time. A low-power port can still mean net discharge. */
    if (s->charging) s->remaining_min = s->time_to_full_min;
    else if (s->fully_charged) s->remaining_min = 0;
    else if ((s->external_known && !s->external) || s->current_ma < 0 || (!current_valid && status == 2))
        s->remaining_min = s->time_to_empty_min;
    else s->remaining_min = -1;
    /* Retained online state suppresses transient disconnects. It does not
     * identify the live supply after a dock/charger handover. */
    const int online_known = online_valid && !b->usb_changed && (b->valid & (1u << BmUsbOnline)) &&
        !(b->usb_detached && V(BmUsbOnline) > 0);
    const int fresh_usb = !b->usb_source && online_known && V(BmUsbOnline) > 0;
    /* The battery's charging phase can change under the same adapter.
     * Expose the existing BATTERY_GET/3 sample without inferring protocol,
     * input power or vendor authentication from it. */
    s->charge_type = fresh_usb && HAS(BmChargeType) && V(BmChargeType) >= 0 &&
        V(BmChargeType) != INT32_MAX ? V(BmChargeType) : -1;
    s->usb_limit_ua = fresh_usb && HAS(BmUsbLimit) && V(BmUsbLimit) >= 0 &&
                     V(BmUsbLimit) != INT32_MAX ? V(BmUsbLimit) : -1;
    s->usb_max_ua = fresh_usb && HAS(BmUsbMax) && V(BmUsbMax) >= 0 &&
                     V(BmUsbMax) != INT32_MAX ? V(BmUsbMax) : -1;
    s->usb_max_uv = fresh_usb && HAS(BmUsbVoltageMax) && V(BmUsbVoltageMax) > 0 &&
                     V(BmUsbVoltageMax) != INT32_MAX ? V(BmUsbVoltageMax) : -1;
    s->usb_real_type = fresh_usb && HAS(BmRealType) && V(BmRealType) > 0 &&
                     V(BmRealType) != INT32_MAX ? V(BmRealType) : 0;
    s->source_watts = -1;
    s->pd_verified = -1;
    if (fresh_usb) {
        /* USB class (6) and adapter protocol (7) use different enums. */
        s->adapter_type = HAS(BmUsbAdapter) && V(BmUsbAdapter) > 0 &&
                     V(BmUsbAdapter) != INT32_MAX ? V(BmUsbAdapter) : 0;
        s->adapter_mv = HAS(BmUsbVoltage) && V(BmUsbVoltage) > 0 &&
            V(BmUsbVoltage) != INT32_MAX ? V(BmUsbVoltage) / 1000 : 0;
        /* CURRENT_NOW is not a signed battery current. Never turn an
         * error value or a possible reverse flow into positive input. */
        s->adapter_ma = HAS(BmUsbCurrent) && V(BmUsbCurrent) > 0 &&
            V(BmUsbCurrent) != INT32_MAX ? V(BmUsbCurrent) / 1000 : 0;
    } else {
        s->adapter_type = 0;
        s->adapter_mv = s->adapter_ma = 0;
    }
    s->battery_power_valid = HAS(BmPresent) && s->present && s->voltage_mv > 0 && current_valid;
    /* Observed on PD: 8.56 V, USB_CURRENT_NOW=0, battery +4823 mA.
     * CURRENT_MAX and INPUT_CURRENT_LIMIT cannot replace a missing measurement. */
    s->usb_input_status = b->usb_source ? BmInputSource :
        !online_known ? BmInputUnknown : !fresh_usb ? BmInputOffline :
        !s->adapter_mv ? BmInputNoVoltage :
        HAS(BmUsbCurrent) && V(BmUsbCurrent) == 0 ? BmInputZeroCurrent :
        !s->adapter_ma ? BmInputNoCurrent : BmInputMeasured;
    s->usb_power_valid = s->usb_input_status == BmInputMeasured;
#undef HAS
#undef V
}
