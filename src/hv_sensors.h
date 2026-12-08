/* SPDX-License-Identifier: MIT */
#ifndef HV_SENSORS_H
#define HV_SENSORS_H

#include "types.h"

/*
 * J613 SMC sensors for Windows (`j613 sensors on`, P_HV_SENSORS): CPU die, battery, Wi-Fi,
 * charger and NVMe temperatures, system/AC power and the thermal pressure level, read-only
 * from the SMC every HV_SENSORS_PERIOD_S, logged ("sensors:") and served read-only on the
 * AVHD page at DCHID_SENS_BASE (sensor_proto.h). No interrupt: the guest polls (vINTID 69
 * stays reserved for this block). Off by default.
 */
#define HV_SENSORS_OFF 0
#define HV_SENSORS_ON  1

#define HV_SENSORS_PERIOD_S 30

/* 1 = accepted (keys may still be missing: hv.log "sensors:"), 0 = bad mode / no SMC */
int hv_sensors_set_mode(u32 mode);
void hv_sensors_poll(void);
u32 hv_sensors_reg(u64 offset);

#endif
