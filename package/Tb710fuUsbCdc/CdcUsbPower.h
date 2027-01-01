// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <stdint.h>

// CDC operates at USB 2.0 full/high speed even on a SuperSpeed host.
// bMaxPower is in 2 mA units (max 250 = 500 mA for USB 2.0 descriptor).
#define TB710FU_USB2_CONFIGURED_MA 500u

// Last worker decision, overridden by the live park/stop state. Advisory:
// no battery reader acquires the controller or reads endpoint state.
enum {
    kCdcPollStarting = 0, kCdcPollFast = 1, kCdcPollEndpoint = 2,
    kCdcPollNeedProof = 3, kCdcPollLit = 4, kCdcPollDark = 5,
    kCdcPollHost = 6, kCdcPollSleep = 7, kCdcPollStopped = 8,
    kCdcPollNoPanel = 9
};

#ifdef __cplusplus
extern "C" {
#endif
uint32_t tb710fu_cdc_usb_session(void);
void tb710fu_cdc_detached_hint(int detached);
uint32_t tb710fu_cdc_dark_waits(void);
uint32_t tb710fu_cdc_poll_status(void);
#ifdef __cplusplus
}
#endif
