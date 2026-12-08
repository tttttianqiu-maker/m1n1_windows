/* SPDX-License-Identifier: MIT */

#include "mcc_check.h"

#ifdef MCC_CHECK_HOST_TEST
#include <string.h>
#else
#include "string.h"
#endif

#define MCC_INT32_MAX 0x7fffffffu

int mcc_check_count(const void *value, u32 len, u32 min, u32 *out)
{
    u64 count;

    if (!value || !out)
        return -1;
    if (len == sizeof(u32)) {
        u32 v;
        memcpy(&v, value, sizeof(v));
        count = v;
    } else if (len == sizeof(u64)) {
        memcpy(&count, value, sizeof(count));
    } else {
        return -1;
    }
    if (count < min || count > MCC_INT32_MAX)
        return -1;
    *out = (u32)count;
    return 0;
}

int mcc_check_adt_range(const void *value, u32 len, u64 dram_base, u64 dram_size, u64 page,
                        struct mcc_range *out)
{
    u64 r[2];

    if (!value || !out || len != sizeof(r) || !page || (page & (page - 1)))
        return -1;
    if (dram_base > UINT64_MAX - dram_size)
        return -1;
    memcpy(r, value, sizeof(r));
    if (!r[1] || r[0] < dram_base || r[0] > UINT64_MAX - r[1] ||
        r[0] + r[1] > dram_base + dram_size || ((r[0] | r[1]) & (page - 1)))
        return -1;
    out->base = r[0];
    out->size = r[1];
    return 0;
}

int mcc_check_tz_window(u32 start_reg, u32 end_reg, u64 dram_base, u64 dram_size,
                        struct mcc_range *out)
{
    if (!out || !start_reg || end_reg <= start_reg)
        return -1;
    /*
     * OR, not add, as upstream m1n1 and aura 416c096b (T8122) decode it: the register may
     * hold the page number with or without the DRAM base bits (0x10000000 pages on T8122);
     * an add counted the base twice for the absolute form and read a valid window as
     * "outside DRAM". u32 page numbers << 12 stay below 2^44, so the shift cannot wrap.
     */
    u64 start = dram_base | ((u64)start_reg << 12);
    u64 end = dram_base | (((u64)end_reg + 1) << 12);
    if (dram_base > UINT64_MAX - dram_size || start < dram_base || end > dram_base + dram_size)
        return -2;
    out->base = start;
    out->size = end - start;
    return 0;
}

bool mcc_check_windows_cover(const struct mcc_range *win, size_t nwin, const struct mcc_range *need,
                             size_t nneed)
{
    for (size_t i = 0; i < nneed; i++) {
        bool covered = false;
        for (size_t j = 0; j < nwin && !covered; j++)
            covered = need[i].base >= win[j].base && need[i].size <= win[j].size &&
                      need[i].base - win[j].base <= win[j].size - need[i].size;
        if (!covered)
            return false;
    }
    return true;
}

bool mcc_check_overlap(u64 a, u64 asz, u64 b, u64 bsz)
{
    if (!asz || !bsz)
        return false;
    /* a < b + bsz and b < a + asz, without overflowing either sum */
    return (a >= b ? a - b < bsz : b - a < asz);
}

int mcc_check_first_overlap(const struct mcc_range *r, size_t n, u64 base, u64 size)
{
    for (size_t i = 0; i < n; i++)
        if (mcc_check_overlap(r[i].base, r[i].size, base, size))
            return (int)i;
    return -1;
}

static const char *const m3_tune_names[M3_TUNE_COUNT] = {
    "p-chickens", "e-chickens", "dc-mva", "siq", "cntrdir", "wfi-ret", "nex-pg", "acc-bp",
};

const char *mcc_check_m3_tune_name(u32 index)
{
    return index < M3_TUNE_COUNT ? m3_tune_names[index] : NULL;
}
