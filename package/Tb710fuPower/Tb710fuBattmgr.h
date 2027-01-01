/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The battery manager TB710FU's audio DSP runs (PMIC GLINK, channel "PMIC_RTR_ADSP_APPS", protection domain
 * "msm/adsp/charger_pd"): messages start with a 12-byte header (owner, type, opcode); a property read is a request
 * {battery 0, property, 0} answered by {property, value, result}; the DSP also sends notifications when something
 * changed. This is the message codec, the refresh cycle (one request in flight, the next one only when it is
 * answered or the owner's timer gives up on it) and the mapping to what macOS reads from a power source. No I/O,
 * no waits: the owner sends the bytes and feeds back what arrives. Charging itself stays with the DSP firmware;
 * the settings written here are the USB input current limit on a computer's port and the battery's charge current
 * limit (0 to hold the charge at a percentage, its maximum to let go), and each only when it was asked for.
 *
 * Provenance:
 *  - Channel, protection domain and the child node "qcom,battery_charger": this board's live DTB
 *    (/soc/qcom,pmic_glink, .local/input-sources/sm8650-lenovo-tb710fu.dts) and its vendor_dlkm
 *    (qti_battery_charger.ko, modules.load).
 *  - Owner 32778 and the message framing/opcodes: UniXNU-sheng's ShengBattmgr.c, hardware-verified on SM8550
 *    (porting.toml "battery properties after 11 are shifted by one" note), and mainline qcom_battmgr. The mainline
 *    driver (drivers/power/supply/qcom_battmgr.c) sends exactly the same 24-byte property request
 *    {owner, type, opcode, battery 0, property, value} and the same 28-byte notification-enable frame, and its
 *    SM8550 variant is what runs on this board's Linux port; its notification classes (0x80 status, 0x81 information,
 *    0x83 charging state) are used here to decide when the slow fields are re-read.
 *  - Property numbers: this device's own order, read from qti_battery_charger.ko's .BTF enums
 *    battery_property_id and usb_property_id (strings near offsets 113201 and 115649).
 *    sheng's list inserted thermal level / its max / charge current before temperature, shifting 10..21 by one;
 *    here BATT_CHG_CTRL_LIM(10) and BATT_CHG_CTRL_LIM_MAX(11) sit where sheng had thermal level and its max, so
 *    temperature is 12, not 13, and charge counter is 14, not 15. Reading sheng's numbers on this board would
 *    report the charger's current limit as battery temperature.
 *  - TB710FU 470 qti_battery_charger.ko, SHA256
 *    58bd0673d6f341967eeff74a66416be27f48c8018562de25a64ead85e41b956a:
 *    factory_property_id ends at 0x32. 0x18 denotes FG_1_CYCLE_COUNT and
 *    0x2a WLS_TX_CHARGE_STATE. Neither the old cross-device IDs nor the
 *    associated GET opcode are established for this firmware. The real type
 *    is instead USB_GET/11 in this module's usb_property_id. See
 *    docs/TB710FU_CHARGING.md for the two USB type tables and their units.
 *  - Charge limit: Lenovo's own driver for this family (Lenovo-SM8650-Development/kernel_lenovo_sm8650,
 *    qti_battery_charger.c) sets the charge current with BC_BATTERY_STATUS_SET 0x31 on property 10 and takes
 *    property 11, the firmware's maximum, as the unrestricted value. Holding with 0 uA while the tablet runs from
 *    the charger is what the Y700 port does on hardware (chenyuhao0628/legion-y700-gen4-macos, EldenChargeLimit.h,
 *    BSD-2-Clause-Patent). Not Lenovo's property 27 (input suspend): that one drains the battery on the charger.
 */
#ifndef TB710FU_BATTMGR_H
#define TB710FU_BATTMGR_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define TB710FU_BATTMGR_OWNER 32778u  /* the battery manager; 32779 is the USB-C port manager on the same channel */
#define TB710FU_BATTMGR_TYPE_REQUEST 1u
#define TB710FU_BATTMGR_TYPE_NOTIFY 2u
#define TB710FU_BATTMGR_OP_REQUEST_NOTIFICATION 0x04u
#define TB710FU_BATTMGR_OP_NOTIFICATION 0x07u
#define TB710FU_BATTMGR_OP_BATTERY_GET 0x30u
#define TB710FU_BATTMGR_OP_BATTERY_SET 0x31u
#define TB710FU_BATTMGR_OP_USB_GET 0x32u
#define TB710FU_BATTMGR_OP_USB_SET 0x33u
#define TB710FU_BATTMGR_REQUEST_BYTES 24u
#define TB710FU_BATTMGR_ENABLE_BYTES 28u

