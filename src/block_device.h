/* Platform-neutral absolute block I/O and ZealOS volume geometry. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "disk_layout.h"
#include "block_partition.h"
#include "virtio_blk.h"

struct zeal_block_backend {
    int ready;
    int flush_supported;
    uint32_t max_sectors;
    uint64_t sectors;          /* logical capacity exposed to ZealOS */
    uint64_t device_sectors;   /* physical capacity of the backing device */
    uint64_t lba_offset;       /* logical sector zero -> physical sector */
    uint64_t redsea_lba;
    uint64_t redsea_sectors;
    uint64_t source_a_lba;
    uint32_t source_a_sectors;
    uint64_t source_b_lba;
    uint32_t source_b_sectors;
    uint64_t growth_journal_lba;   /* partition-relative reserved journal */
    uint32_t growth_journal_sectors;
    int (*read_abs)(void *buf, uint64_t sector, uint32_t count);
    int (*write_abs)(const void *buf, uint64_t sector, uint32_t count);
    int (*flush)(void);
};

static struct zeal_block_backend g_zbd;

static int zbd_virtio_read_abs(void *buf, uint64_t sector, uint32_t count) {
    return virtio_blk_read_abs_many(buf, sector, count);
}

static int zbd_virtio_write_abs(const void *buf, uint64_t sector,
                                uint32_t count) {
    return virtio_blk_write_abs_many(buf, sector, count);
}

static int zbd_virtio_flush(void) {
    return virtio_blk_flush_abs();
}

static int zbd_mmio_read(void *buf, uint64_t sector, uint32_t count) {
    return virtio_blk_read(buf, sector, count);
}

static int zbd_mmio_write(const void *buf, uint64_t sector, uint32_t count) {
    return virtio_blk_write(buf, sector, count);
}

static int zbd_range_inside(uint64_t base, uint64_t sectors,
                            uint64_t capacity) {
    return sectors && base <= capacity && sectors <= capacity - base;
}

static int zbd_bind(const struct zeal_block_backend *backend) {
    if (!backend || !backend->sectors || !backend->device_sectors ||
        backend->lba_offset > backend->device_sectors ||
        backend->sectors > backend->device_sectors - backend->lba_offset ||
        !backend->max_sectors ||
        !backend->read_abs || !backend->write_abs ||
        (backend->flush_supported && !backend->flush) ||
        !zbd_range_inside(backend->redsea_lba, backend->redsea_sectors,
                          backend->sectors))
        return 0;
    if (backend->source_a_sectors || backend->source_b_sectors) {
        if (!zbd_range_inside(backend->source_a_lba, backend->source_a_sectors,
                              backend->sectors) ||
            !zbd_range_inside(backend->source_b_lba, backend->source_b_sectors,
                              backend->sectors))
            return 0;
        /* Keep RedSea and both source banks disjoint. */
        uint64_t rs_end = backend->redsea_lba + backend->redsea_sectors;
        uint64_t a_end = backend->source_a_lba + backend->source_a_sectors;
        uint64_t b_end = backend->source_b_lba + backend->source_b_sectors;
        if (!(rs_end <= backend->source_a_lba ||
              a_end <= backend->redsea_lba) ||
            !(rs_end <= backend->source_b_lba ||
              b_end <= backend->redsea_lba) ||
            !(a_end <= backend->source_b_lba ||
              b_end <= backend->source_a_lba))
            return 0;
    } else if (backend->source_a_lba || backend->source_b_lba) {
        return 0;
    }
    if (backend->growth_journal_sectors) {
        if (backend->growth_journal_sectors != ZEAL_PI_GROWTH_JOURNAL_SECTORS ||
            !zbd_range_inside(backend->growth_journal_lba,
                              ZEAL_PI_GROWTH_RESERVED_SECTORS,
                              backend->sectors) ||
            backend->growth_journal_lba !=
                backend->redsea_lba + backend->redsea_sectors ||
            backend->growth_journal_lba +
                ZEAL_PI_GROWTH_RESERVED_SECTORS > backend->source_a_lba ||
            backend->growth_journal_lba > backend->source_a_lba)
            return 0;
    } else if (backend->growth_journal_lba) {
        return 0;
    }
    g_zbd = *backend;
    g_zbd.ready = 1;
    return 1;
}

static int zbd_discover_and_bind_data_partition(
    const struct zeal_block_backend *device);

