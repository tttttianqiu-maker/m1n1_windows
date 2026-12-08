/* SPDX-License-Identifier: MIT */
#ifndef HV_PMP_H
#define HV_PMP_H

#include "types.h"

/*
 * `j613 pmp` (P_HV_PMP_MODE, 0xc27): the T8122 PMP start, opt-in, default off.
 * 0 off, 1 probe (read-only checks + copy benchmark), 2 start, 3 start + CPU memory floor.
 * Returns 1 if the mode was taken.
 */
int hv_pmp_set_mode(u32 mode);
/* From hv_start(), before the MTP and the guest: checks, then (modes 2/3) the start */
void hv_pmp_start(void);
/* From hv_tick(): answers the firmware's endpoint 0x20 requests once it runs */
void hv_pmp_poll(void);

#endif
