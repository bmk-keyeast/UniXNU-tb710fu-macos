/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* See Tb710fuHid.h for the layouts this implements. */

#include "Tb710fuHid.h"

#include <string.h>

#define HID_USAGE_PAGE          0x05u
#define HID_USAGE               0x09u
#define HID_COLLECTION          0xA1u
#define HID_END_COLLECTION      0xC0u
#define HID_LOGICAL_MIN         0x15u
#define HID_LOGICAL_MAX         0x25u /* or 0x26 with two bytes */
#define HID_REPORT_SIZE         0x75u
#define HID_REPORT_COUNT        0x95u
#define HID_INPUT               0x81u

#define HID_PAGE_DIGITIZER      0x0Du
#define HID_PAGE_DESKTOP        0x01u
#define HID_PAGE_CONSUMER       0x0Cu

#define DIGITIZER_TOUCH_SCREEN  0x04u
#define DIGITIZER_FINGER        0x22u
#define DIGITIZER_TIP_SWITCH    0x42u
#define DIGITIZER_TOUCH_VALID   0x47u
#define DIGITIZER_CONTACT_ID    0x51u
#define DIGITIZER_CONTACT_COUNT 0x54u
#define DESKTOP_X               0x30u
#define DESKTOP_Y               0x31u
#define DESKTOP_KEYBOARD        0x06u
#define CONSUMER_CONTROL        0x01u
#define CONSUMER_POWER          0x30u
#define CONSUMER_VOLUME_UP      0xE9u
#define CONSUMER_VOLUME_DOWN    0xEAu
#define CONSUMER_MUTE           0xE2u
#define CONSUMER_BRIGHTNESS_UP  0x6Fu
#define CONSUMER_BRIGHTNESS_DOWN 0x70u

#define INPUT_DATA_VAR_ABS      0x02u
#define INPUT_CONST_VAR_ABS     0x03u

/* Native macOS 27.3 ten-finger Touch Screen collection (matches UniXNU
 * NativeHidInput.cpp): Tip Switch (0x42), Touch Valid / Confidence (0x47),
 * Contact Identifier (0x51), normalized X/Y (0..32767), trailing Contact Count
 * (0x54). Without Touch Valid=1, IOHIDEventDriver treats contacts as palm. */
#define FINGER_COLLECTION                                                        \
    HID_USAGE, DIGITIZER_FINGER,                                                 \
    HID_COLLECTION, 0x02,                     /* Logical */                      \
      HID_USAGE, DIGITIZER_TIP_SWITCH,                                           \
      HID_LOGICAL_MIN, 0x00,                                                     \
      HID_LOGICAL_MAX, 0x01,                                                     \
      HID_REPORT_SIZE, 1,                                                        \
      HID_REPORT_COUNT, 1,                                                       \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE, DIGITIZER_TOUCH_VALID,                                          \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_REPORT_SIZE, 6,                                                        \
      HID_REPORT_COUNT, 1,                                                       \
      HID_INPUT, INPUT_CONST_VAR_ABS,                                            \
      HID_USAGE, DIGITIZER_CONTACT_ID,                                           \
      HID_REPORT_SIZE, 8,                                                        \
      HID_REPORT_COUNT, 1,                                                       \
      HID_LOGICAL_MIN, 0x00,                                                     \
      0x26, 0xFF, 0x00,                       /* Logical Maximum 255 */          \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE_PAGE, HID_PAGE_DESKTOP,                                          \
      HID_USAGE, DESKTOP_X,                                                      \
      HID_LOGICAL_MIN, 0x00,                                                     \
      0x26, 0xFF, 0x7F,                       /* Logical Maximum 32767 */        \
      HID_REPORT_SIZE, 16,                                                       \
      HID_REPORT_COUNT, 1,                                                       \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE, DESKTOP_Y,                                                      \
      HID_INPUT, INPUT_DATA_VAR_ABS,                                             \
      HID_USAGE_PAGE, HID_PAGE_DIGITIZER,                                        \
    HID_END_COLLECTION

const uint8_t tb710fu_hid_touch_descriptor[] = {
    HID_USAGE_PAGE, HID_PAGE_DIGITIZER,
    HID_USAGE, DIGITIZER_TOUCH_SCREEN,
    HID_COLLECTION, 0x01,                        /* Application */
    0x85, TB710FU_HID_TOUCH_REPORT_ID,           /* Report ID 3 */

    FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION,
    FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION, FINGER_COLLECTION,
    FINGER_COLLECTION, FINGER_COLLECTION,

    HID_USAGE, DIGITIZER_CONTACT_COUNT,
    HID_REPORT_SIZE, 8,
    HID_REPORT_COUNT, 1,
    HID_LOGICAL_MIN, 0x00,
    0x26, 0xFF, 0x00,                            /* Logical Maximum 255 */
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_END_COLLECTION,
};
const uint8_t tb710fu_hid_keys_descriptor[] = {
    /* Primary usage must be Keyboard (1,6): on 26C5035r the only personality
     * declaring (0x0C,0x01) is "Peppy Touch Display" gated on Transport=FIFO.
     * "HID Keyboard Driver" matches (1,6) and handles Consumer-page media keys. */
    HID_USAGE_PAGE, HID_PAGE_DESKTOP,
    HID_USAGE, DESKTOP_KEYBOARD,
    HID_COLLECTION, 0x01,                        /* Application */
    HID_USAGE_PAGE, HID_PAGE_CONSUMER,
    HID_USAGE, CONSUMER_CONTROL,
    HID_COLLECTION, 0x02,                        /* Logical */
    HID_USAGE, CONSUMER_POWER,
    HID_USAGE, CONSUMER_VOLUME_UP,
    HID_USAGE, CONSUMER_VOLUME_DOWN,
    HID_LOGICAL_MIN, 0x00,
    HID_LOGICAL_MAX, 0x01,
    HID_REPORT_SIZE, 1,
    HID_REPORT_COUNT, 3,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_REPORT_SIZE, 5,
    HID_REPORT_COUNT, 1,
    HID_INPUT, INPUT_CONST_VAR_ABS,
    HID_END_COLLECTION,                          /* Logical, consumer */
    HID_END_COLLECTION,
};

