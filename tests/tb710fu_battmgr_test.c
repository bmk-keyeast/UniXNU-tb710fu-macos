/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host test for the TB710FU battery manager codec: a fake DSP answers the requests the codec makes, the codec's
 * snapshot is compared with the values that were answered. No hardware, no IOKit. Build and run:
 *   python3 scripts/check-tb710fu-power-host.py
 */
#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../package/Tb710fuPower/Tb710fuBattmgr.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

typedef struct {
    uint32_t opcode, property, value, result;
} Answer;

static const Answer kAnswers[] = {
    {TB710FU_BATTMGR_OP_BATTERY_GET, 0, 1, 0},          /* status: charging */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 2, 1, 0},          /* present */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 4, 7240, 0},       /* capacity 72.40 % */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 7, 4265000, 0},    /* voltage 4265 mV */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 9, (uint32_t)-1500000, 0},  /* current: discharge positive, -1500 mA means charging */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 12, 2050, 0},      /* temperature 20.50 C */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 14, 7100000, 0},   /* charge counter 7100 mAh */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 20, 0, 0},         /* time to empty: none */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 19, 3600, 0},      /* time to full 60 min */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 17, 9800000, 0},   /* full 9800 mAh */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 16, 9900000, 0},   /* design 9900 mAh */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 15, 172, 0},       /* cycles */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 3, 1, 0},          /* charge type */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 10, 3000000, 0},   /* charge control limit 3000 mA */
    {TB710FU_BATTMGR_OP_BATTERY_GET, 11, 9000000, 0},   /* its maximum 9000 mA */
    {TB710FU_BATTMGR_OP_USB_GET, 0, 1, 0},              /* USB online */
    {TB710FU_BATTMGR_OP_USB_GET, 6, 6, 0},              /* USB class, not adapter protocol */
    {TB710FU_BATTMGR_OP_USB_GET, 1, 9000000, 0},        /* 9 V */
    {TB710FU_BATTMGR_OP_USB_GET, 3, 2000000, 0},        /* 2 A */
    {TB710FU_BATTMGR_OP_USB_GET, 7, 6, 0},              /* adapter type */
    {TB710FU_BATTMGR_OP_USB_GET, 5, 2000000, 0},        /* input current limit */
    {TB710FU_BATTMGR_OP_USB_GET, 4, 3000000, 0},        /* port's most */
    {TB710FU_BATTMGR_OP_USB_GET, 11, 6, 0},             /* USB_REAL_TYPE: PD */
    {TB710FU_BATTMGR_OP_USB_GET, 2, 12000000, 0},       /* USB_VOLT_MAX, independent of CURRENT_MAX */
};

static void frame(uint8_t out[24], uint32_t opcode, uint32_t property, uint32_t value, uint32_t result)
{
    memset(out, 0, 24);
    out[0] = (uint8_t)(TB710FU_BATTMGR_OWNER & 0xffu); out[1] = (uint8_t)(TB710FU_BATTMGR_OWNER >> 8);
    out[4] = (uint8_t)TB710FU_BATTMGR_TYPE_REQUEST;
    out[8] = (uint8_t)opcode;
    out[12] = (uint8_t)property;
    out[16] = (uint8_t)value; out[17] = (uint8_t)(value >> 8); out[18] = (uint8_t)(value >> 16); out[19] = (uint8_t)(value >> 24);
    out[20] = (uint8_t)result; out[21] = (uint8_t)(result >> 8); out[22] = (uint8_t)(result >> 16); out[23] = (uint8_t)(result >> 24);
}

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* Answers one request; returns the codec's result, or -1 when no request was due. */
static int answer(Tb710fuBattmgr *bm, int dropCapacity)
{
    uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES];
    const uint32_t n = tb710fu_battmgr_next(bm, out);
    if (!n) return -1;
    CHECK(n == TB710FU_BATTMGR_REQUEST_BYTES);
    CHECK(get32(out) == TB710FU_BATTMGR_OWNER);
    CHECK(get32(out + 4) == TB710FU_BATTMGR_TYPE_REQUEST);
    const uint32_t opcode = get32(out + 8), property = get32(out + 16);
    if (opcode == TB710FU_BATTMGR_OP_USB_SET) {
        CHECK(property == 5);
        uint8_t reply[24];
        frame(reply, opcode, 5, 0, 0);
        return tb710fu_battmgr_receive(bm, reply, 24);
    }
    const Answer *found = NULL;
    for (unsigned i = 0; i < sizeof kAnswers / sizeof kAnswers[0]; ++i) {
        if (kAnswers[i].opcode == opcode && kAnswers[i].property == property) { found = &kAnswers[i]; break; }
    }
    CHECK(found != NULL);
    if (!found) return -1;
    uint8_t reply[24];
    const int capacity = opcode == TB710FU_BATTMGR_OP_BATTERY_GET && property == 4;
    frame(reply, opcode, property, found->value, capacity && dropCapacity ? 1 : found->result);
    return tb710fu_battmgr_receive(bm, reply, 24);
}

static void runCycle(Tb710fuBattmgr *bm, int dropCapacity)
{
    const uint32_t before = bm->cycles_done;
    for (unsigned guard = 0; guard < 64; ++guard) {
        const int r = answer(bm, dropCapacity);
        if (r < 0) break;
        if (r == BmCycleDone) break;
    }
    CHECK(bm->cycles_done == before + 1);
}

static void test_full_cycle(void)
{
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 0);
    CHECK(bm.cycles_done == 1);
    CHECK(bm.responses == sizeof kAnswers / sizeof kAnswers[0]);

    Tb710fuBatterySnapshot s;
    memset(&s, 0, sizeof s);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.present == 1);
    CHECK(s.external == 1);
    CHECK(s.charging == 1);
    CHECK(s.fully_charged == 0);
    CHECK(s.critical == 0);
    CHECK(s.percent == 72);
    CHECK(s.charge_known == 1);
    CHECK(s.voltage_mv == 4265);
    CHECK(s.current_ma == 1500);           /* the firmware's discharge-positive value negated */
    CHECK(s.temperature_valid == 1);
    CHECK(s.temperature == 2050);
    CHECK(s.raw_mah == 7100);
    CHECK(s.full_mah == 9800);
    CHECK(s.design_mah == 9900);
    CHECK(s.cycles_valid && s.cycles == 172);
    CHECK(s.time_to_full_min == 60);
    CHECK(s.time_to_empty_min == -1);
    CHECK(s.adapter_type == 6);
    CHECK(s.usb_real_type == 6 && s.usb_max_uv == 12000000);
    CHECK(s.adapter_mv == 9000);
    CHECK(s.adapter_ma == 2000);
    CHECK(s.usb_input_status == BmInputMeasured);
    CHECK(s.usb_power_valid && s.battery_power_valid && s.source_watts == -1);
    CHECK(s.ctrl_limit_ua == 3000000);
}

