/* SPDX-License-Identifier: MIT */

#ifndef __CHICKENS_H__
#define __CHICKENS_H__

#include "types.h"

void init_cpu(void);

/*
 * Opt-in T8122 (M3) tuning, one piece of upstream/aura features_m3 per bit
 * (M3_TUNE_* in mcc_check.h; `j613 m3 <name>`, proxy P_HV_M3_TUNE). Default 0.
 * m3_tune_set() applies the mask on the calling CPU at once; secondaries pick it
 * up in init_cpu() when they start (hv_init), so set it before hv.init().
 */
extern u32 m3_tune_mask;
int m3_tune_set(u32 mask);

#endif