const uint8_t tb710fu_hid_keyboard_descriptor[] = {
    /* Standard USB boot keyboard for the Pogo cover: 8-bit modifier bitmap,
     * one reserved byte, six key usages, followed by five Consumer-page media
     * bits plus three constant padding bits (1 extra input byte, report stays
     * free of Report IDs).  The LED output report is part of the boot keyboard
     * descriptor and is required for macOS to send Caps Lock feedback; the
     * probe forwards bit 1 to the Pogo firmware so the physical Caps Lock
     * indicator follows the system lock state. */
    HID_USAGE_PAGE, HID_PAGE_DESKTOP,
    HID_USAGE, DESKTOP_KEYBOARD,
    HID_COLLECTION, 0x01u,                       /* Application */
    HID_USAGE_PAGE, 0x07u,                       /* Keyboard/Keypad */
    0x19u, 0xE0u,                                /* Usage Minimum (Left Control) */
    0x29u, 0xE7u,                                /* Usage Maximum (Right GUI) */
    HID_LOGICAL_MIN, 0x00u,
    HID_LOGICAL_MAX, 0x01u,
    HID_REPORT_SIZE, 1u,
    HID_REPORT_COUNT, 8u,
    HID_INPUT, INPUT_DATA_VAR_ABS,               /* Modifier byte */
    HID_REPORT_COUNT, 1u,
    HID_REPORT_SIZE, 8u,
    HID_INPUT, 0x01u,                            /* Constant reserved byte */
    HID_REPORT_COUNT, 6u,
    HID_REPORT_SIZE, 8u,
    HID_LOGICAL_MIN, 0x00u,
    0x26u, 0xFFu, 0x00u,                         /* Logical Maximum 255 */
    HID_USAGE_PAGE, 0x07u,
    0x19u, 0x00u,                                /* Usage Minimum 0 */
    0x2Au, 0xFFu, 0x00u,                         /* Usage Maximum 255 */
    HID_INPUT, 0x00u,                            /* Input (Data, Array) */
    HID_USAGE_PAGE, HID_PAGE_CONSUMER,
    HID_USAGE, CONSUMER_CONTROL,
    HID_COLLECTION, 0x02u,                       /* Logical: Consumer Control */
    HID_USAGE, CONSUMER_MUTE,                    /* 0xE2 */
    HID_USAGE, CONSUMER_VOLUME_UP,               /* 0xE9 */
    HID_USAGE, CONSUMER_VOLUME_DOWN,             /* 0xEA */
    HID_USAGE, CONSUMER_BRIGHTNESS_UP,           /* 0x6F */
    HID_USAGE, CONSUMER_BRIGHTNESS_DOWN,         /* 0x70 */
    HID_LOGICAL_MIN, 0x00u,
    HID_LOGICAL_MAX, 0x01u,
    HID_REPORT_SIZE, 1u,
    HID_REPORT_COUNT, 5u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_REPORT_COUNT, 1u,
    HID_REPORT_SIZE, 3u,
    HID_INPUT, INPUT_CONST_VAR_ABS,              /* 3-bit constant padding */
    HID_END_COLLECTION,
    HID_USAGE_PAGE, 0x08u,                       /* LEDs */
    0x19u, 0x01u,                                /* Usage Minimum (Num Lock) */
    0x29u, 0x05u,                                /* Usage Maximum (Kana) */
    HID_LOGICAL_MIN, 0x00u,
    HID_LOGICAL_MAX, 0x01u,
    HID_REPORT_COUNT, 5u,
    HID_REPORT_SIZE, 1u,
    0x91u, INPUT_DATA_VAR_ABS,                   /* Output (Data, Var, Abs) */
    HID_REPORT_COUNT, 1u,
    HID_REPORT_SIZE, 3u,
    0x91u, INPUT_CONST_VAR_ABS,                  /* Output (Const, Var, Abs) */
    HID_END_COLLECTION,
};

const uint8_t tb710fu_hid_pointer_descriptor[] = {
    /* Absolute desktop pointer (Mouse 0x01/0x02): left button (1 bit) + 7 pad +
     * absolute X/Y (16-bit each, 0..32767) = 5 bytes, no Report ID. Matches
     * AppleUserHIDDrivers Mouse/Pointer personality on macOS 27.3. */
    HID_USAGE_PAGE, HID_PAGE_DESKTOP,
    HID_USAGE, 0x02u,                            /* Mouse */
    HID_COLLECTION, 0x01u,                       /* Application */
    HID_USAGE, 0x01u,                            /* Pointer */
    HID_COLLECTION, 0x00u,                       /* Physical */
    HID_USAGE_PAGE, 0x09u,                       /* Button */
    HID_USAGE, 0x01u,                            /* Button 1 (Left) */
    HID_LOGICAL_MIN, 0x00u,
    HID_LOGICAL_MAX, 0x01u,
    HID_REPORT_SIZE, 1u,
    HID_REPORT_COUNT, 1u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_REPORT_SIZE, 7u,
    HID_REPORT_COUNT, 1u,
    HID_INPUT, INPUT_CONST_VAR_ABS,
    HID_USAGE_PAGE, HID_PAGE_DESKTOP,
    HID_USAGE, DESKTOP_X,
    HID_USAGE, DESKTOP_Y,
    HID_LOGICAL_MIN, 0x00u,
    0x26u, 0xFFu, 0x7Fu,                         /* Logical Maximum 32767 */
    HID_REPORT_SIZE, 16u,
    HID_REPORT_COUNT, 2u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_END_COLLECTION,
    HID_END_COLLECTION,
};

