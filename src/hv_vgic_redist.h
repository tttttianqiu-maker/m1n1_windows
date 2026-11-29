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

#endif