static int zbd_bind_virtio(void) {
    if (g_vb.xport == VB_XPORT_MMIO) {
        /* The ISO's legacy scratch disk is a whole RedSea volume. Use the
         * MMIO driver's bounded volume I/O and leave both source banks absent. */
        if (!virtio_blk_ready() || virtio_blk_full_capacity() != ZEAL_RS_SECTS)
            return 0;
        const struct zeal_block_backend legacy = {
            .max_sectors = virtio_blk_max_sectors(),
            .sectors = ZEAL_RS_SECTS,
            .device_sectors = ZEAL_RS_SECTS,
            .redsea_sectors = ZEAL_RS_SECTS,
            .read_abs = zbd_mmio_read,
            .write_abs = zbd_mmio_write,
        };
        return zbd_bind(&legacy);
    }
    if (!virtio_blk_absolute_ready())
        return 0;
    const struct zeal_block_backend backend = {
        .flush_supported = g_vb.flush_supported,
        .max_sectors = virtio_blk_max_sectors(),
        .sectors = virtio_blk_full_capacity(),
        .device_sectors = virtio_blk_full_capacity(),
        .lba_offset = 0,
        .redsea_lba = g_vb.lba_base,
        .redsea_sectors = g_vb.capacity,
        .source_a_lba = ZEAL_SRC_LBA_BASE,
        .source_a_sectors = ZEAL_SRC_SECTS,
        .source_b_lba = ZEAL_SRC_SHADOW_LBA,
        .source_b_sectors = ZEAL_SRC_SHADOW_SECTS,
        .read_abs = zbd_virtio_read_abs,
        .write_abs = zbd_virtio_write_abs,
        .flush = zbd_virtio_flush,
    };
    if (zbd_discover_and_bind_data_partition(&backend)) {
        g_vb.lba_base = g_zbd.lba_offset;
        g_vb.capacity = g_zbd.redsea_sectors;
        return 1;
    }
    /* Only known legacy sizes may use the unpartitioned legacy windows. */
    if (backend.device_sectors != ZEAL_DISK_SECTS &&
        backend.device_sectors != ZEAL_OLD_DISK_SECTS) return 0;
    return zbd_bind(&backend);
}

static int zbd_partition_scan_read(void *context, uint64_t lba,
                                   uint8_t sector[ZEAL_PARTITION_SECTOR_SIZE]) {
    const struct zeal_block_backend *device = context;
    return device && device->read_abs && device->device_sectors &&
           lba < device->device_sectors &&
           device->read_abs(sector, lba, 1);
}

static void zbd_pi_growth_marker(uint8_t marker[512], uint64_t partition_first,
                                 uint64_t partition_sectors,
                                 uint64_t redsea_sectors, uint64_t volume_id) {
    const char *magic = "RSGPI001";
    for (unsigned i = 0; i < 512; i++) marker[i] = 0;
    for (unsigned i = 0; i < 8; i++) marker[i] = (uint8_t)magic[i];
    uint64_t values[5] = {partition_first, partition_sectors, redsea_sectors,
                          redsea_sectors, volume_id};
    for (unsigned field = 0; field < 5; field++)
        for (unsigned byte = 0; byte < 8; byte++)
            marker[8 + field * 8 + byte] =
                (uint8_t)(values[field] >> (byte * 8));
    for (unsigned byte = 0; byte < 4; byte++)
        marker[48 + byte] = (uint8_t)(ZEAL_PI_GROWTH_JOURNAL_SECTORS >>
                                      (byte * 8));
    for (unsigned byte = 0; byte < 4; byte++)
        marker[52 + byte] = (uint8_t)(zeal_partition_crc(marker, 52) >>
                                      (byte * 8));
}

