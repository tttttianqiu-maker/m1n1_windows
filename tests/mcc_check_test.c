#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/mcc_check.h"

#define DRAM 0x10000000000ull
#define DSZ  0x400000000ull /* 16 GiB, J613 */
#define PG   0x4000ull

static void test_count(void)
{
    u32 v4 = 2, out = 99;
    u64 v8 = 4;
    u8 bad[2] = {1, 0};

    /* 4 and 8 bytes are both counts (aura 95e31266: widths differ per board) */
    assert(!mcc_check_count(&v4, 4, 1, &out) && out == 2);
    assert(!mcc_check_count(&v8, 8, 1, &out) && out == 4);
    /* the old `!ADT_GETPROP()` check took a missing or 2-byte count as 0 planes */
    out = 77;
    assert(mcc_check_count(NULL, 0, 1, &out) == -1 && out == 77);
    assert(mcc_check_count(bad, 2, 0, &out) == -1 && out == 77);
    /* range: below min, above INT32_MAX */
    v4 = 0;
    assert(mcc_check_count(&v4, 4, 1, &out) == -1);
    assert(!mcc_check_count(&v4, 4, 0, &out) && out == 0);
    v8 = 0x80000000ull;
    assert(mcc_check_count(&v8, 8, 0, &out) == -1);
    v8 = 0x7fffffffull;
    assert(!mcc_check_count(&v8, 8, 0, &out) && out == 0x7fffffff);
}

static void test_adt_range(void)
{
    struct mcc_range r = {0, 0};
    u64 v[2] = {DRAM + DSZ - 0x8000000, 0x4000000};

    assert(!mcc_check_adt_range(v, 16, DRAM, DSZ, PG, &r));
    assert(r.base == v[0] && r.size == v[1]);
    /* wrong length, empty, unaligned, below / past DRAM, wrapping */
    assert(mcc_check_adt_range(v, 8, DRAM, DSZ, PG, &r) == -1);
    v[1] = 0;
    assert(mcc_check_adt_range(v, 16, DRAM, DSZ, PG, &r) == -1);
    v[1] = 0x1000;
    assert(mcc_check_adt_range(v, 16, DRAM, DSZ, PG, &r) == -1);
    v[0] = DRAM - PG;
    v[1] = 2 * PG;
    assert(mcc_check_adt_range(v, 16, DRAM, DSZ, PG, &r) == -1);
    v[0] = DRAM + DSZ - PG;
    assert(mcc_check_adt_range(v, 16, DRAM, DSZ, PG, &r) == -1);
    v[0] = ~0ull & ~(PG - 1);
    v[1] = PG * 4;
    assert(mcc_check_adt_range(v, 16, DRAM, ~0ull - DRAM, PG, &r) == -1);
    v[0] = DRAM;
    v[1] = PG;
    assert(mcc_check_adt_range(v, 16, DRAM, DSZ, 0x3000, &r) == -1); /* page not a power of 2 */
    assert(mcc_check_adt_range(NULL, 16, DRAM, DSZ, PG, &r) == -1);
}

static void test_tz_window(void)
{
    struct mcc_range r = {0, 0};

    /* pages from the DRAM base, end inclusive (upstream decode) */
    assert(!mcc_check_tz_window(0x3fb800, 0x3fbfff, DRAM, DSZ, &r));
    assert(r.base == DRAM + 0x3fb800000ull && r.size == 0x800000);
    /* the two L2C_ERR_ADR values of builds 35/36 */
    assert(mcc_check_overlap(r.base, r.size, 0x103fbbdc140ull, 1));
    assert(!mcc_check_overlap(r.base, r.size, 0x103fc1f4600ull, 1));
    /* the same window with the DRAM base bits in the registers (absolute page numbers):
       OR decodes it as upstream m1n1 / aura do; an add read it 1 TiB higher, outside DRAM */
    assert(!mcc_check_tz_window((u32)(DRAM >> 12) + 0x3fb800, (u32)(DRAM >> 12) + 0x3fbfff, DRAM,
                                DSZ, &r));
    assert(r.base == DRAM + 0x3fb800000ull && r.size == 0x800000);
    /* disabled-slot leftovers and inverted bounds */
    assert(mcc_check_tz_window(0, 5, DRAM, DSZ, &r) == -1);
    assert(mcc_check_tz_window(5, 5, DRAM, DSZ, &r) == -1);
    assert(mcc_check_tz_window(6, 5, DRAM, DSZ, &r) == -1);
    /* a wrong register layout reads a window past the 16 GiB */
    assert(mcc_check_tz_window(0x3fff00, 0x400000, DRAM, DSZ, &r) == -2);
    assert(mcc_check_tz_window(0xfffffff0u, 0xffffffffu, DRAM, DSZ, &r) == -2);
    /* the last page of DRAM is still inside */
    assert(!mcc_check_tz_window(0x3ffffe, 0x3fffff, DRAM, DSZ, &r));
    assert(r.base + r.size == DRAM + DSZ);
}