static void test_cycle_count(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.cycles_valid);
    bm.valid = (1u << BmCycles) | (1u << BmFull) | (1u << BmDesign) | (1u << BmCapacity);
    bm.value[BmFull] = bm.value[BmDesign] = 8860000;
    bm.value[BmCapacity] = 7300;
    const int counts[] = {0, 104, 105, -1};
    for (unsigned i = 0; i < sizeof counts / sizeof counts[0]; ++i) {
        bm.value[BmCycles] = counts[i];
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.cycles_valid == (counts[i] >= 0) && s.cycles == counts[i]);
        CHECK(s.full_mah == 8860 && s.design_mah == 8860 && s.percent == 73);
    }
    bm.value[BmCycles] = 105;
    bm.valid &= ~(1u << BmCycles);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.cycles_valid);
}

static void test_unknown_capacity(void)
{
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 1);  /* BATT_CAPACITY failed; do not publish a spurious 0%. */
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.charge_known);
}

static void test_capacity_after_registration(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 0);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charge_known && s.percent == 72);

    /* On battery, a failed GET must not assert critical charge. */
    bm.usb_source = 1;
    tb710fu_battmgr_refresh(&bm, 0);
    runCycle(&bm, 1);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.charge_known && !s.critical && !s.external && s.present);

    const struct { int timeout; uint32_t raw; int percent; } cases[] = {
        {1, 0, -1}, {0, UINT32_MAX, -1}, {0, 10001, -1}, {0, INT32_MAX, -1},
        {0, 0, 0}, {0, 51, 1}, {0, 10000, 100}
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        tb710fu_battmgr_refresh(&bm, 0);
        CHECK(answer(&bm, 0) == BmAnswer);  /* status */
        CHECK(answer(&bm, 0) == BmAnswer);  /* present */
        uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES] = {0}, reply[24];
        CHECK(tb710fu_battmgr_next(&bm, out) == sizeof out);
        CHECK(get32(out + 8) == TB710FU_BATTMGR_OP_BATTERY_GET && get32(out + 16) == 4);
        if (cases[i].timeout) {
            tb710fu_battmgr_timeout(&bm);
            CHECK(bm.last_timeout == BmCapacity);
        } else {
            frame(reply, TB710FU_BATTMGR_OP_BATTERY_GET, 4, cases[i].raw, 0);
            CHECK(tb710fu_battmgr_receive(&bm, reply, sizeof reply) == BmAnswer);
        }
        runCycle(&bm, 0);
        tb710fu_battmgr_snapshot(&bm, &s);
        if (cases[i].percent < 0) {
            CHECK(!(bm.valid & (1u << BmCapacity)) && !s.charge_known && !s.critical);
        } else {
            CHECK(s.charge_known && s.percent == cases[i].percent);
            CHECK(s.critical == (s.percent <= 2));
        }
    }
    bm.usb_source = 0;
    bm.value[BmCapacity] = INT32_MAX;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external && !s.charge_known && !s.fully_charged);
}

static void test_charge_completion(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.raw_mah == -1 && s.remaining_min == -1 && !s.ctrl_limit_ua);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 0);
    bm.value[BmCapacity] = 9950;
    bm.value[BmTimeToFull] = 120;
    bm.value[BmTimeToEmpty] = 36000;
    bm.value[BmCurrent] = -500000;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.percent == 100 && s.charging && !s.fully_charged && s.remaining_min == 2);
    bm.value[BmCurrent] = 0;
    bm.value[BmStatus] = 4;
    bm.value[BmCtrlLimit] = 0;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external && s.fully_charged && !s.charging && s.remaining_min == 0 && !s.ctrl_limit_ua);
    bm.value[BmStatus] = 3;
    bm.value[BmCtrlLimit] = INT32_MAX;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.fully_charged && !s.charging && s.remaining_min == -1 && !s.ctrl_limit_ua);
    bm.value[BmCurrent] = 1524000;
    bm.value[BmCtrlLimit] = 7790000;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external && s.current_ma == -1524 && s.remaining_min == 600 && s.ctrl_limit_ua == 7790000);
    bm.valid &= ~(1u << BmCtrlLimit);
    bm.value[BmStatus] = 2;
    bm.value[BmUsbOnline] = 0;
    bm.value[BmCharge] = bm.value[BmCapacity] = 0;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.external && !s.ctrl_limit_ua && !s.raw_mah && s.charge_known && s.critical);
    const int invalid[] = {-1, INT32_MIN, INT32_MAX};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        bm.value[BmCharge] = invalid[i];
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.raw_mah == -1);
    }
    bm.value[BmCharge] = 0;
    bm.valid &= ~(1u << BmCharge);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.raw_mah == -1);
}

static void test_charge_type_handover(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charge_type == -1);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 0);
    /* P26: firmware reports PPS and 0 IBUS. Battery-side power remains
     * measurable. BATTERY_GET/3 and USB_GET/3 are distinct namespaces. */
    bm.value[BmUsbAdapter] = bm.value[BmRealType] = 8;
    bm.value[BmUsbCurrent] = 0;
    bm.value[BmUsbVoltage] = 8224000;
    bm.value[BmVoltage] = 3981000;
    bm.value[BmCurrent] = -4678000;
    const int modes[] = {1, 0, 3, -1, INT32_MIN, INT32_MAX};
    for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; ++i) {
        bm.value[BmChargeType] = modes[i];
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.charge_type == (i < 3 ? modes[i] : -1));
        CHECK(s.adapter_type == 8 && s.usb_real_type == 8);
        CHECK(s.usb_input_status == BmInputZeroCurrent && !s.usb_power_valid);
        CHECK(!s.adapter_ma && s.adapter_mv == 8224 && s.usb_max_ua == 3000000);
        CHECK(s.battery_power_valid && s.voltage_mv * s.current_ma / 1000 == 18623);
    }
    bm.value[BmChargeType] = 3;
    bm.valid &= ~(1u << BmChargeType);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charge_type == -1);
    bm.valid |= 1u << BmChargeType;
    bm.usb_source = 1;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charge_type == -1);
    bm.usb_source = 0;
    bm.usb_detached = 1;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charge_type == -1);
    bm.usb_detached = 0;
    tb710fu_battmgr_usb_changed(&bm);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charge_type == -1);
}