const uint8_t tb710fu_hid_pen_descriptor[] = {
    /* Active Stylus Digitizer (0x0D/0x02 Pen -> 0x20 Stylus), Report ID 4, 9-byte payload:
     * byte 0: Tip(0x42), Barrel(0x44), SecBarrel(0x5A), Invert(0x3C), InRange(0x32), Button 1, Z, pad
     * bytes 1-2: X (0..32000, physical 0..2735 in 0.1mm)
     * bytes 3-4: Y (0..20000, physical 0..1710 in 0.1mm)
     * bytes 5-6: Tip Pressure (0x30, 0..8191)
     * byte 7: X Tilt (0x3D, -60..60 deg)
     * byte 8: Y Tilt (0x3E, -60..60 deg) */
    HID_USAGE_PAGE, HID_PAGE_DIGITIZER,
    HID_USAGE, 0x02u,                            /* Pen */
    HID_COLLECTION, 0x01u,                       /* Application */
    0x85u, TB710FU_HID_PEN_REPORT_ID,            /* Report ID 4 */
    HID_USAGE, 0x20u,                            /* Stylus */
    HID_COLLECTION, 0x00u,                       /* Physical */
    HID_USAGE, 0x42u,                            /* Tip Switch */
    HID_USAGE, 0x44u,                            /* Barrel Switch */
    HID_USAGE, 0x5Au,                            /* Secondary Barrel Switch */
    HID_USAGE, 0x3Cu,                            /* Invert */
    HID_USAGE, 0x32u,                            /* In Range */
    HID_LOGICAL_MIN, 0x00u,
    HID_LOGICAL_MAX, 0x01u,
    HID_REPORT_SIZE, 1u,
    HID_REPORT_COUNT, 5u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    /* Apple's public IOHIDFamily/IOHIDEventDriver.cpp maps Button 1 to
     * the same mask bit as a native tip press. Keep it on this stylus,
     * in the same report. WindowServer behavior on 26C5035r is unverified. */
    HID_USAGE_PAGE, 0x09u,                       /* Button */
    HID_USAGE, 0x01u,                            /* Button 1 */
    HID_REPORT_COUNT, 1u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    /* One absolute hover bit. The digitizer marks Position on a change
     * in X, Y or Z. Keep a stationary landing observable without offsetting
     * X/Y or imposing a minimum pressure. No distance units are assumed. */
    HID_USAGE_PAGE, HID_PAGE_DESKTOP,
    HID_USAGE, 0x32u,                            /* Z: surface 0, above 1 */
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_INPUT, INPUT_CONST_VAR_ABS,
    0x55u, 0x0Eu,                                /* Unit Exponent (-2: 0.1 mm) */
    0x65u, 0x11u,                                /* Unit (cm) */
    HID_USAGE, DESKTOP_X,
    HID_LOGICAL_MIN, 0x00u,
    0x26u, 0x00u, 0x7Du,                         /* Logical Maximum 32000 */
    0x35u, 0x00u,                                /* Physical Minimum 0 */
    0x46u, 0xAFu, 0x0Au,                         /* Physical Maximum 2735 (273.5 mm) */
    HID_REPORT_SIZE, 16u,
    HID_REPORT_COUNT, 1u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_USAGE, DESKTOP_Y,
    0x26u, 0x20u, 0x4Eu,                         /* Logical Maximum 20000 */
    0x46u, 0xAEu, 0x06u,                         /* Physical Maximum 1710 (171.0 mm) */
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_USAGE_PAGE, HID_PAGE_DIGITIZER,
    0x55u, 0x00u,                                /* Unit Exponent (0) */
    0x65u, 0x00u,                                /* Unit (None) */
    HID_USAGE, 0x30u,                            /* Tip Pressure */
    0x26u, 0xFFu, 0x1Fu,                         /* Logical Maximum 8191 */
    0x45u, 0x00u,                                /* Physical Maximum 0 */
    HID_REPORT_SIZE, 16u,
    HID_REPORT_COUNT, 1u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_USAGE, 0x3Du,                            /* X Tilt */
    HID_USAGE, 0x3Eu,                            /* Y Tilt */
    0x15u, 0xC4u,                                /* Logical Minimum -60 */
    0x25u, 0x3Cu,                                /* Logical Maximum 60 */
    0x35u, 0xC4u,                                /* Physical Minimum -60 */
    0x45u, 0x3Cu,                                /* Physical Maximum 60 */
    0x65u, 0x14u,                                /* Unit (Degrees) */
    HID_REPORT_SIZE, 8u,
    HID_REPORT_COUNT, 2u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_END_COLLECTION,
    HID_END_COLLECTION,
};

const uint8_t tb710fu_hid_pogo_mouse_descriptor[] = {
    /* Relative Mouse + Wheel + Pan for Pogo Touchpad (5 bytes, no Report ID):
     * byte 0: Left(bit0), Right(bit1), 6 pad
     * byte 1: rel X (-127..127)
     * byte 2: rel Y (-127..127)
     * byte 3: rel Wheel (-127..127)
     * byte 4: rel AC Pan (-127..127) */
    HID_USAGE_PAGE, HID_PAGE_DESKTOP,
    HID_USAGE, 0x02u,                            /* Mouse */
    HID_COLLECTION, 0x01u,                       /* Application */
    HID_USAGE, 0x01u,                            /* Pointer */
    HID_COLLECTION, 0x00u,                       /* Physical */
    HID_USAGE_PAGE, 0x09u,                       /* Button */
    0x19u, 0x01u,                                /* Usage Minimum (Button 1) */
    0x29u, 0x02u,                                /* Usage Maximum (Button 2) */
    HID_LOGICAL_MIN, 0x00u,
    HID_LOGICAL_MAX, 0x01u,
    HID_REPORT_SIZE, 1u,
    HID_REPORT_COUNT, 2u,
    HID_INPUT, INPUT_DATA_VAR_ABS,
    HID_REPORT_SIZE, 6u,
    HID_REPORT_COUNT, 1u,
    HID_INPUT, INPUT_CONST_VAR_ABS,
    HID_USAGE_PAGE, HID_PAGE_DESKTOP,
    HID_USAGE, DESKTOP_X,
    HID_USAGE, DESKTOP_Y,
    HID_USAGE, 0x38u,                            /* Wheel */
    0x15u, 0x81u,                                /* Logical Minimum -127 */
    0x25u, 0x7Fu,                                /* Logical Maximum 127 */
    HID_REPORT_SIZE, 8u,
    HID_REPORT_COUNT, 3u,
    HID_INPUT, 0x06u,                            /* Data, Var, Rel */
    HID_USAGE_PAGE, 0x0cu,                       /* Consumer */
    0x0au, 0x38u, 0x02u,                         /* AC Pan */
    HID_REPORT_COUNT, 1u,
    HID_INPUT, 0x06u,                            /* Data, Var, Rel */
    HID_END_COLLECTION,
    HID_END_COLLECTION,
};
const unsigned tb710fu_hid_touch_descriptor_bytes =
    (unsigned)(sizeof(tb710fu_hid_touch_descriptor) / sizeof(tb710fu_hid_touch_descriptor[0]));
const unsigned tb710fu_hid_keys_descriptor_bytes =
    (unsigned)(sizeof(tb710fu_hid_keys_descriptor) / sizeof(tb710fu_hid_keys_descriptor[0]));
