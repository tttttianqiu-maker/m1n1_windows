/* SPDX-License-Identifier: MIT */
#ifndef HV_LID_H
#define HV_LID_H

#include "types.h"

/*
 * J613 lid switch + power button for Windows (`j613 lid on|poll`, P_HV_LID_MODE): SMC
 * lid/button state (Linux macsmc-input) served to the guest's ACPI LID0/PWRB through the
 * AVHD page at DCHID_LID_BASE (lid_proto.h), changes signalled on GED vINTID
 * HV_IRQ_SYNTHETIC_LID_VINTID.
 */
#define HV_LID_OFF    0
#define HV_LID_EVENTS 1 /* SMC session kept booted, notifications on (NTAP) + 1 s re-read */
#define HV_LID_POLL   2 /* no notifications: SMC booted, read, quiesced every 2 s */

/* 1 = accepted (the keys may still be missing: see hv.log "lid:"), 0 = bad mode / no SMC */
int hv_lid_set_mode(u32 mode);
void hv_lid_poll(void);
u32 hv_lid_reg(u64 offset);

#endif