static void test_usb_diagnostics(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_input_status == BmInputUnknown);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 0);
    /* Measured VBUS with a missing IBUS, while the supply advertises 3 A. */
    bm.value[BmUsbVoltage] = 7873000;
    bm.value[BmUsbCurrent] = 0;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_input_status == BmInputZeroCurrent && !s.usb_power_valid && !s.adapter_ma);
    CHECK(s.adapter_mv == 7873 && s.usb_max_ua == 3000000 && s.battery_power_valid);
    {
        Tb710fuBattmgr invalid = bm;
        invalid.value[BmUsbOnline] = INT32_MAX;
        tb710fu_battmgr_snapshot(&invalid, &s);
        CHECK(!s.external_known && s.usb_input_status == BmInputUnknown);
        invalid.value[BmUsbOnline] = 1;
        invalid.value[BmUsbMax] = invalid.value[BmUsbLimit] = invalid.value[BmUsbVoltageMax] = INT32_MAX;
        tb710fu_battmgr_snapshot(&invalid, &s);
        CHECK(s.usb_max_ua == -1 && s.usb_limit_ua == -1 && s.usb_max_uv == -1);
    }
    bm.value[BmCurrent] = INT32_MIN;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.battery_power_valid && !s.current_ma && s.usb_input_status == BmInputZeroCurrent);
    bm.value[BmCurrent] = -1500000;
    bm.value[BmVoltage] = INT32_MAX;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(!s.battery_power_valid && !s.voltage_mv);
    bm.value[BmVoltage] = 4265000;
    bm.valid &= ~(1u << BmUsbCurrent);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_input_status == BmInputNoCurrent && !s.usb_power_valid && !s.adapter_ma);
    bm.valid |= 1u << BmUsbCurrent;
    const int32_t invalid[] = {INT32_MIN, INT32_MAX, -3000000, -1, 900};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        bm.value[BmUsbCurrent] = invalid[i];
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.usb_input_status == BmInputNoCurrent && !s.usb_power_valid && !s.adapter_ma);
    }
    bm.value[BmUsbCurrent] = 1500000;
    bm.value[BmUsbVoltage] = INT32_MAX;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_input_status == BmInputNoVoltage && !s.usb_power_valid);
    bm.value[BmUsbVoltage] = 7954000;
    bm.usb_source = 1;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_input_status == BmInputSource && !s.usb_power_valid && !s.adapter_ma);
    CHECK(s.external_known && !s.external && !s.charging && !s.adapter_mv);
    CHECK(s.usb_max_ua == -1 && s.usb_limit_ua == -1 && !s.usb_real_type);
    CHECK(s.battery_power_valid && s.current_ma == 1500);
    bm.usb_source = 0;
    bm.usb_detached = 1;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_input_status == BmInputUnknown && !s.usb_power_valid && !s.adapter_mv);
    bm.value[BmUsbOnline] = 0;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_input_status == BmInputOffline && !s.usb_power_valid);
    bm.usb_detached = 0;
    bm.value[BmUsbOnline] = 1;
    /* Idle USB indication clears the old voltage, limits and protocol
     * before the first request of the next refresh has even been sent. */
    uint8_t notify[24];
    frame(notify, TB710FU_BATTMGR_OP_NOTIFICATION, TB710FU_BATTMGR_OP_USB_GET, 0, 0);
    notify[4] = TB710FU_BATTMGR_TYPE_NOTIFY;
    CHECK(tb710fu_battmgr_receive(&bm, notify, sizeof notify) == BmNotified);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(bm.usb_events == 1 && s.usb_input_status == BmInputUnknown);
    CHECK(!s.adapter_mv && !s.usb_power_valid && s.usb_max_ua == -1);
    runCycle(&bm, 0);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_power_valid && s.usb_input_status == BmInputMeasured);
}

static void test_measured_power(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 0);
    /* Wall PD: neither zero watts nor the 3 A maximum is a measurement. */
    bm.value[BmUsbVoltage] = 8563000;
    bm.value[BmUsbCurrent] = 0;
    bm.value[BmUsbLimit] = 200000;
    bm.value[BmVoltage] = 4129000;
    bm.value[BmCurrent] = -4823000;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charging && s.battery_power_valid && s.current_ma == 4823);
    CHECK(s.adapter_mv == 8563 && !s.usb_power_valid && s.usb_max_ua == 3000000);
    CHECK(s.source_watts == -1 && s.pd_verified == -1 && s.input_suspended == -1);
    bm.value[BmUsbAdapter] = 8; /* PD PPS */
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.adapter_type == 8 && s.pd_verified == -1);
    bm.value[BmUsbType] = 6;
    bm.valid &= ~(1u << BmUsbAdapter);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.adapter_type == 0);
    bm.valid |= 1u << BmUsbAdapter;
    /* SDP: input is positive while the battery discharges. */
    bm.value[BmUsbAdapter] = 1;
    bm.value[BmUsbVoltage] = 4963000;
    bm.value[BmUsbCurrent] = 353000;
    bm.value[BmCurrent] = 1524000;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external && !s.charging && s.current_ma == -1524 && s.battery_power_valid);
    CHECK(s.usb_power_valid && s.adapter_ma == 353 && s.adapter_mv == 4963);
    bm.valid &= ~((1u << BmUsbOnline) | (1u << BmCurrent));
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external_known && s.external && !s.usb_power_valid && !s.battery_power_valid);
    CHECK(!s.adapter_type && !s.adapter_mv && !s.adapter_ma);
    CHECK(s.usb_limit_ua == -1 && s.usb_max_ua == -1);
    CHECK(!s.usb_real_type && s.usb_max_uv == -1);
}

/* Query the real property IDs on the wire. An omitted or failed optional
 * response must not expose a previous supply's limits or affect charging. */
static void test_supply_changes(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    for (int pass = 0; pass < 5; ++pass) {
        tb710fu_battmgr_refresh(&bm, 0);
        unsigned optional = 0;
        for (unsigned guard = 0; guard < 64; ++guard) {
            uint8_t out[24], reply[24];
            if (!tb710fu_battmgr_next(&bm, out)) break;
            const uint32_t op = get32(out + 8), id = get32(out + 16);
            CHECK(op == TB710FU_BATTMGR_OP_USB_GET || op == TB710FU_BATTMGR_OP_BATTERY_GET);
            CHECK(!get32(out + 12) && !get32(out + 20));
            uint32_t v = 1, result = 0;
            if (op == TB710FU_BATTMGR_OP_USB_GET) {
                if (!id) v = pass == 3 ? 0 : 1;
                if (id == 7) v = pass == 0 ? 2 : 6;
                if (id == 11 || id == 2) {
                    ++optional;
                    if (pass == 2 && id == 2) {
                        tb710fu_battmgr_timeout(&bm);
                        continue;
                    }
                    if (id == 11) {
                        v = pass == 0 ? 130 : 8;
                        if (pass == 2) result = 1;
                    } else v = pass == 4 ? UINT32_MAX : 11000000;
                }
            }
            frame(reply, op, id, v, result);
            if (tb710fu_battmgr_receive(&bm, reply, 24) == BmCycleDone) break;
        }
        CHECK(bm.cycles_done == (unsigned)(pass + 1));
        CHECK(optional == (pass == 3 ? 0u : 2u));
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.usb_max_uv == (pass < 2 ? 11000000 : -1));
        CHECK(s.usb_real_type == (pass == 0 ? 130 : pass == 1 || pass == 4 ? 8 : 0));
        CHECK(s.adapter_type == (pass == 0 ? 2 : pass == 3 ? 0 : 6));
        CHECK(s.source_watts == -1 && s.pd_verified == -1 && !bm.limit_due);
    }
    CHECK(bm.errors == 1 && bm.timeouts == 1 && bm.last_timeout == BmUsbVoltageMax);
}