const unsigned tb710fu_hid_keyboard_descriptor_bytes =
    (unsigned)(sizeof(tb710fu_hid_keyboard_descriptor) / sizeof(tb710fu_hid_keyboard_descriptor[0]));
const unsigned tb710fu_hid_pointer_descriptor_bytes =
    (unsigned)(sizeof(tb710fu_hid_pointer_descriptor) / sizeof(tb710fu_hid_pointer_descriptor[0]));
const unsigned tb710fu_hid_pen_descriptor_bytes =
    (unsigned)(sizeof(tb710fu_hid_pen_descriptor) / sizeof(tb710fu_hid_pen_descriptor[0]));
const unsigned tb710fu_hid_pogo_mouse_descriptor_bytes =
    (unsigned)(sizeof(tb710fu_hid_pogo_mouse_descriptor) / sizeof(tb710fu_hid_pogo_mouse_descriptor[0]));

/* ---- report writers ---- */

/* The descriptor pads the two switch bits to a byte. Each contact then
 * has a byte-aligned ID and two little-endian 16-bit coordinates. Write
 * only the supplied contacts. The zeroed tail represents unused slots. */
enum { touch_slot_bytes = 6u };
_Static_assert(1u + touch_slot_bytes * TB710FU_HID_TOUCH_MAX_CONTACTS ==
               TB710FU_HID_TOUCH_PAYLOAD_BYTES, "touch slots plus contact count");
_Static_assert(1u + TB710FU_HID_TOUCH_PAYLOAD_BYTES == TB710FU_HID_TOUCH_BYTES,
               "touch report ID plus payload");

unsigned tb710fu_hid_touch_report(const struct tb710fu_hid_contact *contacts, unsigned count,
                                  uint8_t *report, size_t bytes)
{
    unsigned i;
    if (!report || bytes < TB710FU_HID_TOUCH_BYTES) return 0;
    if (count > TB710FU_HID_TOUCH_MAX_CONTACTS || (count && !contacts)) return 0;
    memset(report, 0, bytes);
    report[0] = TB710FU_HID_TOUCH_REPORT_ID;
    for (i = 0u; i < count; ++i) {
        const struct tb710fu_hid_contact *contact = &contacts[i];
        uint8_t *slot = report + 1u + i * touch_slot_bytes;
        uint16_t x, y;
        if (contact->id == 0u && !contact->active) continue;
        x = contact->x > TB710FU_HID_TOUCH_NORM_MAX ? TB710FU_HID_TOUCH_NORM_MAX : contact->x;
        y = contact->y > TB710FU_HID_TOUCH_NORM_MAX ? TB710FU_HID_TOUCH_NORM_MAX : contact->y;
        slot[0] = contact->active == TB710FU_TOUCH_CANCELLED ? 0u :
                  (contact->active ? 0x03u : 0x02u); /* TipSwitch, TouchValid */
        slot[1] = contact->id;
        slot[2] = (uint8_t)x;
        slot[3] = (uint8_t)(x >> 8);
        slot[4] = (uint8_t)y;
        slot[5] = (uint8_t)(y >> 8);
    }
    report[TB710FU_HID_TOUCH_BYTES - 1u] = (uint8_t)count;
    return TB710FU_HID_TOUCH_BYTES;
}

unsigned tb710fu_hid_key_report(unsigned keys, uint8_t *report, size_t bytes)
{
    if (!report || bytes < TB710FU_HID_KEY_BYTES) return 0;
    report[0] = (uint8_t)(keys & 0x7u);
    return TB710FU_HID_KEY_BYTES;
}

unsigned tb710fu_hid_pointer_report(int down, uint16_t x, uint16_t y,
                                    uint8_t *report, size_t bytes)
{
    if (!report || bytes < TB710FU_HID_POINTER_BYTES) return 0;
    if (x > TB710FU_HID_POINTER_MAX) x = TB710FU_HID_POINTER_MAX;
    if (y > TB710FU_HID_POINTER_MAX) y = TB710FU_HID_POINTER_MAX;
    report[0] = down ? 1u : 0u;
    report[1] = (uint8_t)(x & 0xFFu);
    report[2] = (uint8_t)(x >> 8);
    report[3] = (uint8_t)(y & 0xFFu);
    report[4] = (uint8_t)(y >> 8);
    return TB710FU_HID_POINTER_BYTES;
}

#define PEN_TIP (1u << 0)
#define PEN_RANGE (1u << 4)
#define PEN_PRIMARY (1u << 5)
#define PEN_ABOVE (1u << 6)

unsigned tb710fu_hid_pen_report(int in_range, int tip, int barrel1, int barrel2,
                                uint16_t x, uint16_t y, uint16_t pressure,
                                int8_t tilt_x, int8_t tilt_y,
                                uint8_t *report, size_t bytes)
{
    uint8_t flags = 0u;

    if (!report || bytes < TB710FU_HID_PEN_BYTES) return 0;
    if (x > 32000u) x = 32000u;
    if (y > 20000u) y = 20000u;
    if (pressure > 8191u) pressure = 8191u;
    if (tilt_x > 60) tilt_x = 60;
    if (tilt_x < -60) tilt_x = -60;
    if (tilt_y > 60) tilt_y = 60;
    if (tilt_y < -60) tilt_y = -60;

    if (tip) flags |= PEN_TIP;
    if (barrel1) flags |= (1u << 1);
    if (barrel2) flags |= (1u << 2);
    if (in_range) flags |= PEN_RANGE | (tip ? PEN_PRIMARY : PEN_ABOVE);

    report[0] = TB710FU_HID_PEN_REPORT_ID;
    report[1] = flags;
    report[2] = (uint8_t)(x & 0xFFu);
    report[3] = (uint8_t)(x >> 8);
    report[4] = (uint8_t)(y & 0xFFu);
    report[5] = (uint8_t)(y >> 8);
    report[6] = (uint8_t)(pressure & 0xFFu);
    report[7] = (uint8_t)(pressure >> 8);
    report[8] = (uint8_t)tilt_x;
    report[9] = (uint8_t)tilt_y;
    return TB710FU_HID_PEN_BYTES;
}

/* The desktop cancels a click pair on a short first drag, even when both
 * downs coincide. Stabilize both contacts, not just the second landing.
 * Ten units equal one physical pixel. Leave pressure, Z and switches alone. */
