/* SPDX-License-Identifier: MIT */
#ifndef HV_CPUFREQ_H
#define HV_CPUFREQ_H

#include "types.h"

/*
 * J613 CPU clocks for the Windows guest (`j613 cpu fixed|auto|off`, P_HV_CPUFREQ_MODE,
 * set by run_uefi.py before its cpufreq_init() call). Every log line starts "cpufreq:".
 * docs/J613-GLASS-R3-cpufreq.md.
 */
#define HV_CPUFREQ_OFF   0 /* today: T8122 cpufreq_init() fails, iBoot's clocks stay */
#define HV_CPUFREQ_FIXED 1 /* cpufreq_init(): E 5 = 2268 MHz, P 6 = 2172 MHz, once (364e33d) */
#define HV_CPUFREQ_AUTO  2 /* fixed, then the governor: guest load + SMC die temperatures */

/*
 * Read-only status for a future Windows tool: AVHD page + HV_CPUFREQ_AVHD_BASE, one u32 per
 * register. Reads 0 everywhere while the mode is off.
 */
#define HV_CPUFREQ_AVHD_BASE 0x280
enum {
    HV_CPUFREQ_R_MAGIC = 0, /* HV_CPUFREQ_MAGIC */
    HV_CPUFREQ_R_VERSION,   /* 1 */
    HV_CPUFREQ_R_MODE,      /* mode | HV_CPUFREQ_F_* */
    HV_CPUFREQ_R_E_MHZ,     /* requested state's OPP frequency, not a measured one */
    HV_CPUFREQ_R_P_MHZ,
    HV_CPUFREQ_R_E_CAP_MHZ, /* thermal / fail-safe cap (auto) */
    HV_CPUFREQ_R_P_CAP_MHZ,
    HV_CPUFREQ_R_HOT_DC,    /* hottest die sensor, deci-Celsius (0 = none read) */
    HV_CPUFREQ_R_E_LOAD_PM, /* busiest E CPU, last window, per mille */
    HV_CPUFREQ_R_P_LOAD_PM,
    HV_CPUFREQ_R_CHANGES, /* P-state writes so far */
    HV_CPUFREQ_R_SENSORS, /* bits 5:0 read ok last sample, 13:8 answered at start */
    HV_CPUFREQ_R_T0,      /* Te05 Te0P Tp05 Tp0L Tp0b Tp0r, deci-Celsius */
    HV_CPUFREQ_R_T5 = HV_CPUFREQ_R_T0 + 5,
    HV_CPUFREQ_R_SEQ, /* bumped on every update */
    HV_CPUFREQ_NREGS,
};
#define HV_CPUFREQ_MAGIC        0x46555043 /* "CPUF" */
#define HV_CPUFREQ_F_RUNNING    (1u << 8)  /* governor in charge */
#define HV_CPUFREQ_F_FAILSAFE   (1u << 9)
#define HV_CPUFREQ_F_CRITICAL   (1u << 10)
#define HV_CPUFREQ_F_CONTROL    (1u << 11)
#define HV_CPUFREQ_F_HOLD       (1u << 12)
#define HV_CPUFREQ_F_NO_THERMAL (1u << 13) /* SMC reads paused (slow/failing) or no sensor */

/* 1 = accepted, 0 = bad mode or not a T8122 */
int hv_cpufreq_set_mode(u32 mode);
void hv_cpufreq_poll(void);
u32 hv_cpufreq_reg(u64 offset);

/* Guest idle accounting around EL2's WFI for the guest (WFI trap, PSCI suspend/off). */
void hv_cpufreq_idle_enter(void);
void hv_cpufreq_idle_exit(void);

#endif
