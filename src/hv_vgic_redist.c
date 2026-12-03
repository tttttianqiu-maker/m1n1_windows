/* SPDX-License-Identifier: MIT */

#include "hv_vgic_redist.h"

bool hv_vgic_redist_decode(u64 addr, u64 base, u32 num_cpus,
                           struct hv_vgic_redist_addr *out)
{
    if (!out || !num_cpus || addr < base)
        return false;

    u64 offset = addr - base;
    u64 cpu = offset / HV_VGIC_REDIST_STRIDE;
    if (cpu >= num_cpus)
        return false;

    out->cpu = cpu;
    out->reg = offset % HV_VGIC_REDIST_STRIDE;
    return true;
}

/*
 * Writable: EnableLPIs, DPG0, DPG1NS. DPG1S is RAZ/WI (GICD_CTLR.DS = 1), CES and IR are
 * read-only ones (as m1n1 always reported them), the rest is RES0. RWP (bit 3) and UWP
 * (bit 31) are read-only status bits that read as zero here: the emulation applies every
 * write before the trap returns, so no write is ever pending. (The old code wrote
 * "RWP" into bit 31, i.e. reported UWP set forever, and let a guest store bit 3.)
 */
u32 hv_vgic_redist_ctlr_write(u32 val)
{
    return (val & (HV_GICR_CTLR_ENABLE_LPIS | HV_GICR_CTLR_DPG0 | HV_GICR_CTLR_DPG1NS)) |
           HV_GICR_CTLR_CES | HV_GICR_CTLR_IR;
}

/*
 * ChildrenAsleep is read-only and reports the redistributor quiescent once ProcessorSleep is
 * set (Linux gic_enable_redist() waits for it in both directions). Nothing here is ever in
 * flight, so it follows ProcessorSleep at once. The register used to store the guest's value
 * verbatim: ProcessorSleep = 1 read back ChildrenAsleep = 0, and a guest waiting for the
 * redistributor to go to sleep waited forever.
 */
u32 hv_vgic_redist_waker_write(u32 val)
{
    return (val & HV_GICR_WAKER_PROCESSOR_SLEEP)
               ? HV_GICR_WAKER_PROCESSOR_SLEEP | HV_GICR_WAKER_CHILDREN_ASLEEP
               : 0;
}

u32 hv_vgic_prio_reg_write(u32 old, u32 byte, int width, u64 val)
{
    u32 bytes = width >= 2 ? 4 : 1u << (width < 0 ? 0 : width);

    if (byte > 3)
        return old;
    if (byte + bytes > 4)
        bytes = 4 - byte;
    u32 mask = bytes >= 4 ? 0xffffffffu : ((1u << (8 * bytes)) - 1) << (8 * byte);
    return (old & ~mask) | (((u32)val << (8 * byte)) & mask);
}

u64 hv_vgic_prio_reg_read(u32 reg, u32 byte, int width)
{
    u32 bytes = width >= 2 ? 4 : 1u << (width < 0 ? 0 : width);

    if (byte > 3)
        return 0;
    u32 v = reg >> (8 * byte);
    if (bytes + byte < 4)
        v &= (1u << (8 * bytes)) - 1;
    return v;
}

bool hv_vgic_dist_prio_slot(u32 intid, u32 *reg, u32 *byte)
{
    if (!reg || !byte || intid / 4 >= HV_GICD_IPRIORITYR_REGS)
        return false;
    *reg = intid / 4;
    *byte = intid % 4;
    return true;
}

u32 hv_vgic_redist_icenabler0_write(u32 enabled, u32 val)
{
    return enabled & ~val;
}
