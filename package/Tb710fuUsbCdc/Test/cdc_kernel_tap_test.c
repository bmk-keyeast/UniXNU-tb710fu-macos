#include "../CdcKernelTap.h"
#include "../CdcLogRing.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

int main(void)
{
    uint8_t bytes[8] = {0};

    assert(tb710fu_cdc_log_tap_pending() == 0);
    tb710fu_cdc_log_tap_putc('A');
    tb710fu_cdc_log_tap_putc('\r');
    tb710fu_cdc_log_tap_putc('\n');
    assert(tb710fu_cdc_log_tap_pending() == 2);
    assert(tb710fu_cdc_log_tap_copy(bytes, sizeof(bytes)) == 2);
    assert(bytes[0] == 'A' && bytes[1] == '\n');
    assert(tb710fu_cdc_log_tap_consume(2));
    assert(tb710fu_cdc_log_tap_pending() == 0);
    tb710fu_cdc_log_tap_append("ready\n", 6);
    assert(tb710fu_cdc_log_tap_copy(bytes, sizeof(bytes)) == 6);
    assert(bytes[0] == 'r' && bytes[5] == '\n');
    assert(tb710fu_cdc_log_tap_consume(6));
    assert(tb710fu_cdc_log_tap_pending() == 0);
    assert(tb710fu_cdc_log_tap_dropped() == 0);

    /* Verify drop-oldest overwrite keeps the newest tail across wraparound. */
    uint8_t storage[8] = {0};
    struct tb710fu_cdc_log_ring ring;
    tb710fu_cdc_log_ring_init(&ring, storage, sizeof(storage));
    assert(tb710fu_cdc_log_ring_append_overwrite(&ring, (const uint8_t *)"123456", 6) == 6);
    assert(tb710fu_cdc_log_ring_append_overwrite(&ring, (const uint8_t *)"abcde", 5) == 5);
    assert(tb710fu_cdc_log_ring_pending(&ring) == 8);
    assert(tb710fu_cdc_log_ring_dropped(&ring) == 3);
    assert(tb710fu_cdc_log_ring_copy(&ring, bytes, sizeof(bytes)) == 8);
    assert(memcmp(bytes, "456abcde", 8) == 0);
    assert(tb710fu_cdc_log_ring_append_overwrite(&ring, (const uint8_t *)"0123456789AB", 12) == 8);
    assert(tb710fu_cdc_log_ring_pending(&ring) == 8);
    assert(tb710fu_cdc_log_ring_dropped(&ring) == 15);
    assert(tb710fu_cdc_log_ring_copy(&ring, bytes, sizeof(bytes)) == 8);
    assert(memcmp(bytes, "456789AB", 8) == 0);
    assert(tb710fu_cdc_log_ring_consume(&ring, 8));
    assert(tb710fu_cdc_log_ring_pending(&ring) == 0);

    /* The kept log reads as Linux persistent_ram: data[start..size] then data[0..start]. */
    static uint32_t area[0x40000 / 4];
    const uint32_t capacity = 232980u; /* what Linux leaves of 256 KiB with ecc-size 16 */
    const char *data = (const char *)&area[3];
    memset(area, 0xa5, sizeof(area));
    tb710fu_cdc_log_tap_keep(area, sizeof(area));
    assert(area[0] == 0x43474244u && area[1] == 0 && area[2] == 0);
    tb710fu_cdc_log_tap_append("panic", 5);
    tb710fu_cdc_log_tap_putc('\r');
    tb710fu_cdc_log_tap_putc('\n');
    assert(area[1] == 6 && area[2] == 6 && memcmp(data, "panic\n", 6) == 0);
    for (uint32_t i = 6; i < capacity; ++i) {
        tb710fu_cdc_log_tap_putc('x');
    }
    assert(area[1] == 0 && area[2] == capacity && data[capacity - 1] == 'x');
    tb710fu_cdc_log_tap_append("end", 3);
    assert(area[1] == 3 && area[2] == capacity && memcmp(data, "endic\n", 6) == 0);
    assert((uint8_t)data[capacity] == 0xa5);
    return 0;
}
