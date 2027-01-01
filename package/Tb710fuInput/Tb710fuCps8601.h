/* TB710FU CPS8601-L receive protocol. Pure decoding only, no GPIO or I2C writes.
 * Board reference: hall_detect.ko and cps_wls_charger.ko, hall_irq3_work_func,
 * cps_wls_irq_handler and cps_wls_get_ask_pkt_event. */
#ifndef TB710FU_CPS8601_H
#define TB710FU_CPS8601_H

#include <stddef.h>
#include <stdint.h>

enum {
    TB710FU_CPS_I2C_ADDR = 0x41,
    TB710FU_CPS_CHIP_ID = 0x8601,
    TB710FU_CPS_REG_ID = 0x0000,
    TB710FU_CPS_REG_IRQ = 0x0007,
    TB710FU_CPS_REG_ASK = 0x0040,
    TB710FU_CPS_IRQ_ASK = 0x0020,
    TB710FU_CPS_IRQ_EPT = 0x0040,
    TB710FU_CPS_IRQ_DOCK_ERROR = 0x0400,
    TB710FU_CPS_IRQ_TX_STOP = 0x0a00
};

enum tb710fu_cps_event {
    TB710FU_CPS_UNRECOGNIZED,
    TB710FU_CPS_IDLE,
    TB710FU_CPS_FAULT,
    TB710FU_CPS_STOP,
    TB710FU_CPS_IDENTITY,
    TB710FU_CPS_STATUS,
    TB710FU_CPS_NOTICE
};

enum tb710fu_cps_charge {
    TB710FU_CPS_NOT_CHARGING = 0,
    TB710FU_CPS_CHARGING = 1,
    TB710FU_CPS_FULL = 2,
    TB710FU_CPS_HOT = 3,
    TB710FU_CPS_COLD = 4,
    TB710FU_CPS_LOW = 5,
    TB710FU_CPS_UNKNOWN = 6
};

struct tb710fu_cps_sample {
    enum tb710fu_cps_charge charge;
    int percent;
};

/* GPIO163 and GPIO200 are active low. GPIO66 belongs to the flip cover. */
static inline int tb710fu_cps_hall_mask(int raw3, int raw4)
{
    if ((raw3 != 0 && raw3 != 1) || (raw4 != 0 && raw4 != 1)) return -1;
    return (raw3 == 0 ? 1 : 0) | (raw4 == 0 ? 2 : 0);
}

/* The stock receiver displays ASK[7]..ASK[2] in human-readable order.
 * HCI already uses the same least-significant-octet-first order as ASK.
 * Only compare the six octets in memory. A MAC is not proof of identity. */
static inline uint64_t tb710fu_cps_peer(const uint8_t *p)
{
    uint64_t peer = 0;
    for (unsigned i = 0; i < 6; ++i) peer |= (uint64_t)p[i] << (8u * i);
    return peer == 0xffffffffffffull ? 0 : peer;
}

static inline uint64_t tb710fu_cps_identity(const uint8_t *ask, size_t n)
{
    if (!ask || n < 8 || ask[0] != 0x84 || ask[1] != 1) return 0;
    return tb710fu_cps_peer(ask + 2);
}

/* Register addresses are 16-bit big endian, register values are little endian.
 * A prefix identifies the command only. Verify its payload separately. */
static inline enum tb710fu_cps_event tb710fu_cps_decode(
    uint16_t id, uint16_t irq, const uint8_t *ask, size_t bytes, struct tb710fu_cps_sample *out)
{
    if (!out) return TB710FU_CPS_UNRECOGNIZED;
    out->charge = TB710FU_CPS_UNKNOWN;
    out->percent = -1;
    if (id != TB710FU_CPS_CHIP_ID) return TB710FU_CPS_UNRECOGNIZED;
    if (irq & (TB710FU_CPS_IRQ_TX_STOP | TB710FU_CPS_IRQ_DOCK_ERROR)) return TB710FU_CPS_FAULT;
    if (irq & TB710FU_CPS_IRQ_EPT) return TB710FU_CPS_STOP;
    if (!(irq & TB710FU_CPS_IRQ_ASK)) return TB710FU_CPS_IDLE;
    if (!ask || bytes < 2 || ask[0] != 0x84) return TB710FU_CPS_UNRECOGNIZED;
    switch (ask[1]) {
        case 1: return TB710FU_CPS_IDENTITY;
        case 2:
            if (bytes < 5 || ask[2] > TB710FU_CPS_UNKNOWN || ask[4] > 100)
                return TB710FU_CPS_UNRECOGNIZED;
            out->charge = (enum tb710fu_cps_charge)ask[2];
            out->percent = ask[4];
            return TB710FU_CPS_STATUS;
        case 3: return TB710FU_CPS_STOP;
        case 4: return TB710FU_CPS_NOTICE;
        default: return TB710FU_CPS_UNRECOGNIZED;
    }
}

#endif
