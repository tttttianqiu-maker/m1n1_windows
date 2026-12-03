/* SPDX-License-Identifier: MIT */

#ifndef HV_VGIC_REDIST_H
#define HV_VGIC_REDIST_H

#ifdef HV_VGIC_REDIST_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

#define HV_VGIC_REDIST_STRIDE 0x20000ULL

struct hv_vgic_redist_addr {
    u32 cpu;
    u64 reg;
};

bool hv_vgic_redist_decode(u64 addr, u64 base, u32 num_cpus,
                           struct hv_vgic_redist_addr *out);

/* GICR_CTLR fields (Arm IHI 0069, GICR_CTLR; Linux arm-gic-v3.h GICR_CTLR_*) */
#define HV_GICR_CTLR_ENABLE_LPIS (1u << 0)
#define HV_GICR_CTLR_CES         (1u << 1)
#define HV_GICR_CTLR_IR          (1u << 2)
#define HV_GICR_CTLR_RWP         (1u << 3)
#define HV_GICR_CTLR_DPG0        (1u << 24)
#define HV_GICR_CTLR_DPG1NS      (1u << 25)
#define HV_GICR_CTLR_DPG1S       (1u << 26)
#define HV_GICR_CTLR_UWP         (1u << 31)

/* the GICR_CTLR value a guest write of `val` leaves (and reads back) */
u32 hv_vgic_redist_ctlr_write(u32 val);

/* GICR_WAKER: ProcessorSleep (bit 1) is written, ChildrenAsleep (bit 2) follows it */
#define HV_GICR_WAKER_PROCESSOR_SLEEP (1u << 1)
#define HV_GICR_WAKER_CHILDREN_ASLEEP (1u << 2)
u32 hv_vgic_redist_waker_write(u32 val);

/*
 * GICD_IPRIORITYR<n> / GICR_IPRIORITYR<n> are byte-accessible (Arm IHI 0069, register
 * descriptions of GICD_IPRIORITYR<n> and GICR_IPRIORITYR<n>; Linux KVM vgic-mmio-v3.c
 * registers both with VGIC_ACCESS_32bit | VGIC_ACCESS_8bit, and Linux gic_irq_set_prio()
 * writes them with writeb_relaxed()). `byte` is the offset of the access inside the
 * 32-bit register (0..3), `width` the access size as log2 bytes (0 = 8-bit, 2 = 32-bit).
 * A write replaces only the bytes it covers; a read returns the covered bytes at bit 0.
 */
u32 hv_vgic_prio_reg_write(u32 old, u32 byte, int width, u64 val);
u64 hv_vgic_prio_reg_read(u32 reg, u32 byte, int width);

/*
 * Where the priority of INTID `intid` lives in the distributor's IPRIORITYR array
 * (GICD_IPRIORITYR<n> at 0x400 + 4n holds INTIDs 4n..4n+3, Arm IHI 0069). False for INTIDs
 * the array does not hold (n >= HV_GICD_IPRIORITYR_REGS, i.e. 1020..1023 and up).
 */
#define HV_GICD_IPRIORITYR_REGS 255u
bool hv_vgic_dist_prio_slot(u32 intid, u32 *reg, u32 *byte);

/*
 * GICR_ICENABLER0 write: a 1 disables that SGI/PPI, a 0 has no effect; reads of
 * GICR_ISENABLER0 and GICR_ICENABLER0 both return the enable state (Arm IHI 0069).
 */
u32 hv_vgic_redist_icenabler0_write(u32 enabled, u32 val);

#endif
