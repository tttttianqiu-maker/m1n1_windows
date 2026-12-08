/* SPDX-License-Identifier: MIT */

#ifndef CPUFREQ_H
#define CPUFREQ_H

int cpufreq_init(void);
void cpufreq_fixup(void);
void cpufreq_print_state(const char *phase);

#include "types.h"

/* J613 opt-in (`j613 cpu fixed|auto`, hv_cpufreq.c); see cpufreq.c */
void cpufreq_set_t8122_opt_in(bool on);
bool cpufreq_t8122_ready(void);
u32 cpufreq_cluster_pstate(unsigned int index, u64 *raw);
int cpufreq_cluster_set_pstate(unsigned int index, u32 pstate);

#endif