static void test_cover(void)
{
    struct mcc_range win[2] = {{DRAM + 0x3f0000000ull, 0x8000000}, {DRAM + 0x3fc000000ull, 0x2000000}};
    struct mcc_range need[2] = {{DRAM + 0x3f0004000ull, 0x4000000}, {DRAM + 0x3fc000000ull, 0x2000000}};

    assert(mcc_check_windows_cover(win, 2, need, 2));
    assert(mcc_check_windows_cover(win, 2, need, 0));
    /* a carveout straddling the end of its window, one with no window at all */
    need[0].size = 0x8000000;
    assert(!mcc_check_windows_cover(win, 2, need, 2));
    need[0] = (struct mcc_range){DRAM + 0x100000000ull, 0x4000};
    assert(!mcc_check_windows_cover(win, 2, need, 1));
    assert(!mcc_check_windows_cover(win, 0, need, 1));
    /* split across two adjacent windows does not count as covered */
    struct mcc_range adj[2] = {{0x1000, 0x1000}, {0x2000, 0x1000}};
    struct mcc_range span = {0x1800, 0x1000};
    assert(!mcc_check_windows_cover(adj, 2, &span, 1));
}

static void test_overlap(void)
{
    assert(mcc_check_overlap(0x1000, 0x1000, 0x1fff, 1));
    assert(!mcc_check_overlap(0x1000, 0x1000, 0x2000, 1));
    assert(!mcc_check_overlap(0x2000, 1, 0x1000, 0x1000));
    assert(mcc_check_overlap(0x1000, 0x1000, 0x0, 0x1001));
    assert(!mcc_check_overlap(0x1000, 0, 0x1000, 0x10));
    assert(mcc_check_overlap(~0ull - 0x10, 0x10, ~0ull - 1, 1)); /* no wrap at the top */
    assert(!mcc_check_overlap(0, 0x10, ~0ull - 0x10, 0x10));

    /* the J613 DCP / DCPEXT __OS_LOG at stage-1 base + 0x120000 / + 0x140000 (aura
     * dda282e6) against an image whose .bss runs from +0x114000 to +0x184000 */
    u64 base = 0x1000281c000ull;
    struct mcc_range areas[3] = {
        {base, 0x114000},            /* text + data */
        {base + 0x114000, 0x70000},  /* bss */
        {base + 0x184000, 0x28000},  /* stacks */
    };
    assert(mcc_check_first_overlap(areas, 3, base + 0x120000, 0x20000) == 1);
    assert(mcc_check_first_overlap(areas, 3, base + 0x140000, 0x20000) == 1);
    assert(mcc_check_first_overlap(areas, 3, base + 0x1ac000, 0x20000) == -1);
    assert(mcc_check_first_overlap(areas, 3, base + 0x100000, 0x20000) == 0);
}

static void test_tune_names(void)
{
    assert(M3_TUNE_ALL == 0xff);
    assert(!strcmp(mcc_check_m3_tune_name(0), "p-chickens"));
    assert(!strcmp(mcc_check_m3_tune_name(4), "cntrdir"));
    assert(!strcmp(mcc_check_m3_tune_name(7), "acc-bp"));
    assert(!mcc_check_m3_tune_name(8));
    for (u32 i = 0; i < M3_TUNE_COUNT; i++)
        for (u32 j = i + 1; j < M3_TUNE_COUNT; j++)
            assert(strcmp(mcc_check_m3_tune_name(i), mcc_check_m3_tune_name(j)));
}

int main(void)
{
    test_count();
    test_adt_range();
    test_tz_window();
    test_cover();
    test_overlap();
    test_tune_names();
    printf("mcc_check_test: OK\n");
    return 0;
}
