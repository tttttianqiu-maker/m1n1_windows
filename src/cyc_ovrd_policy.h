/* SPDX-License-Identifier: MIT */

#ifndef CYC_OVRD_POLICY_H
#define CYC_OVRD_POLICY_H

#include <stdint.h>

/*
 * Values written to SYS_IMP_APL_CYC_OVRD on cores with the cyc_ovrd feature.
 * Pure functions so the host tests can check them; the bit layout must match
 * cpu_regs.h (chickens.c asserts that).
 *
 * CYC_OVRD_DISABLE_WFI_RET is per-core state that survives a core stop/start:
 * cpu_sleep() sets it, and a core started again afterwards loses most of its
 * register file in WFI and can come back at RVBAR. Upstream m1n1 clears it at
 * CPU init (c22ca847, Sven Peter, MIT at the time, 2026-07-09).
 */

#define CYC_OVRD_POLICY_FIQ_MODE_MASK    (UINT64_C(3) << 20)
#define CYC_OVRD_POLICY_IRQ_MODE_MASK    (UINT64_C(3) << 22)
#define CYC_OVRD_POLICY_WFI_MODE_MASK    (UINT64_C(3) << 24)
#define CYC_OVRD_POLICY_WFI_MODE(x)      ((uint64_t)(x) << 24)
#define CYC_OVRD_POLICY_DISABLE_WFI_RET  (UINT64_C(1) << 0)
#define CYC_OVRD_POLICY_WFI_MODE_CORE_UP 2

/* init_cpu(): unmask external IRQ/FIQ, WFI mode "core up" (2), WFI retention on. */
static inline uint64_t cyc_ovrd_init_value(uint64_t value)
{
    value &= ~(CYC_OVRD_POLICY_FIQ_MODE_MASK | CYC_OVRD_POLICY_IRQ_MODE_MASK |
               CYC_OVRD_POLICY_WFI_MODE_MASK | CYC_OVRD_POLICY_DISABLE_WFI_RET);
    return value | CYC_OVRD_POLICY_WFI_MODE(CYC_OVRD_POLICY_WFI_MODE_CORE_UP);
}

/* Guest entry: WFI mode 2 with retention on; IRQ/FIQ modes are left alone. */
static inline uint64_t cyc_ovrd_guest_wfi_value(uint64_t value)
{
    value &= ~(CYC_OVRD_POLICY_WFI_MODE_MASK | CYC_OVRD_POLICY_DISABLE_WFI_RET);
    return value | CYC_OVRD_POLICY_WFI_MODE(CYC_OVRD_POLICY_WFI_MODE_CORE_UP);
}

#endif
