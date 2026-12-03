/* SPDX-License-Identifier: MIT */

#ifndef HV_SGI_PENDING_H
#define HV_SGI_PENDING_H

#ifdef HV_SGI_PENDING_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
typedef uint64_t u64;
#else
#include "types.h"
#endif

typedef void (*hv_sgi_ack_fn)(void *opaque);

u32 hv_sgi_ack_and_take_pending(u32 *pending_mask, hv_sgi_ack_fn acknowledge, void *opaque);

/*
 * Does an ICC_SGI1R_EL1 write `sgi1r` target the PE with MPIDR `mpidr` (`self`: the PE
 * that wrote it)? Arm IHI 0069, ICC_SGI1R_EL1: IRM (bit 40) = 1 targets every PE but the
 * sender; otherwise the PE must match Aff3.Aff2.Aff1 and have TargetList bit
 * (Aff0 - 16 * RS) set, RS being bits 47:44. An empty TargetList targets nobody.
 */
bool hv_sgi1r_targets_pe(u64 sgi1r, u64 mpidr, bool self);

#endif
