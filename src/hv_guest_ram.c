/* SPDX-License-Identifier: MIT */

#include "hv_guest_ram.h"

#if defined(HV_GUEST_RAM_HOST_TEST) || defined(VNET_HOST_TEST) || defined(VNVME_HOST_TEST)
u64 hv_ipa_to_pa(u64 ipa);
u64 hv_guest_ram_test_dram_base = 0, hv_guest_ram_test_dram_size = ~0ULL;
#define DRAM_BASE hv_guest_ram_test_dram_base
#define DRAM_SIZE hv_guest_ram_test_dram_size
#else
#include "hv.h"
#include "memory.h"
#include "utils.h"
/* m1n1 maps all of DRAM 1:1 from ram_base (memory.c: mmu_add_default_mappings) */
#define DRAM_BASE ram_base
#define DRAM_SIZE mem_size_actual
#endif

bool hv_guest_ram_range_ok(u64 dram_base, u64 dram_size, u64 pa, u64 len)
{
    if (!len || pa < dram_base || pa + len < pa)
        return false;
    u64 off = pa - dram_base;
    return off < dram_size && len <= dram_size - off;
}

void *hv_guest_ram_ptr(u64 ipa, u64 len)
{
    if (!len || len > HV_GUEST_RAM_PAGE || (ipa & (HV_GUEST_RAM_PAGE - 1)) + len > HV_GUEST_RAM_PAGE)
        return NULL;
    u64 pa = hv_ipa_to_pa(ipa);
    if (!pa || !hv_guest_ram_range_ok(DRAM_BASE, DRAM_SIZE, pa, len))
        return NULL;
    return (void *)(uintptr_t)pa;
}
