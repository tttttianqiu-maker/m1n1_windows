/* SPDX-License-Identifier: MIT */
#ifndef HV_ADT_WINDOW_H
#define HV_ADT_WINDOW_H

/*
 * hv_start() maps m1n1's EL2 ADT into the guest at a fixed IPA (smp.h ADT_EL2_36_BIT /
 * ADT_EL2_42_BIT) so an EL1 kernel can patch it. On T8122 that IPA, 0x5300000000, is also
 * where hv_dchid_init() hooks the guest's AVHD page (keyboard/trackpad, battery registers
 * at +0x100). hv_map_hw() there replaces the hook's stage-2 entry, so the guest reads ADT
 * bytes instead of trapping. The guest on J613 (Mu) uses its own ADT copy and never this
 * window, so hv_start() leaves the ADT unmapped whenever it would cover a reserved guest
 * MMIO range.
 */

#ifdef HV_ADT_WINDOW_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint64_t u64;
#else
#include "types.h"
#endif

/* [a, a + alen) and [b, b + blen) share at least one byte (no wrap past 2^64) */
static inline bool hv_ipa_ranges_overlap(u64 a, u64 alen, u64 b, u64 blen)
{
    return alen && blen && a < b + blen && b < a + alen;
}

/*
 * May the EL2 ADT be mapped into the guest at [adt_base, adt_base + adt_size)?
 * reserved/reserved_size: a guest MMIO range that m1n1 emulates there (size 0 = none).
 */
static inline bool hv_el2_adt_guest_map_ok(u64 adt_base, u64 adt_size, u64 reserved,
                                           u64 reserved_size)
{
    return !hv_ipa_ranges_overlap(adt_base, adt_size, reserved, reserved_size);
}

#endif