static int zbd_pi_growth_marker_read(const struct zeal_block_backend *device,
                                     uint64_t partition_first,
                                     uint64_t partition_sectors,
                                     uint64_t *redsea_out) {
    uint8_t marker[512], boot[512];
    uint64_t source_sectors = ZEAL_SRC_SECTS + ZEAL_SRC_SHADOW_SECTS;
    uint64_t reserve = ZEAL_PI_GROWTH_RESERVED_SECTORS;
    if (!device || !device->read_abs || !redsea_out ||
        partition_sectors <= source_sectors + reserve ||
        !zeal_partition_range_valid(partition_first, partition_sectors,
                                    device->device_sectors))
        return 0;
    uint64_t source_first = partition_sectors - source_sectors;
    uint64_t redsea = source_first - reserve;
    uint64_t marker_lba = partition_first + redsea +
                          ZEAL_PI_GROWTH_JOURNAL_SECTORS;
    if (!device->read_abs(marker, marker_lba, 1) ||
        !device->read_abs(boot, partition_first, 1)) return 0;
    const char *magic = "RSGPI001";
    for (unsigned i = 0; i < 8; i++) if (marker[i] != (uint8_t)magic[i]) return 0;
    if (zeal_partition_u64(marker + 8) != partition_first ||
        zeal_partition_u64(marker + 16) != partition_sectors ||
        zeal_partition_u64(marker + 24) != redsea ||
        zeal_partition_u64(marker + 32) != redsea ||
        zeal_partition_u64(marker + 40) != zeal_partition_u64(boot + 40) ||
        zeal_partition_u32(marker + 48) != ZEAL_PI_GROWTH_JOURNAL_SECTORS ||
        zeal_partition_u32(marker + 52) != zeal_partition_crc(marker, 52) ||
        boot[3] != 0x88 || boot[510] != 0x55 || boot[511] != 0xaa ||
        zeal_partition_u64(boot + 8) != 0 ||
        zeal_partition_u64(boot + 16) != redsea ||
        zeal_partition_u64(boot + 24) <= zeal_partition_u64(boot + 32) ||
        zeal_partition_u64(boot + 32) >= redsea)
        return 0;
    for (unsigned i = 56; i < 512; i++) if (marker[i]) return 0;
    *redsea_out = redsea;
    return 1;
}

static int zbd_reserve_pi_growth_journal(struct zeal_block_backend *backend) {
    uint64_t source_sectors = ZEAL_SRC_SECTS + ZEAL_SRC_SHADOW_SECTS;
    if (!backend || !backend->ready || !backend->lba_offset ||
        backend->redsea_lba || backend->source_a_sectors != ZEAL_SRC_SECTS ||
        backend->source_b_sectors != ZEAL_SRC_SHADOW_SECTS ||
        backend->sectors <= source_sectors + ZEAL_PI_GROWTH_RESERVED_SECTORS ||
        backend->source_a_lba != backend->sectors - source_sectors ||
        backend->source_b_lba != backend->source_a_lba + ZEAL_SRC_SECTS)
        return 0;
    if (backend->growth_journal_sectors)
        return backend->growth_journal_sectors == ZEAL_PI_GROWTH_JOURNAL_SECTORS &&
               backend->growth_journal_lba == backend->redsea_sectors;
    backend->redsea_sectors = backend->source_a_lba -
                              ZEAL_PI_GROWTH_RESERVED_SECTORS;
    backend->growth_journal_lba = backend->redsea_sectors;
    backend->growth_journal_sectors =
        (uint32_t)ZEAL_PI_GROWTH_JOURNAL_SECTORS;
    return zbd_bind(backend);
}

/* Bind a dedicated data partition as the entire ZealOS-visible block device.
 * The firmware FAT partition is therefore outside the logical LBA range used
 * by RedSea, the source banks, and user-facing block operations. */
static int zbd_bind_data_partition(const struct zeal_block_backend *device,
                                   const struct zeal_partition *partition) {
    const uint64_t source_sectors = ZEAL_SRC_SECTS + ZEAL_SRC_SHADOW_SECTS;
    const uint64_t required = ZEAL_RS_SECTS + source_sectors;
    struct zeal_block_backend view;
    if (!device || !partition || !device->device_sectors ||
        !device->read_abs || !device->write_abs ||
        !zeal_partition_range_valid(partition->first_lba,
                                    partition->sector_count,
                                    device->device_sectors) ||
        partition->sector_count < required)
        return 0;
    view = *device;
    view.sectors = partition->sector_count;
    view.lba_offset = partition->first_lba;
    view.redsea_lba = 0;
    /* Give the RedSea volume the full data partition except for the two
     * append-only source banks, which stay fixed at the end of the partition. */
    view.redsea_sectors = partition->sector_count - source_sectors;
    view.source_a_lba = view.redsea_sectors;
    view.source_a_sectors = ZEAL_SRC_SECTS;
    view.source_b_lba = view.source_a_lba + ZEAL_SRC_SECTS;
    view.source_b_sectors = ZEAL_SRC_SHADOW_SECTS;
    uint8_t boot[512];
    if (device->read_abs(boot, partition->first_lba, 1) && boot[3] == 0x88 &&
        boot[510] == 0x55 && boot[511] == 0xaa &&
        zeal_partition_u64(boot + 8) == 0 &&
        zeal_partition_u64(boot + 16) > 0 &&
        zeal_partition_u64(boot + 16) <= view.redsea_sectors)
        view.redsea_sectors = zeal_partition_u64(boot + 16);
    uint64_t pi_redsea = 0;
    int pi_marked_geometry =
        view.source_a_lba >= ZEAL_PI_GROWTH_RESERVED_SECTORS &&
        view.redsea_sectors == view.source_a_lba -
                               ZEAL_PI_GROWTH_RESERVED_SECTORS;
    if (pi_marked_geometry &&
        !zbd_pi_growth_marker_read(device, partition->first_lba,
                                   partition->sector_count, &pi_redsea))
        return 0;
    if (pi_marked_geometry) {
        view.redsea_sectors = pi_redsea;
        view.growth_journal_lba = pi_redsea;
        view.growth_journal_sectors =
            (uint32_t)ZEAL_PI_GROWTH_JOURNAL_SECTORS;
    }
    return zbd_bind(&view);
}

