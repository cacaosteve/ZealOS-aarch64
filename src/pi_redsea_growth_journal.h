/* Pi's reserved RedSea-growth journal adapter. The guest must recover this
 * journal after partition discovery and before enabling any data writers. */
#pragma once

#include "upgrade_journal.h"

static int pi_rsg_read(void *context, uint64_t sector, uint8_t out[512]) {
    const struct zeal_block_backend *backend = context;
    return backend && backend->read_abs &&
           backend->read_abs(out, sector, 1);
}

static int pi_rsg_write(void *context, uint64_t sector,
                        const uint8_t in[512]) {
    const struct zeal_block_backend *backend = context;
    return backend && backend->write_abs &&
           backend->write_abs(in, sector, 1);
}

static int pi_rsg_flush(void *context) {
    const struct zeal_block_backend *backend = context;
    return backend && backend->flush_supported && backend->flush &&
           backend->flush();
}

/* Returns 0 for an old unmarked volume, 1 for a marked volume, and -1 for an
 * invalid marked layout. Journal I/O uses physical device LBAs; RedSea's
 * allowed range is limited to the discovered data partition's volume. */
static int pi_rsg_journal_open(const struct zeal_block_backend *backend,
                               struct zu_journal *journal) {
    uint64_t first, end, journal_lba;
    if (!backend || !journal || !backend->ready) return -1;
    if (!backend->growth_journal_sectors) return 0;
    if (backend->growth_journal_sectors != ZEAL_PI_GROWTH_JOURNAL_SECTORS ||
        !backend->flush_supported || !backend->flush || !backend->read_abs ||
        !backend->write_abs || backend->lba_offset > UINT64_MAX - backend->redsea_lba)
        return -1;
    first = backend->lba_offset + backend->redsea_lba;
    if (backend->redsea_sectors > UINT64_MAX - first) return -1;
    end = first + backend->redsea_sectors;
    if (backend->growth_journal_lba > UINT64_MAX - backend->lba_offset)
        return -1;
    journal_lba = backend->lba_offset + backend->growth_journal_lba;
    if (journal_lba != end || journal_lba > backend->device_sectors ||
        ZEAL_PI_GROWTH_RESERVED_SECTORS > backend->device_sectors - journal_lba ||
        end > backend->device_sectors)
        return -1;
    struct zu_commit_io io = {
        (void *)backend, pi_rsg_read, pi_rsg_write, pi_rsg_flush,
        backend->device_sectors, journal_lba
    };
    *journal = (struct zu_journal){
        io, first, end, ZEAL_PI_GROWTH_JOURNAL_SLOTS, 0
    };
    return 1;
}

/* Old layouts have no journal and remain writable within their existing
 * directory capacity. Marked layouts fail closed if recovery cannot prove a
 * clean or recoverable journal state. */
static int pi_rsg_recover(const struct zeal_block_backend *backend) {
    struct zu_journal journal;
    int status = pi_rsg_journal_open(backend, &journal);
    if (status <= 0) return status == 0;
    return zu_journal_recover(&journal);
}