enum {
    PEN_TAP_DRIFT = 144,      /* 1.23 mm */
    PEN_TAP_RETURN = 288,     /* 2.46 mm */
    PEN_HOVER_ESCAPE = 416,   /* 3.56 mm */
    PEN_DRAG_EXACT = 768,
    PEN_TAP_NS = 180000000
};
static int pen_near(uint16_t x, uint16_t y, uint16_t x0, uint16_t y0, int radius)
{
    const int dx = (int)x - x0, dy = (int)y - y0;
    return dx >= -radius && dx <= radius && dy >= -radius && dy <= radius &&
           dx * dx + dy * dy <= radius * radius;
}

/* A second contact may turn into a drag back towards the first. Preserve
 * its direction and shed the landing offset continuously. The fade spans
 * more than twice the largest offset, so it cannot reverse axial travel. */
static uint16_t pen_drag_axis(int raw, int offset, int remaining, int maximum)
{
    const int pos = raw + offset * remaining / (PEN_DRAG_EXACT - PEN_TAP_DRIFT);
    return (uint16_t)(pos < 0 ? 0 : pos > maximum ? maximum : pos);
}

enum tb710fu_pen_motion_result
tb710fu_hid_pen_position(struct tb710fu_pen_motion *m, uint8_t *r,
                          uint64_t now, int interrupted, int ink)
{
    uint16_t x = (uint16_t)(r[2] | (unsigned)r[3] << 8);
    uint16_t y = (uint16_t)(r[4] | (unsigned)r[5] << 8);
    const int down = (r[1] & PEN_TIP) != 0;
    const int plain = !interrupted && !(r[1] & 0x0eu);
    enum tb710fu_pen_motion_result result = TB_PEN_NONE;
    if (!m->held) m->ink = (uint8_t)!!ink;
    if (m->pressed_ns) {
        if (!plain || m->ink || now < m->pressed_ns)
            result = TB_PEN_INTERRUPTED;
        else if (m->held && now - m->pressed_ns > PEN_TAP_NS)
            result = TB_PEN_LONG;
        else if (!m->held && now - m->pressed_ns > 500000000ull)
            result = TB_PEN_EXPIRED;
        if (result != TB_PEN_NONE) m->pressed_ns = 0;
    }
    if (m->held && !down) {
        /* The first hover can already be far from the last contact. */
        x = m->last_x;
        y = m->last_y;
        if (m->repeat) m->pressed_ns = 0;
        m->repeat = 0;
    } else if (m->held) {
        if (m->pressed_ns && !pen_near(x, y, m->start_x, m->start_y, PEN_TAP_DRIFT)) {
            result = TB_PEN_MOVED;
            m->pressed_ns = 0;
        }
        if (m->pressed_ns) {
            x = m->last_x;
            y = m->last_y;
        } else if (m->repeat && plain && result != TB_PEN_INTERRUPTED) {
            int dx = (int)x - m->start_x, dy = (int)y - m->start_y;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            int d = dx > dy ? dx : dy;
            if (d >= PEN_DRAG_EXACT) {
                m->repeat = 0;
            } else {
                if (d < PEN_TAP_DRIFT) d = PEN_TAP_DRIFT;
                x = pen_drag_axis(x, m->offset_x, PEN_DRAG_EXACT - d, 32000);
                y = pen_drag_axis(y, m->offset_y, PEN_DRAG_EXACT - d, 20000);
            }
        } else {
            m->repeat = 0;
        }
    } else if (r[1] & PEN_RANGE) {
        const uint16_t ax = m->start_x, ay = m->start_y;
        if (down) {
            m->start_x = x;
            m->start_y = y;
            if (m->pressed_ns) {
                if (pen_near(x, y, ax, ay, PEN_TAP_RETURN)) {
                    m->repeat = 1;
                    m->offset_x = (int16_t)((int)ax - x);
                    m->offset_y = (int16_t)((int)ay - y);
                    result = TB_PEN_ALIGNED;
                    x = ax;
                    y = ay;
                } else {
                    result = TB_PEN_FAR;
                }
            }
            m->pressed_ns = plain && !m->ink ? now : 0;
        } else if (m->pressed_ns) {
            if (pen_near(x, y, ax, ay, PEN_HOVER_ESCAPE)) {
                x = ax;
                y = ay;
            } else {
                m->pressed_ns = 0;
                result = TB_PEN_HOVER;
            }
        }
    } else {
        x = m->last_x;
        y = m->last_y;
    }
    m->held = (uint8_t)down;
    m->last_x = x;
    m->last_y = y;
    r[2] = (uint8_t)x;
    r[3] = (uint8_t)(x >> 8);
    r[4] = (uint8_t)y;
    r[5] = (uint8_t)(y >> 8);
    return result;
}

/* A stationary report with changing force/tilt can still produce a
 * dragged event. During the short desktop click window keep the original
 * press and all threshold crossings. The next real sample after timeout
 * or movement is re-evaluated against the last *sent* sample, even when
 * its raw fields are identical to a previously skipped report. */
int tb710fu_hid_pen_quiet(const struct tb710fu_pen_motion *m,
                         const struct tb710fu_pen_delivery *state,
                         const uint8_t *r, uint64_t now, int published)
{
    if (!m || !state || !r || m->ink || !m->held || !m->pressed_ns ||
        now < m->pressed_ns || now - m->pressed_ns > PEN_TAP_NS ||
        state->pending_up || published != 5 ||
        r[0] != TB710FU_HID_PEN_REPORT_ID || state->last[0] != r[0] ||
        r[1] != (PEN_TIP | PEN_RANGE | PEN_PRIMARY) || state->last[1] != r[1])
        return 0;
    const unsigned before = state->last[6] | ((unsigned)state->last[7] << 8);
    const unsigned after = r[6] | ((unsigned)r[7] << 8);
    if (before > 8191 || after > 8191 ||
        before * 100u < 8191u * 5u || after * 100u < 8191u * 5u)
        return 0;
    const uint16_t x = (uint16_t)(r[2] | (unsigned)r[3] << 8);
    const uint16_t y = (uint16_t)(r[4] | (unsigned)r[5] << 8);
    return pen_near(x, y, m->start_x, m->start_y, PEN_TAP_DRIFT);
}

