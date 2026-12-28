#include <stdio.h>
#include <string.h>

#include "../src/memory_map_compat.h"

static int fail(const char *what) {
    fprintf(stderr, "FAIL stock memory-map projection: %s\n", what);
    return 1;
}

int main(void) {
    struct zeal_handoff h;
    struct zeal_mem_e820_compat e820[ZEAL_MEM_MAX + 1];
    uint16_t e801[2];
    uint64_t total;

    memset(&h, 0, sizeof(h));
    h.revision = 2;
    h.mem_count = 3;
    h.size = (uint32_t)(offsetof(struct zeal_handoff, mem) +
                        h.mem_count * sizeof(h.mem[0]));
    h.mem[0] = (struct zeal_mem_entry){0, 1ull << 20, ZEAL_MEM_USABLE, 0};
    h.mem[1] = (struct zeal_mem_entry){1ull << 20, 15ull << 20,
                                       ZEAL_MEM_USABLE, 0};
    h.mem[2] = (struct zeal_mem_entry){16ull << 20, 64ull << 20,
                                       ZEAL_MEM_USABLE, 0};
    if (!zeal_mem_map_project(&h, e820, ZEAL_MEM_MAX + 1, e801, &total))
        return fail("reject valid contiguous map");
    if (e801[0] != 0x3c00 || e801[1] != 1024)
        return fail("E801 contiguous KiB and 64-KiB units");
    if (total != 80ull << 20)
        return fail("stock MemBIOSTotal projection");
    if (e820[0].base != 0 || e820[1].base != 1ull << 20 ||
        e820[2].type != 1 || e820[3].type || e820[3].length)
        return fail("E820 layout and zero terminator");

    memset(&h, 0, sizeof(h));
    h.revision = 2;
    h.mem_count = 4;
    h.size = (uint32_t)(offsetof(struct zeal_handoff, mem) +
                        h.mem_count * sizeof(h.mem[0]));
    h.mem[0] = (struct zeal_mem_entry){1ull << 20, 7ull << 20,
                                       ZEAL_MEM_USABLE, 0};
    h.mem[1] = (struct zeal_mem_entry){8ull << 20, 8ull << 20,
                                       ZEAL_MEM_RESERVED, 0};
    h.mem[2] = (struct zeal_mem_entry){16ull << 20, 2ull << 20,
                                       ZEAL_MEM_KERNEL, 0};
    h.mem[3] = (struct zeal_mem_entry){18ull << 20, 14ull << 20,
                                       ZEAL_MEM_USABLE, 0};
    if (!zeal_mem_map_project(&h, e820, ZEAL_MEM_MAX + 1, e801, &total))
        return fail("reject valid discontiguous map");
    if (e801[0] != 7 * 1024 || e801[1] != 0)
        return fail("stop legacy E801 extents at the first hole");
    if (e820[1].type != 2 || e820[2].type != 2 ||
        total != (7ull << 20) + (14ull << 20))
        return fail("preserve reserved types and count usable bytes");

    h.mem_count = ZEAL_MEM_MAX;
    h.size = sizeof(h);
    memset(h.mem, 0, sizeof(h.mem));
    for (uint32_t i = 0; i < ZEAL_MEM_MAX; i++)
        h.mem[i] = (struct zeal_mem_entry){(uint64_t)i << 20, 1ull << 20,
                                           ZEAL_MEM_USABLE, 0};
    if (!zeal_mem_map_project(&h, e820, ZEAL_MEM_MAX + 1, e801, &total) ||
        e820[ZEAL_MEM_MAX].type || e820[ZEAL_MEM_MAX].length)
        return fail("terminate a full-capacity handoff map");

    h.size = (uint32_t)offsetof(struct zeal_handoff, mem);
    if (zeal_mem_map_project(&h, e820, ZEAL_MEM_MAX + 1, e801, &total))
        return fail("reject truncated handoff map");
    h.size = sizeof(h);
    h.mem[0] = (struct zeal_mem_entry){UINT64_MAX - 8, 16,
                                       ZEAL_MEM_USABLE, 0};
    h.mem_count = 1;
    h.size = (uint32_t)(offsetof(struct zeal_handoff, mem) +
                        sizeof(h.mem[0]));
    if (zeal_mem_map_project(&h, e820, ZEAL_MEM_MAX + 1, e801, &total))
        return fail("reject overflowing physical range");

    puts("PASS stock E801/E820 projection from Limine memory map");
    return 0;
}
