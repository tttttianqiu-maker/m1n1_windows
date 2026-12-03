/* SPDX-License-Identifier: MIT */

#ifndef MMU_SECONDARY_POLICY_H
#define MMU_SECONDARY_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#define MMU_SECONDARY_POLICY_SCTLR_M (UINT64_C(1) << 0)
#define MMU_SECONDARY_POLICY_SCTLR_C (UINT64_C(1) << 2)

/*
 * mmu_secondary_setup() invalidates the core's own stack before turning the
 * MMU and caches on (upstream m1n1 954f80c6). That is only safe while this
 * core still runs uncached (MMU and D-cache off): then its live stack is in
 * DRAM and any cached copy of the range is stale. With caches already on, an
 * invalidate would throw away the live stack frame.
 */
static inline bool mmu_secondary_stack_needs_invalidate(uint64_t sctlr, const void *stack)
{
    return stack && !(sctlr & (MMU_SECONDARY_POLICY_SCTLR_M | MMU_SECONDARY_POLICY_SCTLR_C));
}

#endif