static void test_supply_handover(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 1);
    for (unsigned guard = 0; guard < 64 && bm.cursor != BmUsbCurrent; ++guard)
        CHECK(answer(&bm, 0) == BmAnswer);
    CHECK(bm.cursor == BmUsbCurrent);
    uint8_t note[24];
    frame(note, TB710FU_BATTMGR_OP_NOTIFICATION, TB710FU_BATTMGR_OP_USB_GET, 0, 0);
    note[4] = TB710FU_BATTMGR_TYPE_NOTIFY;
    CHECK(tb710fu_battmgr_receive(&bm, note, sizeof note) == BmNotified);
    runCycle(&bm, 0);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external_known && s.external && s.battery_power_valid);
    CHECK(!s.usb_power_valid && !s.adapter_mv && !s.adapter_type && !s.usb_real_type);
    CHECK(s.usb_max_uv == -1 && !bm.limit_due);
    runCycle(&bm, 0);  /* the queued, complete reread can now identify the supply */
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.usb_power_valid && s.adapter_mv == 9000 && s.usb_real_type == 6);
}

/* A timeout can retain the same port. It must not resurrect a previous
 * input after a confirmed detach or a switch to VBUS source. */
static void test_retained_input_epoch(void)
{
    for (int source = 0; source <= 1; ++source) {
        Tb710fuBattmgr bm;
        Tb710fuBatterySnapshot s;
        tb710fu_battmgr_init(&bm);
        tb710fu_battmgr_refresh(&bm, 1);
        runCycle(&bm, 0);
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.external && s.charging);
        bm.valid &= ~(1u << BmUsbOnline);
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.external && s.charging && !s.usb_power_valid);

        tb710fu_battmgr_refresh(&bm, 0);
        for (unsigned i = 0; i < 64 && bm.cursor != BmUsbOnline; ++i)
            CHECK(answer(&bm, 0) == BmAnswer);
        uint8_t request[TB710FU_BATTMGR_REQUEST_BYTES], reply[24];
        CHECK(bm.cursor == BmUsbOnline && tb710fu_battmgr_next(&bm, request) == sizeof request);
        bm.usb_detached = (uint8_t)!source;
        bm.usb_source = (uint8_t)source;
        tb710fu_battmgr_usb_changed(&bm);
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.external_known && !s.external && !s.charging && !s.fully_charged);
        CHECK(!s.usb_power_valid && s.charge_known && s.percent == 72);
        /* The in-flight online reply belongs to the departed supply. */
        frame(reply, TB710FU_BATTMGR_OP_USB_GET, 0, 1, 0);
        CHECK(tb710fu_battmgr_receive(&bm, reply, sizeof reply) == BmAnswer);
        runCycle(&bm, 0);
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.external_known && !s.external && !s.charging && !s.usb_power_valid);
        CHECK(!(bm.charge_known & (1u << BmUsbOnline)));
        /* A complete new PMIC sample may beat an attach report. Treat
         * the measured online state and the USB power path separately. */
        runCycle(&bm, 0);
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.external_known && s.external == !source && !s.usb_power_valid);
        CHECK(!(bm.charge_known & (1u << BmUsbOnline)));
        bm.usb_detached = bm.usb_source = 0;
        tb710fu_battmgr_usb_changed(&bm);
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(!s.external_known && !s.external && !s.charging);
        runCycle(&bm, 0);
        tb710fu_battmgr_snapshot(&bm, &s);
        CHECK(s.external_known && s.external && s.charging && s.usb_power_valid);
    }
}

static void test_pd_input_and_net_discharge(void)
{
    Tb710fuBattmgr bm;
    Tb710fuBatterySnapshot s;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 1);
    runCycle(&bm, 0);
    bm.value[BmUsbType] = 1;  /* USB class differs from the adapter type. */
    bm.value[BmUsbCurrent] = 500000;
    bm.value[BmUsbMax] = 500000;
    bm.value[BmUsbLimit] = 500000;
    bm.value[BmCurrent] = 700000;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external && !s.charging && s.current_ma == -700);
    CHECK(s.adapter_type == 6 && s.source_watts == -1);
    CHECK(s.adapter_ma == 500 && s.usb_max_ua == 500000 && s.usb_limit_ua == 500000);
    CHECK(s.pd_verified == -1);

    bm.value[BmCurrent] = -700000;
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.charging);  /* Standard PD can charge without vendor verification. */
    CHECK(s.charging && s.input_suspended == -1);
}

static void test_error_retention_and_timeout(void)
{
    /* Cycle A: the charger is unplugged (USB online 0, status 2). */
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 1);
    for (unsigned guard = 0; guard < 64; ++guard) {
        uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES];
        const uint32_t n = tb710fu_battmgr_next(&bm, out);
        if (!n) break;
        const uint32_t opcode = get32(out + 8), property = get32(out + 16);
        const Answer *found = NULL;
        for (unsigned i = 0; i < sizeof kAnswers / sizeof kAnswers[0]; ++i)
            if (kAnswers[i].opcode == opcode && kAnswers[i].property == property) { found = &kAnswers[i]; break; }
        CHECK(found != NULL);
        if (!found) break;
        uint32_t value = found->value;
        if (opcode == TB710FU_BATTMGR_OP_USB_GET && property == 0) value = 0;  /* unplugged */
        if (opcode == TB710FU_BATTMGR_OP_BATTERY_GET && property == 0) value = 2;  /* discharging */
        uint8_t reply[24];
        frame(reply, opcode, property, value, 0);
        if (tb710fu_battmgr_receive(&bm, reply, 24) == BmCycleDone) break;
    }
    CHECK(bm.cycles_done == 1);
    Tb710fuBatterySnapshot a;
    memset(&a, 0, sizeof a);
    tb710fu_battmgr_snapshot(&bm, &a);
    CHECK(a.external_known == 1);
    CHECK(a.external == 0);
    CHECK(a.charging == 0);

    /* Cycle B: the USB-online request is never answered and the owner's timer gives up on it. The known
     * disconnect must survive: a timed-out field is unknown, not a disconnect. */
    tb710fu_battmgr_refresh(&bm, 0);
    unsigned skipped = 0;
    for (unsigned guard = 0; guard < 96; ++guard) {
        uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES];
        const uint32_t n = tb710fu_battmgr_next(&bm, out);
        if (!n) break;
        const uint32_t opcode = get32(out + 8), property = get32(out + 16);
        if (opcode == TB710FU_BATTMGR_OP_USB_GET && property == 0 && !skipped) {
            skipped = 1;
            tb710fu_battmgr_timeout(&bm);   /* the field is skipped, the cycle continues */
            CHECK(bm.last_timeout == BmUsbOnline);
            continue;
        }
        const Answer *found = NULL;
        for (unsigned i = 0; i < sizeof kAnswers / sizeof kAnswers[0]; ++i)
            if (kAnswers[i].opcode == opcode && kAnswers[i].property == property) { found = &kAnswers[i]; break; }
        CHECK(found != NULL);
        if (!found) break;
        uint8_t reply[24];
        frame(reply, opcode, property, found->value, 0);
        if (tb710fu_battmgr_receive(&bm, reply, 24) == BmCycleDone) break;
    }
    CHECK(skipped == 1);
    CHECK(bm.cycles_done == 2);
    CHECK(bm.timeouts >= 1);
    Tb710fuBatterySnapshot s;
    memset(&s, 0, sizeof s);
    tb710fu_battmgr_snapshot(&bm, &s);
    CHECK(s.external_known == 1);
    CHECK(s.external == 0);   /* the earlier disconnect survived the timeout */
    CHECK(s.status_known == 1);
}