/* Field positions in native_battery_raw[7]. Reserved slots have opcode zero. */
enum {
    BmStatus, BmPresent, BmCapacity, BmVoltage, BmCurrent, BmTemperature, BmCharge, BmUsbOnline, BmUsbType, BmUsbVoltage,
    BmUsbCurrent, BmTimeToEmpty, BmTimeToFull, BmGauge1Remaining, BmGauge1Full, BmGauge2Remaining, BmGauge2Full, BmFull,
    BmDesign, BmCycles, BmUsbAdapter, BmUsbLimit, BmUsbMax, BmChargeType, BmCtrlLimit, BmRealType, BmCtrlMax,
    BmPdVerified, BmAuthentic, BmSlaveAuthentic, BmInputSuspend, BmUsbVoltageMax, BmFields
};

/* The charge limit: percent, 0 off. Charging resumes this far below it. */
#define TB710FU_CHARGE_LIMIT_MIN 50u
#define TB710FU_CHARGE_LIMIT_MAX 99u
#define TB710FU_CHARGE_RESUME_BELOW 5u
#define TB710FU_CHARGE_MIN_UA 500000  /* a smaller maximum is not a value to go back to */
enum {BmChargeUnset = 0, BmChargeHold = 1, BmChargeRestore = 2};

typedef struct {
    int32_t value[BmFields];
    uint32_t valid;               /* bit per field in the latest refresh */
    uint32_t charge_known;        /* last successful status/USB-online readings survive transient errors */
    uint8_t cursor, in_flight, enabled, slow_due;
    uint8_t usb_changed;          /* the running measurements straddle a supply change */
    uint8_t usb_source;           /* UCSI reports the tablet drives VBUS, independent of USB data role */
    uint8_t usb_detached;         /* a known disconnect conflicts with a positive USB-online reading */
    uint32_t usb_events;          /* USB-family notifications from the battery manager */
    int32_t notify_send_result;   /* last local queue result, independent of any reply */
    uint8_t notify_attempts, notify_reply_type, notify_last_code;
    uint32_t cycles_done, responses, notifications, errors, timeouts, ignored;
    uint32_t refresh_wanted;      /* a notification asked for a new cycle while one ran */
    int last_timeout;             /* the field the last timeout skipped, -1 none */
    /* A nonzero session enables automatic USB2 SDP budgeting. Explicit
     * usb-sdp-ma instead uses the existing manual policy (0 disables both). */
    uint32_t usb_session, sample_session;
    uint32_t sdp_limit_ua;
    int32_t limit_port;
    uint32_t limit_due, limit_in_flight, limit_tries, limit_sets;
    int32_t limit_result;
    /* the charge limit: the percentage; whether the battery is to be held; the write due, the one in flight and the
     * last one the firmware accepted (BmCharge*); a hold may be in force and has to be undone; the value to go back
     * to; hold writes since the last plug, limit change or release; cycles without the needed readings */
    uint32_t charge_limit;
    uint8_t charge_hold, charge_due, charge_in_flight, charge_applied, charge_dirty, charge_tries, charge_blind;
    int32_t charge_max_ua, charge_result;
    uint32_t charge_sets;
} Tb710fuBattmgr;

/* Tb710fuUsbInputStatus. A zero current reply is distinct from a missing
 * field, but neither establishes the instantaneous power on this board. */
enum {
    BmInputUnknown = 0, BmInputOffline = 1, BmInputSource = 2, BmInputNoVoltage = 3,
    BmInputNoCurrent = 4, BmInputZeroCurrent = 5, BmInputMeasured = 6
};

/* What a power source shows. Temperatures are hundredths of a degree Celsius, as the firmware reports them. The
 * charge comes from BATT_CAPACITY. Firmware reports discharge positive, macOS charge positive. */
