/* SPDX-License-Identifier: MIT */

#include "hv_sgi_pending.h"

u32 hv_sgi_ack_and_take_pending(u32 *pending_mask, hv_sgi_ack_fn acknowledge, void *opaque)
{
    acknowledge(opaque);
    return __atomic_exchange_n(pending_mask, 0, __ATOMIC_ACQ_REL);
}

bool hv_sgi1r_targets_pe(u64 sgi1r, u64 mpidr, bool self)
{
    if (sgi1r & (1ULL << 40)) /* IRM: all PEs but self */
        return !self;

    u32 aff0 = mpidr & 0xff;
    u32 rs = (sgi1r >> 44) & 0xf;
    u32 targets = sgi1r & 0xffff;

    if (((mpidr >> 8) & 0xff) != ((sgi1r >> 16) & 0xff))  /* Aff1 */
        return false;
    if (((mpidr >> 16) & 0xff) != ((sgi1r >> 32) & 0xff)) /* Aff2 */
        return false;
    if (((mpidr >> 32) & 0xff) != ((sgi1r >> 48) & 0xff)) /* Aff3 */
        return false;
    if (aff0 / 16 != rs)
        return false;
    return targets & (1u << (aff0 % 16));
}