static void test_notification_and_enable(void)
{
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    uint8_t enable[TB710FU_BATTMGR_ENABLE_BYTES];
    /* OEM TB710FU 470, owner 32778, type 2, opcode 4 and four zero words.
     * Check the whole frame including stale bytes on a reused stack. */
    const uint8_t expected[28] = {0x0a, 0x80, 0, 0, 2, 0, 0, 0, 4};
    memset(enable, 0xa5, sizeof enable);
    CHECK(tb710fu_battmgr_enable_request(&bm, enable) == sizeof expected);
    CHECK(sizeof enable == sizeof expected && !memcmp(enable, expected, sizeof expected));
    CHECK(bm.notify_attempts == 1 && !bm.notify_reply_type && !bm.notifications);
    CHECK(!tb710fu_battmgr_enable_request(&bm, enable));   /* queued, no reply yet */
    uint8_t reply[24];
    frame(reply, TB710FU_BATTMGR_OP_REQUEST_NOTIFICATION, 0, 0, 0);
    CHECK(tb710fu_battmgr_receive(&bm, reply, 24) == BmEnabled);
    CHECK(bm.enabled && bm.notify_reply_type == 1 && !bm.notifications);
    CHECK(tb710fu_battmgr_receive(&bm, reply, 24) == BmIgnored);
    CHECK(!tb710fu_battmgr_enable_request(&bm, enable));

    frame(reply, TB710FU_BATTMGR_OP_NOTIFICATION, 0, 0, 0);
    reply[4] = (uint8_t)TB710FU_BATTMGR_TYPE_NOTIFY;
    CHECK(tb710fu_battmgr_receive(&bm, reply, 24) == BmNotified);
    CHECK(bm.notifications == 1);
    CHECK(bm.cursor == 0);  /* a notification starts the cycle at once */
}

static void test_subscription_retry_and_fallback(void)
{
    Tb710fuBattmgr bm;
    uint8_t enable[TB710FU_BATTMGR_ENABLE_BYTES], reply[24], get[24];
    tb710fu_battmgr_init(&bm);
    frame(reply, TB710FU_BATTMGR_OP_REQUEST_NOTIFICATION, 0, 0, 0);
    reply[4] = TB710FU_BATTMGR_TYPE_NOTIFY;
    CHECK(tb710fu_battmgr_receive(&bm, reply, 12) == BmIgnored);  /* unsolicited */
    CHECK(tb710fu_battmgr_enable_request(&bm, enable) == 28);
    bm.notify_send_result = -1;
    CHECK(tb710fu_battmgr_receive(&bm, reply, 12) == BmIgnored);
    /* The ordinary timer still samples the battery on either side of a
     * retry. No third attempt and no USB_SET on the fallback path. */
    for (int pass = 0; pass < 3; ++pass) {
        tb710fu_battmgr_refresh(&bm, 0);
        runCycle(&bm, 0);
        CHECK(tb710fu_battmgr_enable_request(&bm, enable) == (pass == 0 ? 28u : 0u));
        bm.notify_send_result = -1;
    }
    CHECK(bm.notify_attempts == 2 && !bm.enabled && !bm.limit_tries && bm.cycles_done == 3);
    /* A new GLINK session starts fresh. Even if the successful retry
     * replies while a property GET is outstanding, the GET stays live. */
    tb710fu_battmgr_init(&bm);
    CHECK(!bm.notify_attempts && !bm.notifications && !bm.notify_send_result);
    CHECK(tb710fu_battmgr_enable_request(&bm, enable) == 28);
    bm.notify_send_result = -1;
    CHECK(tb710fu_battmgr_enable_request(&bm, enable) == 28);
    bm.notify_send_result = 0;
    tb710fu_battmgr_refresh(&bm, 0);
    CHECK(tb710fu_battmgr_next(&bm, get) == 24);
    CHECK(get32(get + 4) == 1 && get32(get + 8) == TB710FU_BATTMGR_OP_BATTERY_GET);
    CHECK(tb710fu_battmgr_receive(&bm, reply, 13) == BmIgnored);
    CHECK(tb710fu_battmgr_receive(&bm, reply, 12) == BmEnabled);
    CHECK(bm.notify_reply_type == 2 && bm.in_flight && bm.cursor == BmStatus && !bm.notifications);
    CHECK(!tb710fu_battmgr_enable_request(&bm, enable));
    frame(reply, TB710FU_BATTMGR_OP_BATTERY_GET, 0, 1, 0);
    reply[4] = TB710FU_BATTMGR_TYPE_NOTIFY;
    CHECK(tb710fu_battmgr_receive(&bm, reply, sizeof reply) == BmIgnored);
    CHECK(bm.in_flight && !bm.responses);
    reply[4] = TB710FU_BATTMGR_TYPE_REQUEST;
    CHECK(tb710fu_battmgr_receive(&bm, reply, sizeof reply) == BmAnswer);
    runCycle(&bm, 0);
    CHECK(bm.cycles_done == 1 && bm.enabled);
}

static void test_delivery_without_subscription_reply(void)
{
    Tb710fuBattmgr bm;
    uint8_t enable[TB710FU_BATTMGR_ENABLE_BYTES], msg[24];
    tb710fu_battmgr_init(&bm);
    CHECK(tb710fu_battmgr_enable_request(&bm, enable) == 28);
    bm.notify_send_result = -1;
    frame(msg, TB710FU_BATTMGR_OP_NOTIFICATION, 0x32, 0, 0);
    msg[14] = 0x34; msg[15] = 0x12;  /* only the low byte identifies the family */
    msg[4] = TB710FU_BATTMGR_TYPE_NOTIFY;
    CHECK(tb710fu_battmgr_receive(&bm, msg, 12) == BmIgnored);
    CHECK(tb710fu_battmgr_receive(&bm, msg, 15) == BmIgnored);
    msg[4] = 3;
    CHECK(tb710fu_battmgr_receive(&bm, msg, 16) == BmIgnored);
    CHECK(!bm.notifications && !bm.usb_events && !bm.notify_reply_type);
    msg[4] = TB710FU_BATTMGR_TYPE_NOTIFY;
    CHECK(tb710fu_battmgr_receive(&bm, msg, 16) == BmNotified);
    CHECK(bm.notifications == 1 && bm.usb_events == 1 && bm.notify_last_code == 0x32);
    CHECK(!bm.notify_reply_type && !bm.enabled);
    CHECK(!tb710fu_battmgr_enable_request(&bm, enable));  /* events are already flowing */
    msg[4] = TB710FU_BATTMGR_TYPE_REQUEST;
    msg[12] = 0x83;
    CHECK(tb710fu_battmgr_receive(&bm, msg, 16) == BmNotified);
    CHECK(bm.notifications == 2 && bm.usb_events == 1 && bm.notify_last_code == 0x83);
    CHECK(bm.refresh_wanted == 1);
    runCycle(&bm, 0);
    runCycle(&bm, 0);
    CHECK(!bm.refresh_wanted && bm.cycles_done == 2);
}