int tb710fu_hid_pen_deliver(struct tb710fu_pen_delivery *state, const uint8_t *report,
                            int synthetic, tb710fu_pen_writer write_pen, void *ctx)
{
    if (!state || !report || !write_pen || report[0] != TB710FU_HID_PEN_REPORT_ID) return 0;
    /* If this sample still shows the switch up, the sample itself can
     * complete the release. Otherwise deliver the missing edge before
     * deduplication, at the last accepted location. Never replay a press. */
    if (state->pending_up & report[1]) {
        uint8_t release[TB710FU_HID_PEN_BYTES];
        memcpy(release, state->last, sizeof(release));
        release[1] &= (uint8_t)~state->pending_up;
        /* pending_up tracks only the three physical switches. Button 1
         * follows the tip even when a rejected edge needs recovery. */
        if (!(release[1] & PEN_TIP)) {
            release[1] = (uint8_t)(release[1] & ~PEN_PRIMARY);
            if (release[1] & PEN_RANGE) release[1] |= PEN_ABOVE;
            release[6] = release[7] = 0u;
        }
        if (!write_pen(ctx, release, 1)) goto rejected;
        memcpy(state->last, release, sizeof(release));
        state->pending_up = 0u;
    }
    if (!memcmp(state->last, report, sizeof(state->last))) return 1;
    if (!write_pen(ctx, report, synthetic)) goto rejected;
    memcpy(state->last, report, sizeof(state->last));
    state->pending_up = 0u;
    return 1;

rejected:
    state->pending_up |= (uint8_t)(state->last[1] & ~report[1] & 7u);
    return 0;
}

int tb710fu_hid_pen_switches(struct tb710fu_pen_delivery *state, int barrel1, int barrel2,
                             tb710fu_pen_writer write_pen, void *ctx)
{
    uint8_t report[TB710FU_HID_PEN_BYTES];
    if (!state || !write_pen) return 0;
    if (!(state->last[1] & 0x10u)) return 1;
    /* Retain the accepted position and tilt. A zero-filled tail must not
     * move a drag to the origin. Use the normal rejected-release recovery. */
    memcpy(report, state->last, sizeof(report));
    report[1] = (uint8_t)(PEN_RANGE | PEN_ABOVE | (barrel1 ? 2u : 0u) | (barrel2 ? 4u : 0u));
    report[6] = report[7] = 0;
    return tb710fu_hid_pen_deliver(state, report, 1, write_pen, ctx);
}

unsigned tb710fu_hid_keyboard_led_report(unsigned leds, uint8_t *report, size_t bytes)
{
    if (!report || bytes < TB710FU_HID_KEYBOARD_LED_BYTES) return 0;
    report[0] = (uint8_t)(leds & 0x1Fu);
    return TB710FU_HID_KEYBOARD_LED_BYTES;
}

/* ---- Pogo keyboard / F-row state machine ---- */

#define POGO_CSMR_MUTE         0x00E2u
#define POGO_CSMR_VOL_UP       0x00E9u
#define POGO_CSMR_VOL_DOWN     0x00EAu
#define POGO_CSMR_BRIGHT_UP    0x006Fu
#define POGO_CSMR_BRIGHT_DOWN  0x0070u
#define POGO_CSMR_SCREEN_LOCK  0x038Eu
#define POGO_CSMR_MIC_MUTE     0x0391u
#define POGO_CSMR_TP_TOGGLE    0x0392u
#define POGO_CSMR_SEARCH       0x0393u
#define POGO_CSMR_FULL_SCREEN  0x0394u
#define POGO_CSMR_ASPECT       0x0395u
#define POGO_CSMR_FN_TOGGLE    0x0398u

#define POGO_HID_PRINT_SCREEN  0x46u
#define POGO_HID_F7            0x40u

/* Official lenovo_keyboard fn_row_key(): only F1..F9 positions remap. */
static uint8_t pogo_fn_row_hid(uint16_t usage)
{
    switch (usage) {
    case POGO_CSMR_MUTE:        return 0x3Au;   /* F1 */
    case POGO_CSMR_VOL_DOWN:    return 0x3Bu;   /* F2 */
    case POGO_CSMR_VOL_UP:      return 0x3Cu;   /* F3 */
    case POGO_CSMR_MIC_MUTE:    return 0x3Du;   /* F4 */
    case POGO_CSMR_BRIGHT_DOWN: return 0x3Eu;   /* F5 */
    case POGO_CSMR_BRIGHT_UP:   return 0x3Fu;   /* F6 */
    case POGO_CSMR_FULL_SCREEN: return 0x41u;   /* F8 */
    case POGO_CSMR_ASPECT:      return 0x42u;   /* F9 */
    default:                    return 0u;
    }
}

static int pogo_u16_in_pair(const uint16_t pair[2], uint16_t value)
{
    return pair[0] == value || pair[1] == value;
}

/* Same busy rule as Arch keyboard.c fn_row_busy() and Windows PogoKeyFnRowBusy():
 * refuse a star toggle while PrintScreen/F7 or an F-row media key is held (or
 * arrives in the same frame), so a mode switch never strands a key release. */
static int pogo_fn_row_busy(const struct tb710fu_pogo_key_state *state,
                            const uint16_t old_u[2], const uint16_t new_u[2])
{
    unsigned i;
    for (i = 0u; i < 6u; ++i) {
        if (state->kb_keys[i] == POGO_HID_PRINT_SCREEN) return 1;
    }
    for (i = 0u; i < 2u; ++i) {
        if (pogo_fn_row_hid(old_u[i]) != 0u || pogo_fn_row_hid(new_u[i]) != 0u) return 1;
    }
    return 0;
}

static void pogo_add_kb_usage(uint8_t kb[8], unsigned *count, uint8_t usage)
{
    unsigned i;
    if (!usage || *count >= 6u) return;
    for (i = 0u; i < *count; ++i) {
        if (kb[2u + i] == usage) return;
    }
    kb[2u + (*count)++] = usage;
}

void tb710fu_pogo_key_init(struct tb710fu_pogo_key_state *state)
{
    if (!state) return;
    memset(state, 0, sizeof(*state));
}

void tb710fu_pogo_key_release_all(struct tb710fu_pogo_key_state *state)
{
    int fn_mode;
    if (!state) return;
    fn_mode = state->fn_mode;
    memset(state, 0, sizeof(*state));
    state->fn_mode = fn_mode;
}

