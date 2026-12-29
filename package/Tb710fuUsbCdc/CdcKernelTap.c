#include "CdcKernelTap.h"

#include "CdcLogRing.h"

/* Keep static __DATA at 64 KiB so native __DATA fits the MH_FILESET slot;
 * drop-oldest overwrite preserves the newest ~1,100 lines of BSD/UFS/DLIL/CDC. */
#define TB710FU_CDC_KERNEL_LOG_CAPACITY (64u * 1024u)

static uint8_t gKernelLogBytes[TB710FU_CDC_KERNEL_LOG_CAPACITY]
    __attribute__((aligned(64)));
static struct tb710fu_cdc_log_ring gKernelLog = {
    .storage = gKernelLogBytes,
    .capacity = sizeof(gKernelLogBytes),
};

/* Linux persistent_ram_buffer */
struct kept_log {
    uint32_t signature, start, size;
    uint8_t data[];
};
static volatile struct kept_log *gKept;
static uint32_t gKeptCapacity;
static uint32_t gKeptIndex;

/* Any CPU, any context, no lock: a reset may follow the very next instruction. */
static void keep(const char *bytes, size_t length)
{
    volatile struct kept_log *log = __atomic_load_n(&gKept, __ATOMIC_ACQUIRE);
    if (log == NULL) {
        return;
    }
    for (size_t i = 0; i < length; ++i) {
        /* shortcut: the index wraps after 4 GiB of log, which only misplaces the oldest text. */
        const uint32_t index = __atomic_fetch_add(&gKeptIndex, 1u, __ATOMIC_RELAXED);
        log->data[index % gKeptCapacity] = (uint8_t)bytes[i];
        log->start = index + 1u < gKeptCapacity ? index + 1u : (index + 1u) % gKeptCapacity;
        if (index < gKeptCapacity) {
            log->size = index + 1u;
        }
    }
}

void tb710fu_cdc_log_tap_keep(volatile void *memory, uint32_t bytes)
{
    volatile struct kept_log *log = memory;
    /* ramoops ecc-size 16: 16 parity bytes for each 128 of data and for the header, at the end. They are not
     * written: Android then calls the blocks unrecoverable and still shows the text. */
    const uint32_t area = bytes - (uint32_t)sizeof(*log);
    gKeptCapacity = area - ((area - 16u + 143u) / 144u + 1u) * 16u;
    log->start = 0;
    log->size = 0;
    log->signature = 0x43474244u;
    __atomic_store_n(&gKept, log, __ATOMIC_RELEASE);
}

void tb710fu_cdc_log_tap_putc(char byte)
{
    const uint8_t value = (uint8_t)byte;
    if (value == '\r') {
        return;
    }
    keep(&byte, 1u);
    (void)tb710fu_cdc_log_ring_append_overwrite(&gKernelLog, &value, sizeof(value));
}

void tb710fu_cdc_log_tap_append(const char *bytes, size_t length)
{
    keep(bytes, length);
    (void)tb710fu_cdc_log_ring_append_overwrite(&gKernelLog, (const uint8_t *)bytes, length);
}

size_t tb710fu_cdc_log_tap_copy(uint8_t *out, size_t capacity)
{
    return tb710fu_cdc_log_ring_copy(&gKernelLog, out, capacity);
}

int tb710fu_cdc_log_tap_consume(size_t length)
{
    return tb710fu_cdc_log_ring_consume(&gKernelLog, length);
}

size_t tb710fu_cdc_log_tap_read(uint8_t *out, size_t capacity, uint64_t *end_index)
{
    return tb710fu_cdc_log_ring_copy_span(&gKernelLog, out, capacity, end_index);
}

void tb710fu_cdc_log_tap_commit(uint64_t end_index)
{
    tb710fu_cdc_log_ring_commit(&gKernelLog, end_index);
}

size_t tb710fu_cdc_log_tap_pending(void)
{
    return tb710fu_cdc_log_ring_pending(&gKernelLog);
}

uint64_t tb710fu_cdc_log_tap_dropped(void)
{
    return tb710fu_cdc_log_ring_dropped(&gKernelLog);
}
