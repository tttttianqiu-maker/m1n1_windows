/* SPDX-License-Identifier: MIT */
#ifndef HV_POWEROFF_H
#define HV_POWEROFF_H

#include "spmi.h"
#include "types.h"

/*
 * `j613 poweroff on` (P_HV_POWEROFF_MODE before the guest starts, off by default): the
 * guest's PSCI SYSTEM_OFF turns the Mac off the way Linux macsmc-reboot does
 * (poweroff_proto.h) instead of rebooting it. Returns the mode now in effect (0/1).
 */
int hv_poweroff_set_mode(u64 mode);

/* PSCI SYSTEM_OFF: returns only if the power-off did not happen (mode off or a failure). */
void hv_poweroff_system(void);

/* hv_j613_rtc_hw.c: the primary PMU on its SPMI bus, ADT-checked. NULL if not found. */
spmi_dev_t *hv_j613_pmu_open(u8 *addr, const char *who);

#endif