void tb710fu_pogo_key_on_keypress(struct tb710fu_pogo_key_state *state,
                                  const uint8_t *payload, size_t bytes)
{
    if (!state || !payload || bytes < 9u) return;
    state->kb_modifiers = payload[2];
    memcpy(state->kb_keys, &payload[3], 6u);
}

unsigned tb710fu_pogo_key_on_mmkey(struct tb710fu_pogo_key_state *state,
                                   const uint8_t *payload, size_t bytes)
{
    uint16_t old_u[2], new_u[2];
    unsigned flags = 0u;
    unsigned i;

    if (!state || !payload || bytes < 6u) return 0u;
    old_u[0] = state->mm_usage[0];
    old_u[1] = state->mm_usage[1];
    for (i = 0u; i < 2u; ++i) {
        new_u[i] = (uint16_t)((uint16_t)payload[2u + 2u * i] |
                              ((uint16_t)payload[3u + 2u * i] << 8));
    }
    for (i = 0u; i < 2u; ++i) {
        const uint16_t u = new_u[i];
        if (!u || pogo_u16_in_pair(old_u, u)) continue;
        if (u == POGO_CSMR_FN_TOGGLE) {
            if (!pogo_fn_row_busy(state, old_u, new_u)) {
                state->fn_mode = !state->fn_mode;
                flags |= TB710FU_POGO_KEY_FLAG_FN_TOGGLED;
            }
        } else if (u == POGO_CSMR_TP_TOGGLE) {
            flags |= TB710FU_POGO_KEY_FLAG_TP_TOGGLED;
        }
    }
    state->mm_usage[0] = new_u[0];
    state->mm_usage[1] = new_u[1];
    return flags;
}

unsigned tb710fu_pogo_key_build_report(const struct tb710fu_pogo_key_state *state,
                                        uint8_t *report, size_t bytes)
{
    uint8_t kb[8] = {};
    uint8_t csmr = 0u;
    uint8_t mods;
    unsigned count = 0u;
    unsigned i;

    if (!state || !report || bytes < TB710FU_HID_KEYBOARD_BYTES) return 0u;
    mods = state->kb_modifiers;
    for (i = 0u; i < 6u; ++i) {
        uint8_t k = state->kb_keys[i];
        if (!k) continue;
        if (state->fn_mode && k == POGO_HID_PRINT_SCREEN) k = POGO_HID_F7;
        pogo_add_kb_usage(kb, &count, k);
    }
    if (state->fn_mode) {
        for (i = 0u; i < 2u; ++i) {
            pogo_add_kb_usage(kb, &count, pogo_fn_row_hid(state->mm_usage[i]));
        }
    } else {
        for (i = 0u; i < 2u; ++i) {
            switch (state->mm_usage[i]) {
            case POGO_CSMR_MUTE:
                csmr |= TB710FU_HID_KB_CSMR_MUTE;
                break;
            case POGO_CSMR_VOL_UP:
                csmr |= TB710FU_HID_KB_CSMR_VOL_UP;
                break;
            case POGO_CSMR_VOL_DOWN:
                csmr |= TB710FU_HID_KB_CSMR_VOL_DOWN;
                break;
            case POGO_CSMR_BRIGHT_UP:
                csmr |= TB710FU_HID_KB_CSMR_BRIGHT_UP;
                break;
            case POGO_CSMR_BRIGHT_DOWN:
                csmr |= TB710FU_HID_KB_CSMR_BRIGHT_DOWN;
                break;
            case POGO_CSMR_SEARCH:
                /* Left GUI + Space: Spotlight / search. */
                mods |= 0x08u;
                pogo_add_kb_usage(kb, &count, 0x2Cu);
                break;
            case POGO_CSMR_SCREEN_LOCK:
                /* Ctrl + Cmd + Q: macOS Lock Screen. */
                mods |= 0x09u;
                pogo_add_kb_usage(kb, &count, 0x14u);
                break;
            case POGO_CSMR_FULL_SCREEN:
                /* Ctrl + Cmd + F: macOS standard toggle full screen. */
                mods |= 0x09u;
                pogo_add_kb_usage(kb, &count, 0x09u);
                break;
            default:
                /* 0x391 (mic mute), 0x395 and unknown 0x39x codes have no native
                 * macOS Consumer mapping in IOHIDConsumer; do not invent chords. */
                break;
            }
        }
    }
    kb[0] = mods;
    memcpy(report, kb, sizeof(kb));
    report[8] = csmr;
    return TB710FU_HID_KEYBOARD_BYTES;
}

unsigned tb710fu_hid_pogo_mouse_report(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel,
                                       int8_t pan, uint8_t *report, size_t bytes)
{
    if (!report || bytes < TB710FU_HID_POGO_MOUSE_BYTES) return 0;
    report[0] = buttons & 0x03u;
    report[1] = (uint8_t)dx;
    report[2] = (uint8_t)dy;
    report[3] = (uint8_t)wheel;
    report[4] = (uint8_t)pan;
    return TB710FU_HID_POGO_MOUSE_BYTES;
}

/* ---- descriptor interpreter (host tests and the probe's self-check) ---- */

struct hid_state {
    unsigned report_id;
    unsigned report_size;
    unsigned report_count;
    int32_t logical_max;
    int32_t logical_min;
    int32_t physical_max;
    int32_t physical_min;
    unsigned usages[8];         /* Usage items accumulate until a Main item. */
    unsigned usage_count;
    unsigned usage_page;
    unsigned unit_exponent;
    int has_count;
    int has_size;
    int has_physical;
    int in_collection;
    unsigned bits;
};

/* HID data values are two's complement; sign extend the declared width. */
static int32_t hid_signed(unsigned value, unsigned size)
{
    switch (size) {
    case 1u: return (int32_t)(int8_t)value;
    case 2u: return (int32_t)(int16_t)value;
    case 4u: return (int32_t)value;
    default: return 0;
    }
}

/* First scroll axis that Apple's determineResolution() can classify.
 * `valid` is 1 when a Generic Desktop Wheel or Z element was seen; the caller
 * then evaluates the same formula macOS uses:
 *     (logicalMax - logicalMin) / (physicalMax - physicalMin), scaled by the
 *     unit exponent, compared against the 18 << 16 precise-scroll threshold. */
