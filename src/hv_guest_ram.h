/* SPDX-License-Identifier: MIT */
/*
 * Guest RAM for the device models that DMA on the guest's behalf (hv_vnet.c virtqueues,
 * hv_nvme_queue.c SQ/CQ entries and PRPs).
 *
 * hv_ipa_to_pa() resolves every hardware stage-2 mapping, and stage 2 maps all /arm-io MMIO
 * ranges 1:1 as hardware too (proxyclient hv.init: "Map MMIO ranges as HW by default"). A
 * descriptor or PRP that names an MMIO IPA would make m1n1 memcpy() into device registers at
 * EL2 (an SError on Apple SoCs). Guest RAM in every layout (config/j313-guest-layout.json,
 * config/j613-guest-layout.json: phys_base..ram_end and the low-memory window's backing) is
 * DRAM, and stage 2 maps DRAM only where it belongs to the guest (m1n1's own image and heap
 * and the TrustZone carveouts are not mapped), so "the stage-2 target lies in DRAM" is
 * exactly "the address is guest RAM".
 */
#ifndef HV_GUEST_RAM_H
#define HV_GUEST_RAM_H

#if defined(HV_GUEST_RAM_HOST_TEST) || defined(VNET_HOST_TEST) || defined(VNVME_HOST_TEST)
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint64_t u64;
/* host tests: the "DRAM" window guest pointers must fall in (default: everything) */
extern u64 hv_guest_ram_test_dram_base, hv_guest_ram_test_dram_size;
#else
#include "types.h"
#endif

#define HV_GUEST_RAM_PAGE 0x1000ULL

/* [pa, pa + len) is non-empty and lies inside [dram_base, dram_base + dram_size) */
bool hv_guest_ram_range_ok(u64 dram_base, u64 dram_size, u64 pa, u64 len);

/*
 * EL2 pointer to guest RAM [ipa, ipa + len), or NULL when the range is empty, crosses a
 * 4 KiB page, is not mapped, or is mapped to anything but DRAM (MMIO).
 */
void *hv_guest_ram_ptr(u64 ipa, u64 len);

#endif