static void test_notification_info_is_slow(void)
{
    Tb710fuBattmgr bm;
    const uint32_t fields = (1u << BmFull) | (1u << BmDesign) | (1u << BmCycles);
    const unsigned missing[] = {BmFull, BmDesign, BmCycles};
    for (unsigned i = 0; i < 3; ++i) {
        tb710fu_battmgr_init(&bm);
        bm.valid = fields & ~(1u << missing[i]);
        bm.value[BmFull] = bm.value[BmDesign] = 8860000;
        tb710fu_battmgr_refresh(&bm, 0);
        CHECK(bm.slow_due);
    }
    tb710fu_battmgr_init(&bm);
    bm.valid = fields;
    bm.value[BmFull] = bm.value[BmDesign] = 8860000;
    bm.value[BmCycles] = 0;  /* zero cycles is a real reading */
    tb710fu_battmgr_refresh(&bm, 0);
    CHECK(bm.slow_due == 0);
    uint8_t note[24];
    frame(note, TB710FU_BATTMGR_OP_NOTIFICATION, 0, 0, 0);
    note[4] = (uint8_t)TB710FU_BATTMGR_TYPE_NOTIFY;
    note[12] = 0x81;  /* battery information changed: model, design/full capacity, cycle count */
    CHECK(tb710fu_battmgr_receive(&bm, note, 16) == BmNotified);
    CHECK(bm.refresh_wanted == 2);  /* the cycle that follows also reads the slow fields */
    note[12] = 0x80;
    CHECK(tb710fu_battmgr_receive(&bm, note, 16) == BmNotified);
    CHECK(bm.refresh_wanted == 2);
    /* a status notification (0x80) asks for an ordinary cycle only */
    bm.refresh_wanted = 0;
    note[12] = 0x80;
    CHECK(tb710fu_battmgr_receive(&bm, note, 16) == BmNotified);
    CHECK(bm.refresh_wanted == 1);
}

static void test_ignores_foreign_and_malformed(void)
{
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    uint8_t foreign[24] = {0};
    foreign[0] = 9;  /* not owner 32778 */
    CHECK(tb710fu_battmgr_receive(&bm, foreign, 24) == BmIgnored);
    uint8_t tiny[4] = {0};
    CHECK(tb710fu_battmgr_receive(&bm, tiny, 4) == BmIgnored);
    uint8_t usbAnswer[24];
    frame(usbAnswer, TB710FU_BATTMGR_OP_USB_GET, 5, 0, 0);
    CHECK(tb710fu_battmgr_receive(&bm, usbAnswer, 24) == BmIgnored);  /* nothing in flight */
    CHECK(bm.ignored == 3);
}

static void test_input_limit_policy(void)
{
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    bm.sdp_limit_ua = 900000;  /* usb-sdp-ma=900 */
    tb710fu_battmgr_refresh(&bm, 0);
    runCycle(&bm, 0);
    /* the answered limit is 2 A, above 900 mA, so nothing is due */
    CHECK(bm.limit_due == 0);
    CHECK(bm.limit_sets == 0);

    Tb710fuBattmgr low;
    tb710fu_battmgr_init(&low);
    low.sdp_limit_ua = 900000;
    tb710fu_battmgr_refresh(&low, 0);
    for (unsigned guard = 0; guard < 64; ++guard) {
        uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES];
        const uint32_t n = tb710fu_battmgr_next(&low, out);
        if (!n) break;
        if (get32(out + 8) == TB710FU_BATTMGR_OP_USB_SET) {
            uint8_t reply[24];
            frame(reply, TB710FU_BATTMGR_OP_USB_SET, 5, 0, 0);
            CHECK(tb710fu_battmgr_receive(&low, reply, 24) == BmAnswer);
            continue;
        }
        const uint32_t opcode = get32(out + 8), property = get32(out + 16);
        const Answer *found = NULL;
        for (unsigned i = 0; i < sizeof kAnswers / sizeof kAnswers[0]; ++i)
            if (kAnswers[i].opcode == opcode && kAnswers[i].property == property) { found = &kAnswers[i]; break; }
        CHECK(found != NULL);
        if (!found) break;
        uint8_t reply[24];
        /* SDP with a 500 mA limit: the policy must ask for 900 mA */
        uint32_t value = found->value;
        if (opcode == TB710FU_BATTMGR_OP_USB_GET) {
            if (property == 6 || property == 7 || property == 11) value = 1;  /* SDP adapter */
            if (property == 5) value = 500000;
        }
        frame(reply, opcode, property, value, 0);
        tb710fu_battmgr_receive(&low, reply, 24);
        if (low.limit_due) break;
    }
    CHECK(low.limit_due == 900000 || low.limit_sets > 0);
    tb710fu_battmgr_refresh(&low, 0);  /* cable changed before dispatch */
    CHECK(low.limit_due == 0);
    /* A new high-voltage source may temporarily share the last SDP
     * classification. Disagreeing protocols must suppress the override. */
    for (unsigned guard = 0; guard < 64; ++guard) {
        uint8_t out[24], reply[24];
        if (!tb710fu_battmgr_next(&low, out)) break;
        const uint32_t op = get32(out + 8), id = get32(out + 16);
        CHECK(op != TB710FU_BATTMGR_OP_USB_SET);
        const uint32_t v = id == 11 ? 8 : id == 5 ? 500000 : 1;
        frame(reply, op, id, v, 0);
        if (tb710fu_battmgr_receive(&low, reply, 24) == BmCycleDone) break;
    }
    CHECK(low.cycles_done == 2 && !low.limit_due && !low.limit_sets);
}

/* Simulate a complete GLINK refresh. USB type deliberately stays SDP even
 * for PD, since only the adapter property distinguishes those sources. */
static void usb_cycle(Tb710fuBattmgr *bm, unsigned adapter, unsigned maximum,
                      unsigned limit, int skip, unsigned next_session)
{
    tb710fu_battmgr_refresh(bm, 0);
    for (unsigned i = 0; i < BmFields; ++i) {
        const unsigned field = bm->cursor;
        if (field < BmUsbOnline || field > BmRealType ||
            (field != BmUsbOnline && field != BmUsbType && field != BmUsbAdapter &&
             field != BmUsbMax && field != BmUsbLimit && field != BmRealType)) {
            if (answer(bm, 0) == BmCycleDone) return;
            continue;
        }
        uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES], reply[24];
        CHECK(tb710fu_battmgr_next(bm, out) == sizeof out);
        CHECK(get32(out + 8) == TB710FU_BATTMGR_OP_USB_GET);
        const unsigned value = field == BmUsbAdapter || field == BmRealType ? adapter :
                               field == BmUsbMax ? maximum :
                               field == BmUsbLimit ? limit : 1u;
        if (field == BmUsbMax) tb710fu_battmgr_usb_session(bm, next_session);
        if ((int)field == skip) {
            tb710fu_battmgr_timeout(bm);
        } else {
            frame(reply, TB710FU_BATTMGR_OP_USB_GET, get32(out + 16), value, 0);
            CHECK(tb710fu_battmgr_receive(bm, reply, sizeof reply) == BmAnswer);
        }
    }
    CHECK(0 && "USB cycle did not finish");
}