int tb710fu_hid_scroll_axis(const uint8_t *descriptor, size_t bytes, unsigned report_id,
                            struct tb710fu_hid_scroll_axis *out)
{
    struct hid_state state;
    size_t offset = 0;

    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!descriptor || bytes == 0u) return 0;
    memset(&state, 0, sizeof(state));
    state.report_id = 0u;

    while (offset < bytes) {
        const uint8_t prefix = descriptor[offset];
        unsigned size;
        unsigned value = 0u;
        size_t payload;

        if (prefix == 0xFEu) {
            const unsigned length = offset + 1u < bytes ? descriptor[offset + 1] : 0u;
            offset += 3u + length;
            continue;
        }
        size = prefix & 0x3u;
        if (size == 3u) size = 4u;
        payload = (size_t)size;
        if (offset + 1u + payload > bytes) return 0;
        switch (size) {
        case 1u: value = descriptor[offset + 1u]; break;
        case 2u: value = (unsigned)descriptor[offset + 1u] |
                         ((unsigned)descriptor[offset + 2u] << 8); break;
        case 4u: value = (unsigned)descriptor[offset + 1u] |
                         ((unsigned)descriptor[offset + 2u] << 8) |
                         ((unsigned)descriptor[offset + 3u] << 16) |
                         ((unsigned)descriptor[offset + 4u] << 24); break;
        default: value = 0u; break;
        }

        switch (prefix & 0xFCu) {
        case 0x04u: /* Usage Page */
            state.usage_page = value;
            break;
        case 0x08u: /* Usage */
            if (state.usage_count < sizeof(state.usages) / sizeof(state.usages[0])) {
                state.usages[state.usage_count] = value;
            }
            state.usage_count++;
            break;
        case 0x14u: /* Logical Minimum */
            state.logical_min = hid_signed(value, size);
            break;
        case 0x24u: /* Logical Maximum */
            state.logical_max = hid_signed(value, size);
            break;
        case 0x34u: /* Physical Minimum */
            state.physical_min = hid_signed(value, size);
            state.has_physical = 1;
            break;
        case 0x44u: /* Physical Maximum */
            state.physical_max = hid_signed(value, size);
            state.has_physical = 1;
            break;
        case 0x54u: /* Unit Exponent */
            state.unit_exponent = value & 0x0Fu;
            break;
        case 0x74u: /* Report Size */
            state.report_size = value;
            state.has_size = 1;
            break;
        case 0x94u: /* Report Count */
            state.report_count = value;
            state.has_count = 1;
            break;
        case 0x80u: { /* Input: bit0 Constant, bit1 Variable, bit2 Relative. */
            unsigned index;

            if (state.report_id == report_id &&
                (value & 0x01u) == 0u &&        /* not Constant padding */
                (value & 0x02u) != 0u &&        /* Variable, not Array */
                (value & 0x04u) != 0u &&        /* Relative only */
                state.usage_page == 0x01u &&
                state.report_size == 16u &&
                state.report_count >= 1u) {
                for (index = 0u; index < state.usage_count; ++index) {
                    if (index >= sizeof(state.usages) / sizeof(state.usages[0])) break;
                    if (state.usages[index] != 0x38u && state.usages[index] != 0x32u) continue;
                    if (out->valid) break;
                    out->valid = 1;
                    out->usage = state.usages[index];
                    out->report_size = state.report_size;
                    out->logical_min = state.logical_min;
                    out->logical_max = state.logical_max;
                    out->physical_min = state.physical_min;
                    out->physical_max = state.physical_max;
                    out->unit_exponent = state.unit_exponent;
                }
            }
            /* A Main item consumes the pending Usage items. */
            state.usage_count = 0u;
            break;
        }
        case 0xA0u: /* Collection also consumes them. */
            state.usage_count = 0u;
            break;
        default:
            break;
        }
        offset += 1u + payload;
    }
    return out->valid;
}

static unsigned hid_report_bits_kind(const uint8_t *descriptor, size_t bytes,
                                     unsigned report_id, unsigned main_item)
{
    struct hid_state state;
    size_t offset = 0;

    if (!descriptor || bytes == 0u) return 0;
    memset(&state, 0, sizeof(state));
    state.report_id = 0u; /* descriptors without a report id report to id 0 */

    while (offset < bytes) {
        const uint8_t prefix = descriptor[offset];
        unsigned size;
        unsigned value = 0u;
        size_t payload;

        if (prefix == 0xFEu) {
            /* long item: skip its declared payload */
            const unsigned length = offset + 1u < bytes ? descriptor[offset + 1] : 0u;
            offset += 3u + length;
            continue;
        }
        size = prefix & 0x3u;
        if (size == 3u) size = 4u;
        payload = (size_t)size;
        if (offset + 1u + payload > bytes) return 0;
        switch (size) {
        case 1u: value = descriptor[offset + 1u]; break;
        case 2u: value = (unsigned)descriptor[offset + 1u] |
                         ((unsigned)descriptor[offset + 2u] << 8); break;
        case 4u: value = (unsigned)descriptor[offset + 1u] |
                         ((unsigned)descriptor[offset + 2u] << 8) |
                         ((unsigned)descriptor[offset + 3u] << 16) |
                         ((unsigned)descriptor[offset + 4u] << 24); break;
        default: value = 0u; break;
        }

        switch (prefix & 0xFCu) {
        case 0x84u: /* Report ID */
            state.report_id = value;
            break;
        case 0x74u: /* Report Size */
            state.report_size = value;
            state.has_size = 1;
            break;
        case 0x94u: /* Report Count */
            state.report_count = value;
            state.has_count = 1;
            break;
        case 0x24u: /* Logical Maximum */
            state.logical_max = value;
            break;
        case 0xA0u: /* Collection */
            state.in_collection = 1;
            break;
        case 0xC0u: /* End Collection */
            state.in_collection = 0;
            break;
        case 0x80u: /* Input */
        case 0x90u: /* Output */
            if ((prefix & 0xFCu) == main_item && state.report_id == report_id) {
                if (!state.has_size || !state.has_count) return 0;
                state.bits += state.report_size * state.report_count;
            }
            break;
        default:
            break;
        }
        offset += 1u + payload;
    }
    return state.bits;
}

unsigned tb710fu_hid_report_bits(const uint8_t *descriptor, size_t bytes, unsigned report_id)
{
    return hid_report_bits_kind(descriptor, bytes, report_id, 0x80u);
}

unsigned tb710fu_hid_report_output_bits(const uint8_t *descriptor, size_t bytes, unsigned report_id)
{
    return hid_report_bits_kind(descriptor, bytes, report_id, 0x90u);
}