/* Read the raw MBR/GPT through the supplied device callbacks, locate the
 * unique ZealOS data type, and bind it as a partition-bounded logical device. */
static int zbd_discover_and_bind_data_partition(
    const struct zeal_block_backend *device) {
    struct zeal_partition parts[ZEAL_PARTITION_MAX];
    struct zeal_partition data;
    size_t count = 0;
    if (!device || !device->device_sectors || !device->read_abs ||
        zeal_partition_scan(zbd_partition_scan_read, (void *)device,
                            device->device_sectors, parts,
                            ZEAL_PARTITION_MAX, &count) != ZEAL_PARTITION_OK ||
        zeal_partition_find_data(parts, count, &data) != ZEAL_PARTITION_OK)
        return 0;
    return zbd_bind_data_partition(device, &data);
}

static int zbd_ready(void) {
    return g_zbd.ready && g_zbd.read_abs && g_zbd.write_abs;
}

static uint64_t zbd_capacity(void) {
    return zbd_ready() ? g_zbd.sectors : 0;
}

static int zbd_read_abs_many(void *buf, uint64_t sector, uint32_t count) {
    if (!buf || !count || !zbd_ready() || !g_zbd.max_sectors ||
        sector >= g_zbd.sectors ||
        count > g_zbd.sectors - sector)
        return 0;
    uint8_t *dst = (uint8_t *)buf;
    while (count) {
        uint32_t batch = count > g_zbd.max_sectors ?
                         g_zbd.max_sectors : count;
        if (!g_zbd.read_abs(dst, g_zbd.lba_offset + sector, batch)) return 0;
        dst += (size_t)batch * 512u;
        sector += batch;
        count -= batch;
    }
    return 1;
}

static int zbd_write_abs_many(const void *buf, uint64_t sector,
                             uint32_t count) {
    if (!buf || !count || !zbd_ready() || !g_zbd.max_sectors ||
        sector >= g_zbd.sectors ||
        count > g_zbd.sectors - sector)
        return 0;
    const uint8_t *src = (const uint8_t *)buf;
    while (count) {
        uint32_t batch = count > g_zbd.max_sectors ?
                         g_zbd.max_sectors : count;
        if (!g_zbd.write_abs(src, g_zbd.lba_offset + sector, batch)) return 0;
        src += (size_t)batch * 512u;
        sector += batch;
        count -= batch;
    }
    return 1;
}

static int zbd_volume_range_valid(uint64_t sector, uint32_t count) {
    return zbd_ready() && count && sector < g_zbd.redsea_sectors &&
           count <= g_zbd.redsea_sectors - sector;
}

static int zbd_read_volume(void *buf, uint64_t sector, uint32_t count) {
    if (!buf || !zbd_volume_range_valid(sector, count) ||
        g_zbd.redsea_lba > g_zbd.sectors ||
        sector > g_zbd.sectors - g_zbd.redsea_lba ||
        count > g_zbd.sectors - g_zbd.redsea_lba - sector)
        return 0;
    return zbd_read_abs_many(buf, g_zbd.redsea_lba + sector, count);
}

static int zbd_write_volume(const void *buf, uint64_t sector, uint32_t count) {
    if (!buf || !zbd_volume_range_valid(sector, count) ||
        g_zbd.redsea_lba > g_zbd.sectors ||
        sector > g_zbd.sectors - g_zbd.redsea_lba ||
        count > g_zbd.sectors - g_zbd.redsea_lba - sector)
        return 0;
    return zbd_write_abs_many(buf, g_zbd.redsea_lba + sector, count);
}

static int zbd_flush(void) {
    return zbd_ready() && g_zbd.flush && g_zbd.flush();
}
