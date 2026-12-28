#pragma once

#include "handoff.h"
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

/* Layout used by pinned ZealOS CMemE820.  Its U8 type plus three padding
 * bytes intentionally remains separate from Limine's U32 handoff type. */
struct zeal_mem_e820_compat {
    uint64_t base;
    int64_t length;
    uint8_t type;
    uint8_t pad[3];
} __attribute__((packed));

/* HolyC lays out CMemE820 as 8 + 8 + 1 + 3 bytes without C alignment. */
_Static_assert(sizeof(struct zeal_mem_e820_compat) == 20,
               "pinned CMemE820 compatibility record size");

static inline uint8_t zeal_mem_e820_type(uint32_t type) {
    switch (type) {
    case ZEAL_MEM_USABLE: return 1;     /* MEM_E820t_USABLE */
    case ZEAL_MEM_ACPI: return 3;       /* MEM_E820t_ACPI */
    case ZEAL_MEM_ACPI_NVS: return 4;   /* MEM_E820t_ACPI_NVS */
    case ZEAL_MEM_BAD: return 5;        /* MEM_E820t_BAD_MEM */
    case ZEAL_MEM_MODULES: return 7;    /* MEM_E820t_PERM_MEM */
    default: return 2;                  /* reserved / ARM64-owned ranges */
    }
}

static inline uint64_t zeal_mem_range_end(uint64_t base, uint64_t length) {
    if (!length || length > UINT64_MAX - base)
        return 0;
    return base + length;
}

static inline uint64_t zeal_mem_usable_contiguous_end(
    const struct zeal_handoff *h, uint64_t start) {
    uint64_t cursor = start;
    /* Join adjacent Limine usable records while refusing overlaps or holes. */
    for (uint32_t pass = 0; pass <= h->mem_count; pass++) {
        uint64_t next = cursor;
        for (uint32_t i = 0; i < h->mem_count; i++) {
            const struct zeal_mem_entry *entry = &h->mem[i];
            uint64_t end = zeal_mem_range_end(entry->base, entry->length);
            if (entry->type == ZEAL_MEM_USABLE && end &&
                entry->base <= cursor && end > next)
                next = end;
        }
        if (next == cursor)
            break;
        cursor = next;
    }
    return cursor;
}

/* Convert the Limine map to the unchanged ZealOS memory-report view.  The
 * E801 words are synthesized from contiguous usable ranges; the E820 table
 * retains every handoff range and its normalized stock type. */
static inline int zeal_mem_map_project(
    const struct zeal_handoff *h,
    struct zeal_mem_e820_compat *e820, size_t e820_capacity,
    uint16_t e801[2], uint64_t *bios_total) {
    if (!h || !e820 || !e801 || !bios_total ||
        h->revision < 2 || h->mem_count > ZEAL_MEM_MAX ||
        h->size < offsetof(struct zeal_handoff, mem) +
                      h->mem_count * sizeof(h->mem[0]) ||
        e820_capacity <= h->mem_count)
        return 0;

    uint64_t total_e820 = 0;
    for (uint32_t i = 0; i < h->mem_count; i++) {
        const struct zeal_mem_entry *entry = &h->mem[i];
        uint64_t end = zeal_mem_range_end(entry->base, entry->length);
        if (!end || entry->length > INT64_MAX)
            return 0;
        e820[i] = (struct zeal_mem_e820_compat){
            .base = entry->base,
            .length = (int64_t)entry->length,
            .type = zeal_mem_e820_type(entry->type),
        };
        if (entry->type == ZEAL_MEM_USABLE) {
            if (entry->length > (uint64_t)INT64_MAX - total_e820)
                total_e820 = INT64_MAX;
            else
                total_e820 += entry->length;
        }
    }
    e820[h->mem_count] = (struct zeal_mem_e820_compat){0};

    const uint64_t one_mib = 1ull << 20;
    const uint64_t sixteen_mib = 16ull << 20;
    uint64_t low_end = zeal_mem_usable_contiguous_end(h, one_mib);
    uint64_t high_end = zeal_mem_usable_contiguous_end(h, sixteen_mib);
    uint64_t low_bytes = low_end > one_mib ? (low_end < sixteen_mib ?
                          low_end : sixteen_mib) - one_mib : 0;
    uint64_t high_blocks = high_end > sixteen_mib ?
                           (high_end - sixteen_mib) >> 16 : 0;
    uint64_t low_kib = low_bytes >> 10;
    if (low_kib > 0x3c00)
        low_kib = 0x3c00;
    if (high_blocks > UINT16_MAX)
        high_blocks = UINT16_MAX;
    e801[0] = (uint16_t)low_kib;
    e801[1] = (uint16_t)high_blocks;

    uint64_t total_e801 = one_mib + ((uint64_t)e801[0] << 10) +
                          ((uint64_t)e801[1] << 16);
    *bios_total = total_e820 > total_e801 ? total_e820 : total_e801;
    return 1;
}