static void test_configured_sdp(void)
{
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES], reply[24];
    /* Without explicit usb-sdp-ma, all port types (including active SDP and
     * Type-C) stay completely under ADSP firmware control. */
    usb_cycle(&bm, 1, 450000, 100000, -1, 0);
    CHECK(!bm.limit_due);
    tb710fu_battmgr_usb_session(&bm, 1);
    usb_cycle(&bm, 1, 2000000, 100000, -1, 1);
    CHECK(!bm.limit_due);
    usb_cycle(&bm, 5, 2000000, 450000, -1, 1);
    CHECK(!bm.limit_due);
    /* Explicit usb-sdp-ma retains manual override for SDP (1) and CDP (3). */
    bm.sdp_limit_ua = 1500000;
    usb_cycle(&bm, 1, 2000000, 500000, -1, 1);
    CHECK(tb710fu_battmgr_next(&bm, out) == sizeof out);
    CHECK(get32(out + 8) == TB710FU_BATTMGR_OP_USB_SET);
    CHECK(get32(out + 16) == 5 && get32(out + 20) == 1500000);
    frame(reply, TB710FU_BATTMGR_OP_USB_SET, 5, 0, 0);
    CHECK(tb710fu_battmgr_receive(&bm, reply, sizeof reply) == BmAnswer);
    runCycle(&bm, 0);  /* readback now reports PD */
    CHECK(!bm.limit_due && bm.limit_sets == 1);
    /* Non-SDP/non-CDP ports (Type-C, PD, DCP) stay untouched even with manual override. */
    for (unsigned port = 2; port <= 8; ++port) {
        if (port == 3) continue;
        usb_cycle(&bm, port, 2200000, 100000, -1, 1);
        CHECK(!bm.limit_due);
    }
    /* Retry cap (3 tries) on manual SDP override. */
    tb710fu_battmgr_init(&bm);
    bm.sdp_limit_ua = 900000;
    for (unsigned i = 0; i < 3; ++i) {
        usb_cycle(&bm, 1, 900000, 100000, -1, 0);
        CHECK(tb710fu_battmgr_next(&bm, out) == sizeof out && get32(out + 20) == 900000);
        tb710fu_battmgr_timeout(&bm);
    }
    usb_cycle(&bm, 1, 900000, 100000, -1, 0);
    CHECK(!bm.limit_due && bm.limit_tries == 3);
}

static void test_zero_limit_never_writes(void)
{
    Tb710fuBattmgr bm;
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_refresh(&bm, 0);
    runCycle(&bm, 0);
    uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES];
    CHECK(tb710fu_battmgr_next(&bm, out) == 0);
    CHECK(bm.limit_due == 0);
    CHECK(bm.limit_sets == 0);
}

/* A DSP that keeps the charge current limit it is given. */
typedef struct {
    int capacity, online, max, fcc;
    int holds, restores, refuse, drop, blind;  /* writes seen; answer writes with an error; or not; no capacity */
} Dsp;

static void dspCycle(Tb710fuBattmgr *bm, Dsp *d)
{
    tb710fu_battmgr_refresh(bm, 0);
    for (unsigned guard = 0; guard < 200; ++guard) {
        uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES], reply[24];
        if (!tb710fu_battmgr_next(bm, out)) return;
        const uint32_t opcode = get32(out + 8), property = get32(out + 16), sent = get32(out + 20);
        if (opcode == TB710FU_BATTMGR_OP_BATTERY_SET) {
            CHECK(property == 10);
            CHECK(sent == 0 || sent == (uint32_t)d->max);
            if (sent) d->restores++; else d->holds++;
            if (d->drop) {tb710fu_battmgr_timeout(bm); continue;}
            if (!d->refuse) d->fcc = (int)sent;
            frame(reply, opcode, 10, sent, d->refuse ? 5 : 0);
            CHECK(tb710fu_battmgr_receive(bm, reply, 24) == BmAnswer);
            continue;
        }
        uint32_t value = 0, result = 0;
        for (unsigned i = 0; i < sizeof kAnswers / sizeof kAnswers[0]; ++i)
            if (kAnswers[i].opcode == opcode && kAnswers[i].property == property) value = kAnswers[i].value;
        if (opcode == TB710FU_BATTMGR_OP_BATTERY_GET) {
            if (property == 4) {value = (uint32_t)d->capacity; result = d->blind ? 1 : 0;}
            if (property == 9) value = d->online && d->fcc ? (uint32_t)-1500000 : 0;
            if (property == 10) value = (uint32_t)d->fcc;
            if (property == 11) value = (uint32_t)d->max;
        } else if (property == 0) {
            value = (uint32_t)d->online;
        }
        frame(reply, opcode, property, value, result);
        tb710fu_battmgr_receive(bm, reply, 24);
    }
    CHECK(0 && "requests never end");
}

static Tb710fuBatterySnapshot shot(const Tb710fuBattmgr *bm)
{
    Tb710fuBatterySnapshot s;
    memset(&s, 0, sizeof s);
    tb710fu_battmgr_snapshot(bm, &s);
    return s;
}

static void test_charge_limit_band(void)
{
    Tb710fuBattmgr bm;
    Dsp d = {.capacity = 7900, .online = 1, .max = 9000000, .fcc = 9000000};
    tb710fu_battmgr_init(&bm);
    CHECK(tb710fu_battmgr_set_charge_limit(&bm, 49) == -1);
    CHECK(tb710fu_battmgr_set_charge_limit(&bm, 100) == -1);
    CHECK(bm.charge_limit == 0);
    CHECK(tb710fu_battmgr_set_charge_limit(&bm, 80) == 0);
    dspCycle(&bm, &d);
    CHECK(d.holds == 0 && d.restores == 0 && shot(&bm).charging);
    d.capacity = 8000;
    dspCycle(&bm, &d);
    CHECK(d.holds == 1 && d.fcc == 0);
    CHECK(shot(&bm).charge_held && !shot(&bm).charging && !shot(&bm).fully_charged && shot(&bm).external);
    d.capacity = 7501;  /* inside the band: stays held, and nothing is written again */
    dspCycle(&bm, &d);
    dspCycle(&bm, &d);
    CHECK(d.holds == 1 && d.restores == 0 && d.fcc == 0);
    d.capacity = 7500;
    dspCycle(&bm, &d);
    CHECK(d.restores == 1 && d.fcc == 9000000 && !shot(&bm).charge_held && shot(&bm).charging);
    d.capacity = 7999;  /* on the way up the band does not hold */
    dspCycle(&bm, &d);
    CHECK(d.holds == 1 && d.restores == 1);
    d.capacity = 8000;
    dspCycle(&bm, &d);
    CHECK(d.holds == 2 && d.fcc == 0);
    d.online = 0;  /* unplugged: the next charger must find the battery free */
    dspCycle(&bm, &d);
    CHECK(d.restores == 2 && d.fcc == 9000000 && !shot(&bm).charge_held);
    d.online = 1;
    dspCycle(&bm, &d);
    CHECK(d.holds == 3);
    CHECK(tb710fu_battmgr_set_charge_limit(&bm, 0) == 0);  /* turned off while held */
    dspCycle(&bm, &d);
    CHECK(d.restores == 3 && d.fcc == 9000000);
    dspCycle(&bm, &d);
    CHECK(d.holds == 3 && d.restores == 3);
}

