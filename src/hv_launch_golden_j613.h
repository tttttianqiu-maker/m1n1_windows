/* SPDX-License-Identifier: MIT */

#ifndef HV_LAUNCH_GOLDEN_J613_H
#define HV_LAUNCH_GOLDEN_J613_H

#include "hv_launch_j313.h" /* HV_J613_TARGET, shared CPU masks */
#include "hv_launch_preflight.h"

/* Guest RAM bounds for the BOOT_RAM_SIZE range rule. The upper bound is the
 * configured layout (ram_end - phys_base); the lower bound is the end of the
 * highest fixed region (the low-memory backing window), below which the
 * layout itself would not fit. The exact value follows iBoot's mem_size. */
#define HV_J613_GUEST_RAM_BASE     0x10050000000ULL
#define HV_J613_GUEST_RAM_SIZE_MIN 0x90000000ULL
#define HV_J613_GUEST_RAM_SIZE_MAX 0x370000000ULL

/* Launch invariants for the J613 (MacBook Air M3, T8122) standalone path,
 * derived from config/j613-guest-layout.json and the assisted J613 launch
 * (run_uefi.py). Unlike J313 there is no captured eight-core golden blob yet:
 * the values below are the layout plus the CPU register image that
 * hv_init()/hv_prepare_guest_cpu_state() establish on every Apple core. */
bool hv_launch_golden_j613_init(
    struct hv_contract_snapshot out[HV_LAUNCH_PREFLIGHT_BLOCKING_CHECKPOINTS],
    bool apple_input_declared);

extern const struct hv_contract_schema HV_J613_STANDALONE_PRE_INIT_SCHEMA;
extern const struct hv_contract_schema HV_J613_STANDALONE_CONTRACT_SCHEMA;

#endif
