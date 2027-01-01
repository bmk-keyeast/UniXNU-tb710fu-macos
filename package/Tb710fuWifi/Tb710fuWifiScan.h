/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef TB710FU_WIFI_SCAN_H
#define TB710FU_WIFI_SCAN_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "nw_abi.h"

/* Request 86, IO80211 26C5035r. Read unaligned fields with memcpy and
 * copy only the declared bytes. A zero-length entry requests a wildcard
 * alongside the directed probes. Preserve its position, including first. */
static inline int tb710fu_wifi_scan_names(const uint8_t *req, size_t bytes,
                                         struct nw_wifi_scan_names *names)
{
    uint32_t count;
    if (!names) return -1;
    memset(names, 0, sizeof(*names));
    if (!req || bytes < 0x204u) return -1;
    memcpy(&count, req + 8, sizeof(count));
    if (count > NW_WIFI_SCAN_NAMES_MAX) return -1;
    uint8_t used = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = req + 0xcu + i * 40u;
        uint32_t len;
        memcpy(&len, entry + 4, sizeof(len));
        if (len > 32) return -1;
        uint8_t j = 0;
        for (; j < used; ++j)
            if (names->records[j][0] == len &&
                !memcmp(names->records[j] + 1, entry + 8, len)) break;
        if (j != used) continue;
        names->records[used][0] = (uint8_t)len;
        memcpy(names->records[used] + 1, entry + 8, len);
        ++used;
    }
    /* Standalone wildcard requests retain the normal cache/TX policy. */
    if (used > 1 || names->records[0][0]) names->count = used;
    return 0;
}

/* Keep the channel list the device advertises and the scan filter in sync. */
static const uint16_t tb710fu_wifi_channels[] = {
    2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472,
    5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320,
    5500, 5520, 5540, 5560, 5580, 5600, 5620, 5640, 5660, 5680, 5700, 5720,
    5745, 5765, 5785, 5805, 5825
};

/* IO80211 26C5035r requests 10 and 86 carry the same {version, channel, flags}
 * array at different offsets. Empty or incomplete lists retain an unrestricted
 * scan. cfg80211 still applies the radio's regulatory channel flags. */
static inline size_t tb710fu_wifi_scan_channels(const uint8_t *req, size_t bytes,
                                               int multiple, uint32_t *mhz)
{
    const size_t start = multiple ? 0x214u : 0x48u;
    uint32_t count;
    if (bytes < start) return 0;
    memcpy(&count, req + start - 4, sizeof(count));
    if (count > (bytes - start) / 12u) return 0;
    size_t used = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = req + start + i * 12u;
        uint32_t ch, flags;
        memcpy(&ch, entry + 4, sizeof(ch));
        memcpy(&flags, entry + 8, sizeof(flags));
        const uint32_t band = flags & (0x8u | 0x10u | 0x2000u);
        uint32_t freq;
        if (band == 0x8u && ch >= 1 && ch <= 13) freq = 2407u + 5u * ch;
        else if (band == 0x10u && ch >= 36 && ch <= 165) freq = 5000u + 5u * ch;
        else continue;
        size_t j = 0;
        while (j < used && mhz[j] != freq) ++j;
        if (j != used) continue;
        for (j = 0; j < sizeof(tb710fu_wifi_channels) / sizeof(uint16_t); ++j) {
            if (tb710fu_wifi_channels[j] == freq) {
                mhz[used++] = freq;
                break;
            }
        }
    }
    return used;
}

#endif
