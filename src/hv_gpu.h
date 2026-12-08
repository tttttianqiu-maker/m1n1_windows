/* SPDX-License-Identifier: MIT */
#ifndef HV_GPU_H
#define HV_GPU_H

#include "types.h"

/*
 * `j613 gpu probe on` (P_HV_GPU, proxy opcode 0xc2d): what iBoot left of the J613's GPU
 * (T8122, AGX G15G), for the Windows GPU feasibility study (docs/J613-R4-gpu.md).
 *
 *   op 1 REPORT(guest_base, guest_end)  Logs "gpu:" lines: the /arm-io/sgx and /arm-io/gfx-asc
 *        nodes (compatible, translated reg windows, interrupts, metadata), the four UAT
 *        regions and every gfx-asc firmware segment with where each lies (Windows' RAM or
 *        not), the segment layout (14.x/26.x or 27.2), the loaded firmware's image-info
 *        header and RTKit version (guarded reads of plain DRAM only, never a carveout), and
 *        the GPU power state from PMGR (read-only PS register reads, as
 *        pmgr_adt_power_is_on() already does for the display report).
 *        No GPU or ASC MMIO, no power change, no mapping, no write of any kind.
 *
 * Returns a mask of HV_GPU_F_* (gpu_facts.h), or 0 for an unknown op.
 */
#define HV_GPU_OP_REPORT 1

u64 hv_gpu_call(u64 op, u64 arg1, u64 arg2);

#endif