static void test_charge_limit_off_never_writes(void)
{
    Tb710fuBattmgr bm;
    Dsp d = {.capacity = 9900, .online = 1, .max = 9000000, .fcc = 0};  /* not ours to change */
    uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES];
    tb710fu_battmgr_init(&bm);
    dspCycle(&bm, &d);
    CHECK(d.holds == 0 && d.restores == 0);
    CHECK(tb710fu_battmgr_release_request(&bm, out) == 0);
}

static void test_charge_limit_needs_a_way_back(void)
{
    Tb710fuBattmgr bm;
    Dsp d = {.capacity = 9000, .online = 1, .max = 0, .fcc = 9000000};
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_set_charge_limit(&bm, 80);
    dspCycle(&bm, &d);
    CHECK(d.holds == 0 && d.restores == 0);
}

static void test_charge_limit_failures(void)
{
    Tb710fuBattmgr bm;
    Dsp d = {.capacity = 8500, .online = 1, .max = 9000000, .fcc = 9000000, .refuse = 1};
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_set_charge_limit(&bm, 80);
    for (int i = 0; i < 10; ++i) dspCycle(&bm, &d);
    CHECK(d.holds == 3 && !shot(&bm).charge_held);  /* refused: not repeated for ever, not claimed */
    d.capacity = 7000;
    for (int i = 0; i < 5; ++i) dspCycle(&bm, &d);
    CHECK(d.restores >= 5);  /* a release is */
    d.refuse = 0;
    dspCycle(&bm, &d);
    const int restores = d.restores;
    dspCycle(&bm, &d);
    CHECK(d.restores == restores && !bm.charge_dirty);

    /* the hold is applied but its answer is lost: still undone later */
    d.capacity = 8500; d.drop = 1;
    dspCycle(&bm, &d);
    CHECK(bm.charge_dirty && !shot(&bm).charge_held);
    d.drop = 0; d.fcc = 0;
    tb710fu_battmgr_set_charge_limit(&bm, 0);
    dspCycle(&bm, &d);
    CHECK(d.fcc == 9000000 && !bm.charge_dirty);
}

static void test_charge_limit_channel_loss_and_shutdown(void)
{
    Tb710fuBattmgr bm;
    uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES];
    Dsp d = {.capacity = 8000, .online = 1, .max = 9000000, .fcc = 9000000};
    tb710fu_battmgr_init(&bm);
    bm.sdp_limit_ua = 900000;
    tb710fu_battmgr_set_charge_limit(&bm, 80);
    dspCycle(&bm, &d);
    CHECK(d.fcc == 0);
    /* the DSP restarts with its own value; in the band the hold comes back */
    tb710fu_battmgr_reset(&bm);
    CHECK(bm.charge_limit == 80 && bm.sdp_limit_ua == 900000 && bm.charge_dirty && !bm.valid);
    d.fcc = 9000000; d.capacity = 7800;
    dspCycle(&bm, &d);
    CHECK(d.fcc == 0 && d.holds == 2);
    /* the DSP kept the hold and the charger went away meanwhile */
    tb710fu_battmgr_reset(&bm);
    d.online = 0;
    dspCycle(&bm, &d);
    CHECK(d.fcc == 9000000);
    d.online = 1; d.capacity = 8000;
    dspCycle(&bm, &d);
    CHECK(d.fcc == 0);
    /* readings missing: a few cycles are ignored, then the hold ends */
    d.blind = 1;
    for (int i = 0; i < 3; ++i) dspCycle(&bm, &d);
    CHECK(d.fcc == 0);
    dspCycle(&bm, &d);
    CHECK(d.fcc == 9000000);
    d.blind = 0;
    dspCycle(&bm, &d);
    CHECK(d.fcc == 0);
    CHECK(tb710fu_battmgr_release_request(&bm, out) == TB710FU_BATTMGR_REQUEST_BYTES);
    CHECK(get32(out + 8) == TB710FU_BATTMGR_OP_BATTERY_SET && get32(out + 16) == 10 && get32(out + 20) == 9000000);
}

static void test_charge_limit_firmware_takes_it_back(void)
{
    Tb710fuBattmgr bm;
    Dsp d = {.capacity = 9000, .online = 1, .max = 9000000, .fcc = 9000000};
    tb710fu_battmgr_init(&bm);
    tb710fu_battmgr_set_charge_limit(&bm, 80);
    for (int i = 0; i < 8; ++i) {
        dspCycle(&bm, &d);
        d.fcc = 9000000;
    }
    CHECK(d.holds == 3);
}

static void test_source_never_raises_input_limit(void)
{
    for (int source = 0; source <= 1; ++source) {
        Tb710fuBattmgr bm;
        tb710fu_battmgr_init(&bm);
        bm.sdp_limit_ua = 900000;
        bm.usb_source = (uint8_t)source;
        bm.usb_detached = (uint8_t)!source;
        tb710fu_battmgr_refresh(&bm, 0);
        for (unsigned guard = 0; guard < 64; ++guard) {
            uint8_t out[24], reply[24];
            if (!tb710fu_battmgr_next(&bm, out)) break;
            const uint32_t op = get32(out + 8), id = get32(out + 16);
            CHECK(op != TB710FU_BATTMGR_OP_USB_SET);
            /* All other SDP conditions agree, but UCSI says no sink. */
            frame(reply, op, id, id == 5 ? 500000 : 1, 0);
            if (tb710fu_battmgr_receive(&bm, reply, 24) == BmCycleDone) break;
        }
        CHECK(bm.cycles_done == 1 && !bm.limit_due && !bm.limit_sets);
    }
}

int main(void)
{
    printf("TB710FU battery codec host test\n");
    test_full_cycle();
    test_cycle_count();
    test_unknown_capacity();
    test_capacity_after_registration();
    test_charge_completion();
    test_charge_type_handover();
    test_usb_diagnostics();
    test_measured_power();
    test_supply_changes();
    test_supply_handover();
    test_retained_input_epoch();
    test_pd_input_and_net_discharge();
    test_error_retention_and_timeout();
    test_notification_and_enable();
    test_subscription_retry_and_fallback();
    test_delivery_without_subscription_reply();
    test_notification_info_is_slow();
    test_ignores_foreign_and_malformed();
    test_input_limit_policy();
    test_configured_sdp();
    test_zero_limit_never_writes();
    test_charge_limit_band();
    test_charge_limit_off_never_writes();
    test_charge_limit_needs_a_way_back();
    test_charge_limit_failures();
    test_charge_limit_channel_loss_and_shutdown();
    test_charge_limit_firmware_takes_it_back();
    test_source_never_raises_input_limit();
    if (failures) {
        printf("result: %d check(s) failed\n", failures);
        return 1;
    }
    printf("result: all checks passed\n");
    return 0;
}