typedef struct {
    int present, external, charging, fully_charged, critical;
    int percent;                  /* 0..100 */
    int charge_known;             /* percent comes from a reading, not a default */
    int external_known, status_known; /* unknown charger state must not publish a disconnect */
    int voltage_mv, current_ma;   /* current: positive while the battery takes charge */
    int temperature, temperature_valid;  /* valid: a reading in the range a battery can have */
    int raw_mah, full_mah, design_mah, cycles, cycles_valid; /* raw_mah: -1 unknown, 0 measured empty */
    int time_to_empty_min, time_to_full_min;  /* -1 unknown */
    int remaining_min; /* minutes for the active direction, -1 unknown */
    int adapter_type;             /* POWER_SUPPLY_USB_TYPE, 0 unknown */
    int usb_real_type;            /* USB_REAL_TYPE incl. HVDCP, 0 unknown */
    int usb_max_uv;               /* USB_VOLT_MAX, -1 unavailable, independent of USB_CURR_MAX */
    int adapter_mv, adapter_ma;
    int usb_input_status;
    int battery_power_valid, usb_power_valid; /* fresh operands for each measurement */
    int usb_limit_ua, usb_max_ua, source_watts, pd_verified, input_suspended; /* -1 unavailable */
    int ctrl_limit_ua;            /* BATT_CHG_CTRL_LIM, the charger's charge current limit, 0 unknown */
    int charge_held;              /* on the charger, kept at the charge limit */
    int charge_type; /* BATTERY_GET/3 raw mode for this supply, -1 if unavailable */
} Tb710fuBatterySnapshot;

enum {BmIgnored = 0, BmAnswer = 1, BmCycleDone = 2, BmNotified = 3, BmEnabled = 4};

void tb710fu_battmgr_init(Tb710fuBattmgr *b);
/* The channel went away: forget the readings, keep the settings and that a hold may still be in force. */
void tb710fu_battmgr_reset(Tb710fuBattmgr *b);
/* Sets the charge limit in percent, 0 for none; returns 0, or -1 for a value outside the range. The next cycle
 * applies it: start one. */
int tb710fu_battmgr_set_charge_limit(Tb710fuBattmgr *b, uint32_t percent);
/* The request that ends a hold at once (before a restart or power off), 0 when none is in force. */
uint32_t tb710fu_battmgr_release_request(Tb710fuBattmgr *b, uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES]);
void tb710fu_battmgr_usb_session(Tb710fuBattmgr *b, uint32_t session);
/* Invoke once on channel up and from the existing minute timer. Only a
 * known queue refusal permits a second attempt. The owner records the
 * synchronous send result before processing any incoming messages. */
uint32_t tb710fu_battmgr_enable_request(Tb710fuBattmgr *b, uint8_t out[TB710FU_BATTMGR_ENABLE_BYTES]);
/* Starts a refresh cycle (no effect while one runs: it is remembered and runs after). slow: also the fields that
 * hardly change. */
void tb710fu_battmgr_refresh(Tb710fuBattmgr *b, int slow);
/* Connector or USB-family indication. Never combine the old voltage
 * with a new adapter type or current during a supply handover. */
void tb710fu_battmgr_usb_changed(Tb710fuBattmgr *b);
/* The next request: a due input or charge current limit, or the running cycle's next field; 0 when nothing is to be sent now
 * (one in flight, or nothing due). */
uint32_t tb710fu_battmgr_next(Tb710fuBattmgr *b, uint8_t out[TB710FU_BATTMGR_REQUEST_BYTES]);
/* The owner's request timer ran out: the field is skipped (a limit set counts as tried). */
void tb710fu_battmgr_timeout(Tb710fuBattmgr *b);
/* A message from the channel; returns one of the Bm* results. */
int tb710fu_battmgr_receive(Tb710fuBattmgr *b, const uint8_t *data, uint32_t length);
/* The power source values from the fields read so far. */
void tb710fu_battmgr_snapshot(const Tb710fuBattmgr *b, Tb710fuBatterySnapshot *s);

#ifdef __cplusplus
}
#endif
#endif
